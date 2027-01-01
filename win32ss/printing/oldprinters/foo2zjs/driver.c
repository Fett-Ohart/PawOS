/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Small lasers from HP, Konica Minolta, Oki, Samsung, Xerox and others with the help of foo2zjs
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * foo2zjs is a family of programs that read pages of black dots from a pipe. Here they are functions, and the pipe
 * is FooRead() and its friends, which get the next page when somebody asks for it.
 * models.h knows the options for every printer.
 */

#include "../common/pawdrv.h"
#include "pages.h"

typedef int PROGRAM(int argc, char **argv);

PROGRAM Foo2zjs_main, Foo2hp_main, Foo2xqx_main, Foo2lava_main, Foo2qpdl_main;
PROGRAM Foo2slx_main, Foo2hiperc_main, Foo2oak_main, Foo2ddst_main, Foo2hbpl2_main;

typedef struct _PAPER
{
    const char *name, *code;
    unsigned width, height;                 /* Dots */
    const char *upperLeft, *lowerRight;     /* The edges, dots */
} PAPER;

typedef struct _KIND
{
    PROGRAM *program;
    int duplex;
    unsigned wide;                          /* 2 if it has twice as many dots to the right as down */
    const PAPER *papers;
    unsigned paperCount;
    const char *gray, *color;               /* Options. No color, no color printer */
} KIND;

#define Foo2zjs     Foo2zjs_main
#define Foo2hp      Foo2hp_main
#define Foo2xqx     Foo2xqx_main
#define Foo2lava    Foo2lava_main
#define Foo2qpdl    Foo2qpdl_main
#define Foo2slx     Foo2slx_main
#define Foo2hiperc  Foo2hiperc_main
#define Foo2oak     Foo2oak_main
#define Foo2ddst    Foo2ddst_main
#define Foo2hbpl2   Foo2hbpl2_main

#include "models.h"

#define MODEL_COUNT (sizeof(Models) / sizeof(Models[0]))
#define DPI         600

void
FindDriver(const char *id, FOUND *found)
{
    FOUND_MEDIA *media;
    const KIND *kind;
    unsigned best = 0, i, x, y;
    int score;

    for (i = 0; i < MODEL_COUNT; i++)
    {
        score = ScoreName(id, Models[i].maker, Models[i].name);
        if (score > found->score)
        {
            found->score = score;
            best = i;
        }
    }
    if (!found->score)
        return;

    kind = &Kinds[Models[best].kind];
    snprintf(found->model, sizeof(found->model), "%u", Models[best].kind);
    snprintf(found->name, sizeof(found->name), "%s%s%s", strncmp(Models[best].name, "mc", 2) ? "" : Models[best].maker,
             strncmp(Models[best].name, "mc", 2) ? "" : " ", Models[best].name);
    found->color = kind->color != NULL;
    found->duplex = kind->duplex;
    found->back = BACK_NORMAL;
    found->dpi = DPI;

    /* These forget everything when they are switched off, and Windows' or Linux' driver tells them who they are again.
     * With the file, one says so in its ID (FWVER), and ippmon looks after that */
    if (Models[best].firmware)
        snprintf(found->firmware, sizeof(found->firmware), "%s", Models[best].firmware);

    /* Letter and its narrow brothers first, like everywhere */
    AddUsualMedia(found, 0, 0, 0, 0, 0);
    for (media = found->media; media < found->media + found->mediaCount; )
    {
        const char *name = MediaName(media->width, media->height);

        for (i = 0; i < kind->paperCount && strcmp(kind->papers[i].name, name); i++);
        if (i == kind->paperCount)
        {
            found->mediaCount--;
            memmove(media, media + 1, (found->media + found->mediaCount - media) * sizeof(*media));
            continue;
        }

        x = y = 0;
        sscanf(kind->papers[i].upperLeft, "%ux%u", &x, &y);
        media->left = x * 2540 / (DPI * kind->wide);
        media->top = y * 2540 / DPI;
        x = y = 0;
        sscanf(kind->papers[i].lowerRight, "%ux%u", &x, &y);
        media->right = x * 2540 / (DPI * kind->wide);
        media->bottom = y * 2540 / DPI;
        media++;
    }
}

/* THE PAGES *****************************************************************/

FILE *FooInput, *FooOutput;

static struct
{
    PAGES *pages;
    const KIND *kind;
    const PAPER *paper;
    int color, waiting;                 /* Waiting: the page's head is already read */
    unsigned char *data;
    size_t size, position;
} Feed;

/* Twice as many dots to the right */
static void
Widen(unsigned char *line, unsigned bytes)
{
    unsigned i, in, out;

    for (i = bytes; i-- > 0; )
    {
        in = line[i];
        for (out = 0; in; in &= in - 1)
        {
            unsigned bit = in & (~in + 1);
            out |= bit * bit * 3;
        }
        line[i * 2] = out >> 8;
        line[i * 2 + 1] = out & 0xFF;
    }
}

/* Packs four bits next to each other, how HP's Color LaserJet 1500 reads them */
static void
PackColors(unsigned char *out, unsigned char *const planes[4], unsigned width)
{
    unsigned c, x;

    memset(out, 0, (width + 1) / 2);
    for (x = 0; x < width; x++)
    {
        for (c = 0; c < 4; c++)
        {
            if (planes[c][x / 8] & (0x80 >> (x & 7)))
                out[x / 2] |= 0x80 >> (c + (x & 1) * 4);
        }
    }
}

/* Gets the next page ready. 0 if there is none */
static int
FeedPage(void)
{
    unsigned width = Feed.paper->width, height = Feed.paper->height, stride = (width + 7) / 8;
    unsigned dots = width / Feed.kind->wide, c, y, planes = Feed.color ? 4 : 1;
    int packed = Feed.color && Feed.kind->program == Foo2oak_main;
    static unsigned char *lines;
    unsigned char *bits[4], *out;
    const unsigned char *row;
    char head[32];
    size_t plane, headSize;

    if (!Feed.waiting && !NextPage(Feed.pages))
        return 0;
    Feed.waiting = 0;

    headSize = sprintf(head, "P4\n%u %u\n", width, height);
    plane = packed ? (size_t)((width + 1) / 2) * height : headSize + (size_t)stride * height;
    Feed.size = packed ? plane : plane * planes;
    Feed.position = 0;
    if (!Feed.data)
        Feed.data = malloc(Feed.size);
    if (!lines)
        lines = malloc((size_t)(stride + 2) * 4);
    if (!Feed.data || !lines)
    {
        fprintf(stderr, "Not enough memory\n");
        exit(5);
    }
    memset(Feed.data, 0, Feed.size);
    for (c = 0; c < planes && !packed; c++)
        memcpy(Feed.data + plane * c, head, headSize);

    for (y = 0; y < height; y++)
    {
        row = NextRow(Feed.pages);
        if (!row)
            break;
        for (c = 0; c < planes; c++)
            bits[c] = packed ? lines + (size_t)(stride + 2) * c : Feed.data + plane * c + headSize + (size_t)stride * y;
        if (Feed.kind->wide == 1 && !packed)
        {
            if (Feed.color)
                DitherColorRow(Feed.pages, row, 0, dots, bits);
            else
                DitherRow(Feed.pages, row, 0, dots, bits[0]);
            continue;
        }

        for (c = 0; c < planes; c++)
            bits[c] = lines + (size_t)(stride + 2) * c;
        if (Feed.color)
            DitherColorRow(Feed.pages, row, 0, dots, bits);
        else
            DitherRow(Feed.pages, row, 0, dots, bits[0]);
        if (packed)
        {
            PackColors(Feed.data + (size_t)((width + 1) / 2) * y, bits, width);
            continue;
        }
        for (c = 0; c < planes; c++)
        {
            Widen(bits[c], (dots + 7) / 8);
            out = Feed.data + plane * c + headSize + (size_t)stride * y;
            memcpy(out, bits[c], stride);
        }
    }
    return 1;
}

int
FooGetc(FILE *file)
{
    if (file != FooInput)
        return getc(file);
    if (Feed.position == Feed.size && !FeedPage())
        return EOF;
    return Feed.data[Feed.position++];
}

int
FooUngetc(int c, FILE *file)
{
    if (file != FooInput)
        return ungetc(c, file);
    if (c == EOF || !Feed.position)
        return EOF;
    Feed.position--;
    return c;
}

size_t
FooRead(void *data, size_t size, size_t count, FILE *file)
{
    size_t part, wanted = size * count, done = 0;

    if (file != FooInput)
        return fread(data, size, count, file);
    if (!wanted)
        return 0;
    while (done < wanted && (Feed.position < Feed.size || FeedPage()))
    {
        part = Feed.size - Feed.position;
        if (part > wanted - done)
            part = wanted - done;
        memcpy((char *)data + done, Feed.data + Feed.position, part);
        Feed.position += part;
        done += part;
    }
    return done / size;
}

/* They only ever read "%lu" */
int
FooScan(FILE *file, const char *format, unsigned long *number)
{
    int c, digits = 0;

    (void)format;
    *number = 0;
    while ((c = FooGetc(file)) >= '0' && c <= '9')
    {
        *number = *number * 10 + (c - '0');
        digits++;
    }
    FooUngetc(c, file);
    return digits ? 1 : 0;
}

void
FooExit(int code)
{
    if (!code && (fflush(FooOutput) || ferror(FooOutput)))
    {
        fprintf(stderr, "The disk is full\n");
        code = 4;
    }
    exit(code);
}

/* Not every compiler has one. Good enough for the options in models.h */
char *FooOptArg;
int FooOptInd = 1;

int
FooGetopt(int argc, char *const *argv, const char *options)
{
    const char *option;
    char *word;

    if (FooOptInd >= argc || argv[FooOptInd][0] != '-' || !argv[FooOptInd][1])
        return EOF;
    word = argv[FooOptInd++];
    option = strchr(options, word[1]);
    if (!option)
        return '?';
    FooOptArg = NULL;
    if (option[1] == ':')
    {
        if (word[2])
            FooOptArg = word + 2;
        else if (FooOptInd < argc)
            FooOptArg = argv[FooOptInd++];
        else
            return '?';
    }
    return (unsigned char)word[1];
}

int
PrintPages(const char *model, PAGES *pages, FILE *out)
{
    static char options[256], size[32], paper[64], duplex[8], left[32], right[32];
    unsigned number = atoi(model), i;
    char *arguments[32], *word;
    const char *name;
    int count = 0;

    if (number >= sizeof(Kinds) / sizeof(Kinds[0]))
        return 4;
    if (!NextPage(pages))
        return 7;
    if (pages->dpi != DPI)
        return 6;

    /* The first page says how the whole job is */
    Feed.pages = pages;
    Feed.kind = &Kinds[number];
    Feed.color = pages->color && Feed.kind->color;
    Feed.waiting = 1;
    name = MediaName(pages->width * 2540 / DPI, pages->height * 2540 / DPI);
    for (i = 0; i < Feed.kind->paperCount - 1 && strcmp(Feed.kind->papers[i].name, name); i++);
    if (strcmp(Feed.kind->papers[i].name, name))
        i = 0;
    Feed.paper = &Feed.kind->papers[i];

    snprintf(size, sizeof(size), "-g%ux%u", Feed.paper->width, Feed.paper->height);
    snprintf(paper, sizeof(paper), "-p%s", Feed.paper->code);
    snprintf(duplex, sizeof(duplex), "-d%d", !Feed.kind->duplex || !pages->duplex ? 1 : pages->tumble ? 3 : 2);
    snprintf(left, sizeof(left), "-u%s", Feed.paper->upperLeft);
    snprintf(right, sizeof(right), "-l%s", Feed.paper->lowerRight);
    snprintf(options, sizeof(options), "%s", Feed.color ? Feed.kind->color : Feed.kind->gray);

    arguments[count++] = "foo2zjs";
    for (word = strtok(options, " "); word && count < 24; word = strtok(NULL, " "))
        arguments[count++] = word;
    arguments[count++] = size;
    arguments[count++] = paper;
    arguments[count++] = duplex;
    arguments[count++] = "-n1";
    arguments[count++] = left;
    arguments[count++] = right;
    arguments[count] = NULL;

    /* Only somewhere to point at */
    FooInput = stdin;
    FooOutput = out;
    if (pages->file == stdin)
        FooInput = stderr;

    /* They leave with exit() if something is wrong */
    return Feed.kind->program(count, arguments);
}
