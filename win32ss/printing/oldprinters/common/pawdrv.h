/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What all driver programs have in common
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Every family of drivers is a program of its own that ippmon.dll starts:
 *
 *   program find "MFG:EPSON;MDL:Stylus C86;CMD:ESCPL2;"
 *       writes what it knows about this printer to the standard output, or nothing (see FOUND)
 *   program print model pages.pwg out.prn
 *       turns PWG Raster into what the printer wants to hear. With - - it reads and writes the standard ones
 *
 * Plain C without Windows, so that everything can be tried on any PC.
 */

#ifndef _PAWDRV_H_
#define _PAWDRV_H_

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How sure a program is that the driver fits */
#define SCORE_EXACT     100     /* The printer's own ID is in the list */
#define SCORE_NAME      90      /* The name is the same */
#define SCORE_CLOSE     70      /* The name is the same but for words like "Stylus" */
#define SCORE_LANGUAGE  30      /* Speaks a language that many printers share */

/* The back of a sheet that is turned over its long edge, like in PWG Raster's sheet back */
#define BACK_NORMAL     0
#define BACK_FLIPPED    1
#define BACK_ROTATED    2
#define BACK_TUMBLE     3

typedef struct _FOUND_MEDIA
{
    unsigned width, height;                 /* 1/100 mm, upright */
    unsigned left, top, right, bottom;      /* Edges the printer can't reach */
} FOUND_MEDIA;

typedef struct _FOUND
{
    int score;                              /* 0 if there is no driver */
    char model[128];                        /* Handed back in "print" */
    char name[128];
    int color;
    int duplex;
    int back;                               /* How it wants the back of a sheet, see BACK_ */
    unsigned dpi;                           /* The pages should come with this many dots */
    char firmware[32];                      /* What the printer needs to be sent first, "" for nothing */
    unsigned mediaCount;
    FOUND_MEDIA media[64];
} FOUND;

/* The pages. All of it is 8 bits per color, RGB or gray, white is 255 */
typedef struct _PAGES
{
    FILE *file;
    unsigned number;                        /* Of this page, from 1 */
    unsigned width, height, dpi;            /* Of this page */
    int color, duplex, tumble;
    unsigned row;                           /* The next one that comes */
    unsigned repeat;
    unsigned char *line;
} PAGES;

/* Reads the next page's head. 0 if there is none */
int NextPage(PAGES *pages);
/* The next row, or NULL behind the last one or if the file is damaged */
const unsigned char *NextRow(PAGES *pages);

/* Reads "MFG" or another field of the printer's ID. 0 if it isn't there */
int GetIdField(const char *id, const char *field, const char *otherName, char *out, size_t size);
/* Whether the printer understands this language ("CMD" of its ID) */
int SpeaksLanguage(const char *id, const char *language);
/* How well a printer's ID fits a driver's maker and name. May answer 0 */
int ScoreName(const char *id, const char *maker, const char *name);
/* Compares two IDs by maker and model */
int SameId(const char *id, const char *other);

/* Adds the usual papers with these edges (1/100 mm). Up to maxWidth wide, 0 for no limit */
void AddUsualMedia(FOUND *found, unsigned maxWidth, unsigned left, unsigned top, unsigned right, unsigned bottom);
/* The usual name of a paper (1/100 mm) as CUPS has it, like "Letter" or "A4". The nearest one if it isn't known */
const char *MediaName(unsigned width, unsigned height);

/* Turns a row of gray or RGB into black dots for laser printers. The highest bit is the leftmost dot, 1 is black.
 * Leaves out what is left of "left" */
void DitherRow(const PAGES *pages, const unsigned char *row, unsigned left, unsigned width, unsigned char *bits);

/* The same for color lasers: cyan, magenta, yellow and black */
void DitherColorRow(const PAGES *pages, const unsigned char *row, unsigned left, unsigned width, unsigned char *const bits[4]);

/* What a family of drivers has to have */
void FindDriver(const char *id, FOUND *found);
int PrintPages(const char *model, PAGES *pages, FILE *out);     /* 0 for success, like a program */

extern char ProgramFolder[];                /* With a slash at the end */

#ifdef __cplusplus
}
#endif

#endif /* _PAWDRV_H_ */
