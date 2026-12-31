/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests: core_test KEY(hex) UPDATE.TXT LIST PACK, files that tests/run.sh had made by make_update.py
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "pu.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

static char *Load(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    char *data;
    CHECK(file);
    fseek(file, 0, SEEK_END);
    *size = ftell(file);
    rewind(file);
    data = malloc(*size + 1);
    CHECK(fread(data, 1, *size, file) == *size);
    data[*size] = 0;
    fclose(file);
    return data;
}

typedef struct { char *data; size_t size, room; } BUFFER;
static int Collect(void *context, const void *data, size_t size)
{
    BUFFER *buffer = context;
    if (size > buffer->room - buffer->size)
        return 0;
    memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
    return 1;
}

static PU_STATUS Note(const char *text, const char *kind)
{
    static PU_NOTE note;
    char *copy = strdup(text);
    PU_STATUS status = pu_read_note(copy, kind, &note);
    free(copy);
    return status;
}

static PU_STATUS List(const char *text, const PU_NOTE *note)
{
    PU_LIST list;
    PU_STATUS status = pu_read_list(strdup(text), note, &list);
    if (!status)
        pu_free_list(&list);
    return status;
}

static PU_STATUS Unpack(const char *data, size_t size, uint64_t whole, size_t step, PU_SHA *sha, BUFFER *out)
{
    PU_UNPACK *unpack = pu_unpack_begin(whole, Collect, out);
    PU_STATUS status = PU_OK, end;
    size_t at;
    for (at = 0; !status && at < size; at += step)
        status = pu_unpack_add(unpack, data + at, size - at < step ? size - at : step);
    end = pu_unpack_end(unpack, sha);
    return status ? status : end;
}

int main(int argc, char **argv)
{
    PU_KEY keys[2] = { { { 0 } } }, wrong[2] = { { { 0 } } };
    size_t size, listsize, packsize, i;
    char *data, *copy, *text, *packedlist, *pack, *unpacked;
    static PU_NOTE note;
    PU_LIST list;
    PU_SHA sha;
    BUFFER out;

    CHECK(argc == 5 && pu_unhex(argv[1], keys[0].xy, 64) == 64);
    data = Load(argv[2], &size);
    copy = malloc(size + 1);

    /* every single changed byte has to be noticed */
    for (i = 0; i < size; i += i < 200 ? 1 : 37)
    {
        memcpy(copy, data, size);
        copy[i] ^= 1;
        CHECK(pu_open(copy, size, keys, &text) == PU_NOT_OURS && !text);
    }
    for (i = 0; i < size; i += 11)
    {
        memcpy(copy, data, size);
        CHECK(pu_open(copy, i, keys, &text) == PU_NOT_OURS);
    }
    memcpy(copy, data, size);
    CHECK(pu_open(copy, size, wrong, &text) == PU_NOT_OURS);        /* no keys at all: nothing is good */
    wrong[0] = keys[0];
    wrong[0].xy[3] ^= 1;
    CHECK(pu_open(copy, size, wrong, &text) == PU_NOT_OURS);
    CHECK(pu_open(copy, size, keys, &text) == PU_OK);
    CHECK(Note(text, "lists") == PU_NOT_OURS);
    CHECK(pu_read_note(text, "system", &note) == PU_OK);
    printf("update %s, %d parts, list %s, pack %s\n", note.Version, (int)note.PartCount, note.List.Name, note.Pack.Name);

    packedlist = Load(argv[3], &listsize);
    CHECK(listsize == note.List.Size);
    pu_hash(packedlist, listsize, &sha);
    CHECK(!memcmp(&sha, &note.List.Sha, sizeof(sha)));
    unpacked = malloc(PU_MAX_LIST + 1);
    {
        /* the size of the list is in its first 8 bytes, see FORMAT.md */
        uint64_t whole = 0;
        for (i = 0; i < 8; i++)
            whole |= (uint64_t)(uint8_t)packedlist[i] << 8 * i;
        CHECK(whole <= PU_MAX_LIST);
        out = (BUFFER){ unpacked, 0, whole };
        CHECK(Unpack(packedlist + 8, listsize - 8, whole, 1000, &sha, &out) == PU_OK);
    }
    unpacked[out.size] = 0;
    CHECK(pu_read_list(unpacked, &note, &list) == PU_OK && list.Count);
    pack = Load(argv[4], &packsize);
    CHECK(packsize == note.Pack.Size);
    for (i = 0; i < list.Count; i++)
    {
        PU_ENTRY *e = &list.Entries[i];
        printf("%c %s %s\n", e->What, e->Path, e->Name ? e->Name : "");
        if (e->What != PU_PUT)
            continue;
        out = (BUFFER){ malloc(e->Size + 1), 0, e->Size };
        CHECK(Unpack(pack + e->Offset, e->Packed, e->Size, 7, &sha, &out) == PU_OK && out.size == e->Size);
        CHECK(!memcmp(&sha, &e->Sha, sizeof(sha)));
        out.size = 0;
        CHECK(Unpack(pack + e->Offset, e->Packed - 1, e->Size, 99999, &sha, &out) == PU_DAMAGED);    /* cut off */
        if (e->Size)
        {
            out.size = 0;
            CHECK(Unpack(pack + e->Offset, e->Packed, e->Size - 1, 99999, &sha, &out) == PU_DAMAGED);   /* more than it says */
        }
        free(out.data);
    }

    /* paths: nothing may get out of the two places */
    CHECK(pu_good_path("W\\system32\\kernel32.dll") && pu_good_path("S\\Program Files\\A b\\c.exe") && pu_good_path("W\\a..b"));
    {
        static const char *const Bad[] = { "", "W", "W\\", "C\\x", "W\\..\\x", "W\\a\\..\\x", "W\\a\\...\\x", "W\\a\\.", "W\\a\\\\b", "W\\a/b",
            "W\\a:b", "W\\a ", "W\\a. \\b", "W\\system32\\config\\SAM", "W\\System32\\CONFIG\\x", "S\\$Tracks\\x", "S\\freeldr.sys",
            "S\\FreeLdr.ini", "S\\Documents and Settings\\x\\y", "W\\UpdateFiles\\x", "\\\\server\\x", "W\\a*", "W\\\x01", "S\\EFI\\x" };
        for (i = 0; i < sizeof(Bad) / sizeof(Bad[0]); i++)
        {
            if (pu_good_path(Bad[i]))
                printf("path %s\n", Bad[i]);
            CHECK(!pu_good_path(Bad[i]));
        }
    }
    CHECK(pu_good_name("pawos-0.2.pack") && !pu_good_name("a/b") && !pu_good_name("..") && !pu_good_name("") && !pu_good_name("a?b"));
    CHECK(pu_newer("0.10", "0.9") && !pu_newer("0.1", "0.1") && !pu_newer("0.1", "0.2") && !pu_newer("x", "0.1") && pu_newer("0.1.1", "0.1"));
    CHECK(pu_is_program("W\\a.DLL") && !pu_is_program("W\\a.ini") && !pu_is_program("W\\a.dllx") && !pu_is_program("W\\a"));

#define GOOD "Kind: system\nVersion: 0.2\nList: " H " 5 l\nPack: 1000 p\nPart: a|on|chip|T|About it\n"
#define H "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
    CHECK(Note(GOOD, "system") == PU_OK && Note(GOOD "\nNews", "system") == PU_OK);
    CHECK(Note(GOOD "Later: 1\n", "system") == PU_OK);
    CHECK(Note(GOOD "Version: 1.x\n", "system") == PU_BROKEN);
    CHECK(Note(GOOD "Date: 2026-13-01\n", "system") == PU_BROKEN && Note(GOOD "Date: 2026-12\n", "system") == PU_BROKEN);
    CHECK(Note(GOOD "Pack: 99999999999999999999 p\n", "system") == PU_BROKEN && Note(GOOD "Pack: 5 ../p\n", "system") == PU_BROKEN);
    CHECK(Note(GOOD "Part: b|maybe|x|T|A\n", "system") == PU_BROKEN && Note(GOOD "Part: b|on|x\n", "system") == PU_BROKEN);
    CHECK(Note(GOOD "List: 0011 5 l\n", "system") == PU_BROKEN && Note("Version: 0.2\n", "system") == PU_NOT_OURS && Note("", "system") == PU_NOT_OURS);
    CHECK(Note("Kind: lists\nNumber: 3\nFile: " H " 9 wanted.txt\n", "lists") == PU_OK);
    CHECK(Note("Kind: lists\nFile: " H " 9 wanted.txt\n", "lists") == PU_BROKEN && Note("Kind: lists\nNumber: 3\n", "lists") == PU_BROKEN);

    copy = strdup(GOOD);
    CHECK(pu_read_note(copy, "system", &note) == PU_OK);
    CHECK(List("F\ta\t" H "\t10\t990\t10\t-\tW\\x.dll\n", &note) == PU_OK);
    CHECK(List("F\ta\t" H "\t10\t990\t11\t-\tW\\x.dll\n", &note) == PU_BROKEN);       /* past the end of the pack */
    CHECK(List("F\ta\t" H "\t10\t1001\t0\t-\tW\\x.dll\n", &note) == PU_BROKEN);
    CHECK(List("F\tb\t" H "\t10\t0\t10\t-\tW\\x.dll\n", &note) == PU_BROKEN);         /* a part that isn't there */
    CHECK(List("F\ta\t" H "\t10\t0\t10\t-\tW\\..\\x.dll\n", &note) == PU_BROKEN);
    CHECK(List("F\ta\t" H "\t10\t0\t10\t-\tW\\x.dll\tmore\n", &note) == PU_BROKEN);
    CHECK(List("D\ta\t0011223344556677,8899aabbccddeeff\tW\\x.dll\n", &note) == PU_OK);
    CHECK(List("D\ta\t-\tW\\x.dll\n", &note) == PU_BROKEN && List("D\ta\t001122334455667\tW\\x.dll\n", &note) == PU_BROKEN);
    CHECK(List("V\ta\tSOFTWARE\\Foo\tBar\t1\t4100\t-\n", &note) == PU_OK && List("V\ta\tSAM\\Foo\tBar\t1\t4100\t-\n", &note) == PU_BROKEN);
    CHECK(List("V\ta\tSYSTEM\\Select\tBar\t1\t4100\t-\n", &note) == PU_BROKEN && List("V\ta\tSOFTWARE\\Foo\tBar\t1\t410\t-\n", &note) == PU_BROKEN);
    {
        PU_ENTRY e = { 0 };
        e.Old = "-,41,4200,";
        CHECK(pu_was(&e, "-") && pu_was(&e, "41") && pu_was(&e, "4200") && pu_was(&e, "") && !pu_was(&e, "42") && !pu_was(&e, "4141"));
        e.Old = "41";
        CHECK(pu_was(&e, "41") && !pu_was(&e, "-") && !pu_was(&e, ""));
    }
    CHECK(List("V\ta\tSOFTWARE\\Foo\tBar\t1\t4100\t-,41,\n", &note) == PU_OK && List("V\ta\tSOFTWARE\\Foo\tBar\t1\t4100\t-,4\n", &note) == PU_BROKEN);
    CHECK(List("X\ta\tSYSTEM\\CurrentControlSet\\Foo\tBar\t4100\n", &note) == PU_OK && List("Z\ta\tb\tc\n", &note) == PU_BROKEN);
    printf("all good\n");
    return 0;
}
