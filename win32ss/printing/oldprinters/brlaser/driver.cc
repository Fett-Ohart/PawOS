/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Brother's laser printers, with the help of brlaser
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Takes the place of brlaser's own main.cc, which gets its pages from CUPS.
 */

#include "../common/pawdrv.h"
#include "src/job.h"

/* An eighteenth of an inch on every side but the top, in points like in brlaser.drv */
#define EDGE        8
#define EDGE_TOP    16
#define HUNDREDTHS(points)  ((points) * 2540 / 72)

static const struct
{
    const char *name;
    const char *id;
    int duplex;
} Models[] =
{
#include "models.h"
};

#define MODEL_COUNT (sizeof(Models) / sizeof(Models[0]))

void
FindDriver(const char *id, FOUND *found)
{
    char maker[64], model[100];
    int score;
    unsigned i;

    for (i = 0; i < MODEL_COUNT; i++)
    {
        score = SameId(id, Models[i].id) ? SCORE_EXACT : ScoreName(id, "Brother", Models[i].name);
        if (score > found->score)
        {
            found->score = score;
            found->duplex = Models[i].duplex;
            snprintf(found->name, sizeof(found->name), "%s", Models[i].name);
        }
    }

    /* The others that speak its language. It has two names */
    if (!found->score && GetIdField(id, "MFG", "MANUFACTURER", maker, sizeof(maker)) && !strcmp(maker, "Brother") &&
        GetIdField(id, "MDL", "MODEL", model, sizeof(model)) && (SpeaksLanguage(id, "XL2HB") || SpeaksLanguage(id, "HBP")))
    {
        found->score = SCORE_LANGUAGE;
        snprintf(found->name, sizeof(found->name), "Brother %s", model);
    }
    if (!found->score)
        return;

    snprintf(found->model, sizeof(found->model), "brlaser");
    found->back = BACK_ROTATED;
    found->dpi = 600;
    AddUsualMedia(found, 0, HUNDREDTHS(EDGE), HUNDREDTHS(EDGE_TOP), HUNDREDTHS(EDGE), HUNDREDTHS(EDGE));
}

static PAGES *CurrentPages;
static unsigned CurrentLeft, CurrentWidth;

static bool
NextLine(std::vector<uint8_t> &line)
{
    const unsigned char *row = NextRow(CurrentPages);

    if (!row)
        return false;
    DitherRow(CurrentPages, row, CurrentLeft, CurrentWidth, line.data());
    return true;
}

int
PrintPages(const char *model, PAGES *pages, FILE *out)
{
    static const struct
    {
        const char *name, *brother;
    } Papers[] =
    {
        { "Letter", "LETTER" }, { "Legal", "LEGAL" }, { "Executive", "EXECUTIVE" }, { "A5", "A5" }, { "A6", "A6" },
        { "B5", "B5" }, { "EnvDL", "DL" }, { "EnvC5", "C5" }, { "EnvMonarch", "MONARCH" }, { "Env10", "COM10" },
    };
    const char *paper;
    page_params params = { };
    unsigned edge, i, lines, top;

    CurrentPages = pages;
    job job(out, "PawOS");
    while (NextPage(pages))
    {
        edge = EDGE * pages->dpi / 72;
        top = EDGE_TOP * pages->dpi / 72;
        if (pages->width <= 2 * edge + 8 || pages->height <= edge + top + 1)
            return 6;

        paper = MediaName(pages->width * 2540 / pages->dpi, pages->height * 2540 / pages->dpi);
        params.papersize = "A4";
        for (i = 0; i < sizeof(Papers) / sizeof(Papers[0]); i++)
        {
            if (!strcmp(paper, Papers[i].name))
                params.papersize = Papers[i].brother;
        }
        params.num_copies = 1;
        params.resolution = pages->dpi;
        params.duplex = pages->duplex;
        params.tumble = pages->tumble;
        params.sourcetray = "AUTO";
        params.mediatype = "PLAIN";

        /* brlaser gets what the printer can reach, without the edges */
        CurrentLeft = edge;
        CurrentWidth = pages->width - 2 * edge;
        for (i = 0; i < top; i++)
            NextRow(pages);
        lines = pages->height - top - edge;
        job.encode_page(params, lines, (CurrentWidth + 7) / 8, NextLine);
        while (NextRow(pages));
    }
    return job.pages() ? 0 : 7;
}
