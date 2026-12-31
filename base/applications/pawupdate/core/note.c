/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Checks signatures and reads the texts of an update
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pu.h"
#include <stdlib.h>
#include <string.h>
#include "mbedtls/ecdsa.h"
#include "mbedtls/ecp.h"

static const char Head[] = "PAWOS SIGNED 1\n";

static int Digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

int pu_unhex(const char *hex, uint8_t *out, size_t room)
{
    size_t size = 0;
    for (; *hex; hex += 2)
    {
        int high = Digit(hex[0]), low = high < 0 ? -1 : Digit(hex[1]);
        if (low < 0 || size == room)
            return -1;
        out[size++] = (uint8_t)(high << 4 | low);
    }
    return (int)size;
}

/***** the signature *****/

static int Verify(const PU_KEY *key, const PU_SHA *sha, const uint8_t signature[64])
{
    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_mpi r, s;
    int good;

    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&point);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    good = !mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) &&
           !mbedtls_mpi_read_binary(&point.X, key->xy, 32) &&
           !mbedtls_mpi_read_binary(&point.Y, key->xy + 32, 32) &&
           !mbedtls_mpi_lset(&point.Z, 1) &&
           !mbedtls_ecp_check_pubkey(&group, &point) &&
           !mbedtls_mpi_read_binary(&r, signature, 32) &&
           !mbedtls_mpi_read_binary(&s, signature + 32, 32) &&
           !mbedtls_ecdsa_verify(&group, sha->b, sizeof(sha->b), &point, &r, &s);
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    return good;
}

PU_STATUS pu_open(char *data, size_t size, const PU_KEY *keys, char **text)
{
    static const PU_KEY None;
    const size_t head = sizeof(Head) - 1, start = head + 128 + 1;
    uint8_t signature[64];
    char hex[129];
    PU_SHA sha;

    *text = NULL;
    if (size <= start || memcmp(data, Head, head) || data[start - 1] != '\n')
        return PU_NOT_OURS;
    memcpy(hex, data + head, 128);
    hex[128] = 0;
    if (pu_unhex(hex, signature, sizeof(signature)) != 64)
        return PU_NOT_OURS;
    pu_hash(data + start, size - start, &sha);
    for (; memcmp(keys, &None, sizeof(None)); keys++)
    {
        if (!Verify(keys, &sha, signature))
            continue;
        if (memchr(data + start, 0, size - start))
            return PU_BROKEN;
        data[size] = 0;
        *text = data + start;
        return PU_OK;
    }
    return PU_NOT_OURS;
}

/***** small pieces *****/

int pu_version(const char *text, unsigned parts[4])
{
    int count = 0;
    parts[0] = parts[1] = parts[2] = parts[3] = 0;
    for (;;)
    {
        int digits = 0;
        while (*text >= '0' && *text <= '9')
        {
            if (++digits > 6)
                return 0;
            parts[count] = parts[count] * 10 + (*text++ - '0');
        }
        if (!digits)
            return 0;
        count++;
        if (!*text)
            return 1;
        if (*text++ != '.' || count == 4)
            return 0;
    }
}

int pu_newer(const char *version, const char *than)
{
    unsigned a[4], b[4];
    int i;
    if (!pu_version(version, a) || !pu_version(than, b))
        return 0;
    for (i = 0; i < 4; i++)
    {
        if (a[i] != b[i])
            return a[i] > b[i];
    }
    return 0;
}

/* Digits only, and it has to fit */
static int Number(const char *text, uint64_t most, uint64_t *value)
{
    *value = 0;
    if (!*text)
        return 0;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9' || *value > (most - (*text - '0')) / 10)
            return 0;
        *value = *value * 10 + (*text - '0');
    }
    return 1;
}

int pu_good_name(const char *name)
{
    size_t length = strlen(name);
    if (!length || length >= PU_NAME || name[0] == '.')
        return 0;
    for (; *name; name++)
    {
        if (!((*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z') || (*name >= '0' && *name <= '9') || strchr(".-_", *name)))
            return 0;
    }
    return 1;
}

/* The next piece up to "end", with a zero instead of it. NULL if there is none. */
static char *Next(char **rest, char end)
{
    char *start = *rest, *p;
    if (!start)
        return NULL;
    p = strchr(start, end);
    if (p)
        *p++ = 0;
    *rest = p;
    return start;
}

static int Copy(char *to, size_t room, const char *from)
{
    size_t length = from ? strlen(from) : room;
    if (length >= room)
        return 0;
    memcpy(to, from, length + 1);
    return 1;
}

/* "hash size name", or "size name" */
static int ReadFile(char *value, int hash, PU_FILE *file)
{
    char *sha = hash ? Next(&value, ' ') : NULL, *size = Next(&value, ' ');
    return size && value && (!hash || pu_unhex(sha, file->Sha.b, PU_HASH) == PU_HASH) &&
           Number(size, (uint64_t)4 << 30, &file->Size) && file->Size && pu_good_name(value) && Copy(file->Name, PU_NAME, value);
}

/***** update.txt *****/

PU_STATUS pu_read_note(char *text, const char *kind, PU_NOTE *note)
{
    char *line;
    int iskind = 0;
    uint64_t number;
    unsigned v[4];

    memset(note, 0, sizeof(*note));
    while ((line = Next(&text, '\n')) != NULL && *line)
    {
        char *value = strstr(line, ": ");
        if (!value)
            return PU_BROKEN;
        *value = 0;
        value += 2;
        if (!strcmp(line, "Kind"))
        {
            /* a signed list must not pass for a signed update */
            if (strcmp(value, kind))
                return PU_NOT_OURS;
            iskind = 1;
        }
        else if (!strcmp(line, "Version"))
        {
            if (!pu_version(value, v) || !Copy(note->Version, sizeof(note->Version), value))
                return PU_BROKEN;
        }
        else if (!strcmp(line, "Number"))
        {
            if (!Number(value, 0x7fffffff, &number))
                return PU_BROKEN;
            note->Number = (uint32_t)number;
        }
        else if (!strcmp(line, "Date"))
        {
            uint64_t y, m, d;
            char *year = Next(&value, '-'), *month = Next(&value, '-');
            if (!month || !value || !Number(year, 9999, &y) || !Number(month, 12, &m) || !Number(value, 31, &d) || !y || !m || !d)
                return PU_BROKEN;
            note->Year = (int)y;
            note->Month = (int)m;
            note->Day = (int)d;
        }
        else if (!strcmp(line, "Where"))
        {
            if (!pu_good_name(value) || !Copy(note->Where, sizeof(note->Where), value))
                return PU_BROKEN;
        }
        else if (!strcmp(line, "List"))
        {
            if (!ReadFile(value, 1, &note->List) || note->List.Size > PU_MAX_LIST)
                return PU_BROKEN;
        }
        else if (!strcmp(line, "Pack"))
        {
            if (!ReadFile(value, 0, &note->Pack))
                return PU_BROKEN;
        }
        else if (!strcmp(line, "File"))
        {
            if (note->FileCount == PU_MAX_FILES || !ReadFile(value, 1, &note->Files[note->FileCount]) ||
                note->Files[note->FileCount].Size > PU_MAX_FILE)
                return PU_BROKEN;
            note->FileCount++;
        }
        else if (!strcmp(line, "Part"))
        {
            /* id | on, off or always | picture | title | what it does */
            PU_PART *part = &note->Parts[note->PartCount];
            char *id, *ask, *icon, *title;
            if (note->PartCount == PU_MAX_PARTS)
                return PU_BROKEN;
            id = Next(&value, '|');
            ask = Next(&value, '|');
            icon = Next(&value, '|');
            title = Next(&value, '|');
            if (!title || !value || !pu_good_name(id) || !Copy(part->Id, sizeof(part->Id), id) ||
                !Copy(part->Icon, sizeof(part->Icon), icon) || !Copy(part->Title, sizeof(part->Title), title) ||
                !Copy(part->About, sizeof(part->About), value))
                return PU_BROKEN;
            if (!strcmp(ask, "on"))
                part->Ask = PU_ASK_ON;
            else if (!strcmp(ask, "off"))
                part->Ask = PU_ASK_OFF;
            else if (!strcmp(ask, "always"))
                part->Ask = PU_ALWAYS;
            else
                return PU_BROKEN;
            note->PartCount++;
        }
        /* others are from a newer PawOS, and only for it */
    }
    note->News = text ? text : "";
    if (!iskind)
        return PU_NOT_OURS;
    if (!strcmp(kind, "lists"))
        return note->Number && note->FileCount ? PU_OK : PU_BROKEN;
    return note->Version[0] && note->List.Size && note->Pack.Size && note->PartCount ? PU_OK : PU_BROKEN;
}

/***** the list *****/

static char Low(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int SameStart(const char *text, const char *start)
{
    while (*start)
    {
        if (Low(*text++) != *start++)
            return 0;
    }
    return 1;
}

/* Only into Windows or onto the PawOS drive, never out of there, and never where people's own things and settings are */
int pu_good_path(const char *path)
{
    static const char *const Never[] =
    {
        "w\\system32\\config\\", "w\\updatefiles\\", "s\\$", "s\\freeldr", "s\\loader\\", "s\\efi\\", "s\\documents and settings\\",
        "s\\users\\", "s\\system volume information\\", "s\\pagefile.sys", "s\\boot"
    };
    const char *p, *start;
    size_t i;

    if ((path[0] != 'W' && path[0] != 'S') || path[1] != '\\' || strlen(path) > 200)
        return 0;
    for (p = path + 2, start = p; ; p++)
    {
        if (*p == '\\' || !*p)
        {
            /* no empty names, none that ends in a dot or a space: Windows would drop that, and "..\" is one of them */
            if (p == start || p[-1] == '.' || p[-1] == ' ')
                return 0;
            if (!*p)
                break;
            start = p + 1;
        }
        else if ((unsigned char)*p < 32 || *p == 127 || strchr("/:*?\"<>|", *p))
            return 0;
    }
    for (i = 0; i < sizeof(Never) / sizeof(Never[0]); i++)
    {
        if (SameStart(path, Never[i]))
            return 0;
    }
    return 1;
}

static int GoodHex(const char *hex)
{
    for (; *hex; hex += 2)
    {
        if (Digit(hex[0]) < 0 || Digit(hex[1]) < 0)
            return 0;
    }
    return 1;
}

/* Values it may have had before, in hex with commas between them. "-" for: it wasn't there */
static int GoodOld(const char *old)
{
    for (; ; old++)
    {
        if (*old == '-')
            old++;
        else
        {
            for (; Digit(old[0]) >= 0; old += 2)
            {
                if (Digit(old[1]) < 0)
                    return 0;
            }
        }
        if (*old != ',')
            return !*old;
    }
}

int pu_was(const PU_ENTRY *entry, const char *now)
{
    size_t length = strlen(now);
    const char *p = entry->Old, *end;
    for (;;)
    {
        end = strchr(p, ',');
        if (!end)
            end = p + strlen(p);
        if ((size_t)(end - p) == length && !memcmp(p, now, length))
            return 1;
        if (!*end)
            return 0;
        p = end + 1;
    }
}

static int GoodKey(const char *key)
{
    return (SameStart(key, "software\\") || SameStart(key, "system\\currentcontrolset\\")) && strlen(key) < 480;
}

/* Hashes with commas become hashes without */
static int ReadKnown(char *text, const char **known)
{
    char *to = text, *from = text;
    *known = text;
    if (!strcmp(text, "-"))
    {
        *text = 0;
        return 1;
    }
    for (;;)
    {
        int i;
        for (i = 0; i < 2 * PU_KNOWN; i++)
        {
            if (Digit(*from) < 0)
                return 0;
            *to++ = *from++;
        }
        if (!*from)
            break;
        if (*from++ != ',')
            return 0;
    }
    *to = 0;
    return 1;
}

static int ReadPart(const char *id, const PU_NOTE *note, uint8_t *part)
{
    uint32_t i;
    for (i = 0; id && i < note->PartCount; i++)
    {
        if (!strcmp(note->Parts[i].Id, id))
        {
            *part = (uint8_t)i;
            return 1;
        }
    }
    return 0;
}

static int ReadEntry(char *line, const PU_NOTE *note, PU_ENTRY *entry)
{
    char *field[8] = { 0 };
    uint64_t type;
    int count = 0;

    while (line && count < 8)
        field[count++] = Next(&line, '\t');
    if (line || count < 4 || strlen(field[0]) != 1 || !ReadPart(field[1], note, &entry->Part))
        return 0;
    entry->What = field[0][0];
    switch (entry->What)
    {
        case PU_PUT:
            /* F part hash size offset packed known path */
            entry->Path = field[7];
            return count == 8 && pu_unhex(field[2], entry->Sha.b, PU_HASH) == PU_HASH &&
                   Number(field[3], PU_MAX_FILE, &entry->Size) && Number(field[4], note->Pack.Size, &entry->Offset) &&
                   Number(field[5], note->Pack.Size - entry->Offset, &entry->Packed) &&
                   ReadKnown(field[6], &entry->Known) && pu_good_path(entry->Path);

        case PU_DROP:
            /* D part known path */
            entry->Path = field[3];
            return count == 4 && ReadKnown(field[2], &entry->Known) && entry->Known[0] && pu_good_path(entry->Path);

        case PU_VALUE:
            /* V part key name type new old */
            entry->Path = field[2];
            entry->Name = field[3];
            entry->New = field[5];
            entry->Old = field[6];
            if (count != 7 || !Number(field[4], 11, &type))
                return 0;
            entry->Type = (uint32_t)type;
            return GoodKey(entry->Path) && strlen(entry->Name) < 256 && GoodHex(entry->New) && GoodOld(entry->Old);

        case PU_NOVALUE:
            /* X part key name old */
            entry->Path = field[2];
            entry->Name = field[3];
            entry->Old = field[4];
            return count == 5 && GoodKey(entry->Path) && strlen(entry->Name) < 256 && GoodOld(entry->Old);
    }
    return 0;
}

PU_STATUS pu_read_list(char *text, const PU_NOTE *note, PU_LIST *list)
{
    uint32_t lines = 0;
    char *p, *line;

    memset(list, 0, sizeof(*list));
    list->Text = text;
    for (p = text; *p; p++)
        lines += *p == '\n';
    list->Entries = calloc(lines + 1, sizeof(PU_ENTRY));
    if (!list->Entries)
    {
        pu_free_list(list);
        return PU_NOMEM;
    }
    while ((line = Next(&text, '\n')) != NULL && *line)
    {
        if (!ReadEntry(line, note, &list->Entries[list->Count++]))
        {
            pu_free_list(list);
            return PU_BROKEN;
        }
    }
    return PU_OK;
}

void pu_free_list(PU_LIST *list)
{
    free(list->Entries);
    free(list->Text);
    memset(list, 0, sizeof(*list));
}

int pu_known(const PU_ENTRY *entry, const PU_SHA *sha)
{
    const char *p = entry->Known;
    int i;
    for (; p && *p; p += 2 * PU_KNOWN)
    {
        for (i = 0; i < PU_KNOWN && (Digit(p[2 * i]) << 4 | Digit(p[2 * i + 1])) == sha->b[i]; i++)
            ;
        if (i == PU_KNOWN)
            return 1;
    }
    return 0;
}

int pu_is_program(const char *path)
{
    static const char *const Kinds[] = { ".exe", ".dll", ".sys", ".cpl", ".drv", ".ocx", ".acm", ".ax", ".scr", ".tlb", ".com", ".efi", ".msstyles", ".mui" };
    const char *dot = strrchr(path, '.');
    size_t i;
    for (i = 0; dot && i < sizeof(Kinds) / sizeof(Kinds[0]); i++)
    {
        if (strlen(dot) == strlen(Kinds[i]) && SameStart(dot, Kinds[i]))
            return 1;
    }
    return 0;
}
