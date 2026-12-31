/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The frame around a family of drivers: arguments, the pages, finding by name
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include "pawdrv.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif
#include <ctype.h>

#define HEADER_SIZE     1796
#define TONER_LIMIT     (255 * 26 / 10)     /* All four colors together */
#define MAX_TOKENS      16

char ProgramFolder[1024];

/* THE PAGES *****************************************************************/

static unsigned
Be32(const unsigned char *p)
{
    return ((unsigned)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

int
NextPage(PAGES *pages)
{
    unsigned char header[HEADER_SIZE];
    unsigned bits, space;

    /* Whatever is left of the page before */
    while (pages->number && pages->row < pages->height)
    {
        if (!NextRow(pages))
            return 0;
    }

    if (fread(header, 1, sizeof(header), pages->file) != sizeof(header) || memcmp(header, "PwgRaster", 10))
        return 0;

    pages->duplex = Be32(header + 272) != 0;
    pages->dpi = Be32(header + 276);
    pages->tumble = Be32(header + 368) != 0;
    pages->width = Be32(header + 372);
    pages->height = Be32(header + 376);
    bits = Be32(header + 388);
    space = Be32(header + 400);
    pages->color = (bits == 24);

    /* Only what PawOS writes itself */
    if (Be32(header + 280) != pages->dpi || !pages->dpi || pages->dpi > 2400 ||
        !((bits == 24 && space == 19) || (bits == 8 && space == 18)) ||
        !pages->width || pages->width > 60000 || !pages->height || pages->height > 60000)
    {
        fprintf(stderr, "A page of a kind that isn't known\n");
        return 0;
    }

    free(pages->line);
    pages->line = malloc(pages->width * 3);
    pages->row = pages->repeat = 0;
    pages->number++;
    return pages->line != NULL;
}

const unsigned char *
NextRow(PAGES *pages)
{
    unsigned x = 0, count, i, pixel = pages->color ? 3 : 1;
    int c;

    if (pages->row >= pages->height)
        return NULL;
    pages->row++;

    if (pages->repeat)
    {
        pages->repeat--;
        return pages->line;
    }

    c = getc(pages->file);
    if (c == EOF)
        return NULL;
    pages->repeat = c;

    while (x < pages->width)
    {
        c = getc(pages->file);
        if (c == EOF)
            return NULL;

        if (c == 128)
        {
            /* The rest of the line is white */
            memset(pages->line + x * pixel, 0xFF, (pages->width - x) * pixel);
            break;
        }

        count = (c < 128) ? c + 1 : 257 - c;
        if (count > pages->width - x)
            return NULL;
        if (fread(pages->line + x * pixel, pixel, (c < 128) ? 1 : count, pages->file) != ((c < 128) ? 1 : count))
            return NULL;
        if (c < 128)
        {
            for (i = 1; i < count; i++)
                memcpy(pages->line + (x + i) * pixel, pages->line + x * pixel, pixel);
        }
        x += count;
    }
    return pages->line;
}

/* THE PRINTER'S ID **********************************************************/

int
GetIdField(const char *id, const char *field, const char *otherName, char *out, size_t size)
{
    const char *end, *value;
    size_t length;

    while (*id)
    {
        while (*id == ';' || isspace((unsigned char)*id))
            id++;
        end = id + strcspn(id, ";");
        value = memchr(id, ':', end - id);
        if (value)
        {
            length = value - id;
            if ((length == strlen(field) && !strncmp(id, field, length)) ||
                (otherName && length == strlen(otherName) && !strncmp(id, otherName, length)))
            {
                for (value++; value < end && isspace((unsigned char)*value); value++);
                length = end - value;
                if (length >= size)
                    length = size - 1;
                memcpy(out, value, length);
                out[length] = 0;
                return length != 0;
            }
        }
        id = end;
    }
    out[0] = 0;
    return 0;
}

int
SpeaksLanguage(const char *id, const char *language)
{
    char commands[512], *p;

    if (!GetIdField(id, "CMD", "COMMAND SET", commands, sizeof(commands)))
        return 0;
    for (p = strtok(commands, ", "); p; p = strtok(NULL, ", "))
    {
        /* "PCL5" is also there in "PCL5e" */
        if (!strncmp(p, language, strlen(language)))
            return 1;
    }
    return 0;
}

/* Every maker by one name */
static void
CleanMaker(char *maker)
{
    char *p;

    for (p = maker; *p; p++)
        *p = (char)tolower((unsigned char)*p);
    if (!strncmp(maker, "hewlett", 7))
        strcpy(maker, "hp");
    if (!strncmp(maker, "oki", 3))
        strcpy(maker, "oki");
    if (!strncmp(maker, "konica", 6))
        strcpy(maker, "minolta");
    /* "Samsung Electronics Co., Ltd." */
    maker[strcspn(maker, " ,")] = 0;
}

typedef struct _WORDS
{
    int count;
    char word[MAX_TOKENS][32];
} WORDS;

static void
SplitName(const char *name, const char *maker, WORDS *words)
{
    char word[32];
    size_t length;

    words->count = 0;
    while (*name && words->count < MAX_TOKENS)
    {
        while (*name && !isalnum((unsigned char)*name) && *name != '+')
            name++;
        for (length = 0; isalnum((unsigned char)*name) || *name == '+'; name++)
        {
            if (length < sizeof(word) - 1)
                word[length++] = (char)tolower((unsigned char)*name);
        }
        word[length] = 0;
        if (length && strcmp(word, maker) && strcmp(word, "series") && strcmp(word, "printer") && strcmp(word, "hewlett") &&
            strcmp(word, "packard") && strcmp(word, "minolta") && strcmp(word, "konica"))
        {
            strcpy(words->word[words->count++], word);
        }
    }
}

static int
HasDigit(const char *word)
{
    return word[strcspn(word, "0123456789")] != 0;
}

/* Whether all words are there too, or only those with digits in them */
static int
AllIn(const WORDS *words, const WORDS *others, int onlyDigits)
{
    int i, j;

    for (i = 0; i < words->count; i++)
    {
        if (onlyDigits && !HasDigit(words->word[i]))
            continue;
        for (j = 0; j < others->count && strcmp(words->word[i], others->word[j]); j++);
        if (j == others->count)
            return 0;
    }
    return 1;
}

int
ScoreName(const char *id, const char *maker, const char *name)
{
    char glued[2][MAX_TOKENS * 32], maker1[64], maker2[64], model[128];
    int digits = 0, i, k;
    WORDS words[2];

    if (!GetIdField(id, "MDL", "MODEL", model, sizeof(model)) || !GetIdField(id, "MFG", "MANUFACTURER", maker1, sizeof(maker1)))
        return 0;
    CleanMaker(maker1);
    snprintf(maker2, sizeof(maker2), "%s", maker);
    CleanMaker(maker2);
    if (strcmp(maker1, maker2))
        return 0;

    SplitName(model, maker1, &words[0]);
    SplitName(name, maker1, &words[1]);
    for (k = 0; k < 2; k++)
    {
        glued[k][0] = 0;
        for (i = 0; i < words[k].count; i++)
            strcat(glued[k], words[k].word[i]);
    }
    if (!glued[0][0] || !glued[1][0])
        return 0;
    if (!strcmp(glued[0], glued[1]))
        return SCORE_NAME;

    for (i = 0; i < words[0].count; i++)
        digits |= HasDigit(words[0].word[i]);
    if (digits && AllIn(&words[0], &words[1], 0) && AllIn(&words[1], &words[0], 1))
        return SCORE_CLOSE;
    return 0;
}

int
SameId(const char *id, const char *other)
{
    char maker[64], model[128];

    /* Same as a name, but only the whole one */
    return GetIdField(other, "MFG", "MANUFACTURER", maker, sizeof(maker)) &&
           GetIdField(other, "MDL", "MODEL", model, sizeof(model)) &&
           ScoreName(id, maker, model) == SCORE_NAME;
}

/* PAPER AND DOTS ************************************************************/

static const struct
{
    const char *name;
    unsigned width, height;
} UsualMedia[] =
{
    { "Letter", 21590, 27940 },
    { "A4", 21000, 29700 },
    { "Legal", 21590, 35560 },
    { "Executive", 18415, 26670 },
    { "A5", 14800, 21000 },
    { "A6", 10500, 14800 },
    { "B5", 18200, 25700 },
    { "Env10", 10477, 24130 },
    { "EnvDL", 11000, 22000 },
    { "EnvC5", 16200, 22900 },
    { "EnvMonarch", 9843, 19050 },
};

#define USUAL_COUNT (sizeof(UsualMedia) / sizeof(UsualMedia[0]))

void
AddUsualMedia(FOUND *found, unsigned maxWidth, unsigned left, unsigned top, unsigned right, unsigned bottom)
{
    FOUND_MEDIA *media;
    unsigned i;

    for (i = 0; i < USUAL_COUNT && found->mediaCount < sizeof(found->media) / sizeof(found->media[0]); i++)
    {
        if (maxWidth && UsualMedia[i].width > maxWidth)
            continue;
        media = &found->media[found->mediaCount++];
        media->width = UsualMedia[i].width;
        media->height = UsualMedia[i].height;
        media->left = left;
        media->top = top;
        media->right = right;
        media->bottom = bottom;
    }
}

const char *
MediaName(unsigned width, unsigned height)
{
    unsigned best = 0, bestAway = ~0u, away, i;

    for (i = 0; i < USUAL_COUNT; i++)
    {
        away = abs((int)width - (int)UsualMedia[i].width) + abs((int)height - (int)UsualMedia[i].height);
        if (away < bestAway)
        {
            best = i;
            bestAway = away;
        }
    }
    return UsualMedia[best].name;
}

/* Dots that grow together, because toner doesn't stick well to single ones. About 106 of them per inch at 600 dpi */
static const unsigned char DotOrder[8][8] =
{
    { 24, 10, 12, 26, 35, 47, 49, 37 },
    {  8,  0,  2, 14, 45, 59, 61, 51 },
    { 22,  6,  4, 16, 43, 57, 63, 53 },
    { 30, 20, 18, 28, 33, 41, 55, 39 },
    { 34, 46, 48, 36, 25, 11, 13, 27 },
    { 44, 58, 60, 50,  9,  1,  3, 15 },
    { 42, 56, 62, 52, 23,  7,  5, 17 },
    { 32, 40, 54, 38, 31, 21, 19, 29 }
};

/* Toner spreads, so the middle has to be lighter than the numbers say */
static unsigned
TonerLevel(unsigned ink)
{
    return (ink * ink / 255 + ink) / 2;
}

void
DitherRow(const PAGES *pages, const unsigned char *row, unsigned left, unsigned width, unsigned char *bits)
{
    unsigned level, x, y = pages->row - 1;

    memset(bits, 0, (width + 7) / 8);
    for (x = 0; x < width && left + x < pages->width; x++)
    {
        if (pages->color)
        {
            const unsigned char *pixel = row + (left + x) * 3;
            level = (pixel[0] * 77 + pixel[1] * 151 + pixel[2] * 28) >> 8;
        }
        else
        {
            level = row[left + x];
        }
        if (TonerLevel(255 - level) * 64 > DotOrder[y & 7][x & 7] * 255u + 127)
            bits[x / 8] |= 0x80 >> (x & 7);
    }
}

void
DitherColorRow(const PAGES *pages, const unsigned char *row, unsigned left, unsigned width, unsigned char *const bits[4])
{
    unsigned black, c, ink[4], order[4], sum, x, y = pages->row - 1;

    for (c = 0; c < 4; c++)
        memset(bits[c], 0, (width + 7) / 8);
    for (x = 0; x < width && left + x < pages->width; x++)
    {
        const unsigned char *pixel = row + (left + x) * (pages->color ? 3 : 1);

        ink[0] = 255 - pixel[0];
        ink[1] = pages->color ? 255 - pixel[1] : ink[0];
        ink[2] = pages->color ? 255 - pixel[2] : ink[0];
        if (!(ink[0] | ink[1] | ink[2]))
            continue;

        /* What all three have in common is black's work */
        black = ink[0] < ink[1] ? ink[0] : ink[1];
        if (ink[2] < black)
            black = ink[2];
        ink[3] = black;
        if (black)
        {
            /* The colors only show where black leaves room, so there has to be more of them there */
            for (c = 0, sum = black; c < 3; c++)
            {
                ink[c] = black == 255 ? 0 : (ink[c] - black) * 255 / (255 - black);
                sum += ink[c];
            }
            /* But more toner than this doesn't stay on the paper */
            for (c = 0; c < 3 && sum > TONER_LIMIT; c++)
                ink[c] = ink[c] * (TONER_LIMIT - black) / (sum - black);
        }

        /* Every color has its dots at another place, so that they lie next to each other as long as there's room */
        order[0] = DotOrder[y & 7][(x + 4) & 7];
        order[1] = DotOrder[x & 7][y & 7];
        order[2] = DotOrder[(x + 4) & 7][y & 7];
        order[3] = DotOrder[y & 7][x & 7];
        for (c = 0; c < 4; c++)
        {
            if (TonerLevel(ink[c]) * 64 > order[c] * 255u + 127)
                bits[c][x / 8] |= 0x80 >> (x & 7);
        }
    }
}

/* THE PROGRAM ***************************************************************/

int
main(int argc, char **argv)
{
    char magic[4], *slash;
    static FOUND found;
    FILE *out;
    int result;
    static PAGES pages;
    unsigned i;

#ifdef _WIN32
    GetModuleFileNameA(NULL, ProgramFolder, sizeof(ProgramFolder) - 1);
#else
    snprintf(ProgramFolder, sizeof(ProgramFolder) - 1, "%s", argv[0]);
#endif
    for (slash = ProgramFolder + strlen(ProgramFolder); slash > ProgramFolder && slash[-1] != '/' && slash[-1] != '\\'; slash--);
    *slash = 0;

    if (argc == 3 && !strcmp(argv[1], "find"))
    {
        FindDriver(argv[2], &found);
        if (!found.score)
            return 0;

        printf("score %d\nmodel %s\nname %s\ncolor %d\nduplex %d\nback %d\ndpi %u\n",
               found.score, found.model, found.name, found.color, found.duplex, found.back, found.dpi);
        if (found.firmware[0])
            printf("firmware %s\n", found.firmware);
        for (i = 0; i < found.mediaCount; i++)
        {
            printf("media %u %u %u %u %u %u\n", found.media[i].width, found.media[i].height,
                   found.media[i].left, found.media[i].top, found.media[i].right, found.media[i].bottom);
        }
        return 0;
    }

    if (argc == 5 && !strcmp(argv[1], "print"))
    {
        int piped = !strcmp(argv[3], "-");

#ifdef _WIN32
        if (piped)
        {
            _setmode(_fileno(stdin), _O_BINARY);
            _setmode(_fileno(stdout), _O_BINARY);
        }
#endif
        pages.file = piped ? stdin : fopen(argv[3], "rb");
        if (!pages.file || fread(magic, 1, 4, pages.file) != 4 || memcmp(magic, "RaS2", 4))
        {
            fprintf(stderr, "No pages in %s\n", argv[3]);
            return 2;
        }
        out = piped ? stdout : fopen(argv[4], "wb");
        if (!out)
        {
            fprintf(stderr, "Can't write %s\n", argv[4]);
            return 3;
        }
        result = PrintPages(argv[2], &pages, out);
        if (ferror(out) | fclose(out))
        {
            fprintf(stderr, "The disk is full\n");
            result = 4;
        }
        return result;
    }

    fprintf(stderr, "find ID | print MODEL PAGES.pwg OUT\n");
    return 1;
}
