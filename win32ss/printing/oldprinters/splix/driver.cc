/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Samsung's lasers and the Xerox, Dell, Lexmark and Toshiba ones it made, with the help of SpliX
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Takes the place of SpliX' rastertoqpdl.cpp, rendering.cpp and document.cpp, which get their pages from CUPS,
 * and of the part of ppdfile.cpp that reads PPD files.
 */

#include "../common/pawdrv.h"
#include <math.h>
#include "src/errlog.h"
#include "src/ppdfile.h"
#include "src/request.h"
#include "src/printer.h"
#include "src/page.h"
#include "src/colors.h"
#include "src/compress.h"
#include "src/qpdl.h"

typedef struct _KIND
{
    bool color, duplex;
    unsigned char back;
    unsigned char compression;
    const char *version, *packetSize, *header, *reverseDuplex, *economy, *jamRecovery, *density, *edges, *altitude;
    float marginX, marginY;             /* Points */
} KIND;

#include "models.h"

#define MODEL_COUNT (sizeof(Models) / sizeof(Models[0]))
#define HUNDREDTHS(points)  ((unsigned)((points) * 2540 / 72))

/* Letter, with the names that SpliX knows */
static const struct
{
    const char *name, *splix;
    float width, height;
} Papers[] =
{
    { "Letter", "Letter", 612, 792 },
    { "Legal", "Legal", 612, 1008 },
    { "A4", "A4", 595, 842 },
    { "Executive", "Executive", 522, 756 },
    { "A5", "A5", 420, 595 },
    { "A6", "A6", 297, 420 },
    { "B5", "B5", 516, 729 },
    { "Env10", "Env10", 297, 684 },
    { "EnvMonarch", "Monarch", 279, 540 },
    { "EnvDL", "DL", 312, 624 },
    { "EnvC5", "C5", 459, 649 },
};

FILE *SplixOutput;

void
FindDriver(const char *id, FOUND *found)
{
    const KIND *kind;
    unsigned best = 0, i;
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
    snprintf(found->name, sizeof(found->name), "%s", Models[best].name);
    found->color = kind->color;
    found->duplex = kind->duplex;
    found->back = kind->back;
    found->dpi = 600;
    AddUsualMedia(found, 0, HUNDREDTHS(kind->marginX), HUNDREDTHS(kind->marginY), HUNDREDTHS(kind->marginX), HUNDREDTHS(kind->marginY));
}

/* WHAT SPLIX WANTS TO KNOW **************************************************/

PPDFile::PPDFile(const struct _KIND *kind, const char *paper, const char *duplex, bool color) :
    _ppd(kind), _paper(paper), _duplex(duplex), _colorModel(color ? "CMYK" : "Gray")
{
}

PPDFile::~PPDFile()
{
}

PPDValue
PPDFile::get(const char *name, const char *opt)
{
    const struct
    {
        const char *name, *value;
    } answers[] =
    {
        { "BandSize", "128" },
        { "PacketSize", _ppd->packetSize },
        { "Manufacturer", "PawOS" },
        { "ModelName", "PawOS" },
        { "ColorDevice", _ppd->color ? "True" : "False" },
        { "QPDLVersion", _ppd->version },
        { "DocHeaderValues", _ppd->header },
        { "BeginPJL", "<1B>%-12345X" },
        { "EndPJL", "<09><1B>%-12345X" },
        { "ReverseDuplex", _ppd->reverseDuplex },
        { "Duplex", _duplex },
        { "PageSize", _paper },
        { "InputSlot", "Auto" },
        { "EconoMode", _ppd->economy },
        { "JamRecovery", _ppd->jamRecovery },
        { "ColorModel", _colorModel },
        { "MediaType", "OFF" },
        { "Altitude", _ppd->altitude },
        { "TonerDensity", _ppd->density },
        { "SRTMode", _ppd->edges },
        /* Not here: PowerSave. How long the printer stays awake is its own setting */
    };
    PPDValue value;
    unsigned i;

    for (i = 0; i < sizeof(answers) / sizeof(answers[0]); i++)
    {
        if (!strcmp(answers[i].name, name) && answers[i].value)
            value.set(answers[i].value);
    }
    return value;
}

PPDValue
PPDFile::getPageSize(const char *name)
{
    PPDValue value;
    unsigned i;

    for (i = 0; i < sizeof(Papers) / sizeof(Papers[0]); i++)
    {
        if (!strcmp(Papers[i].splix, name))
            value.set(Papers[i].width, Papers[i].height, _ppd->marginX, _ppd->marginY);
    }
    return value;
}

/* THE PAGES *****************************************************************/

static Page *
LoadPage(const Request &request, const KIND *kind, PAGES *pages, bool color)
{
    unsigned char *planes[4];
    const unsigned char *row;
    unsigned dpi = pages->dpi, edgeX, edgeY, height, i, line, stride, width, x, y;
    Page *page = new Page;

    page->setXResolution(dpi);
    page->setYResolution(dpi);
    width = ((unsigned)ceil(request.printer()->pageWidth() * dpi / 72) + 7) & ~7;
    height = (unsigned)ceil(request.printer()->pageHeight() * dpi / 72);
    stride = width / 8;
    page->setWidth(width);
    page->setHeight(height);
    page->setColorsNr(color ? 4 : 1);
    page->setPageNr(pages->number);
    page->setCompression(kind->compression);
    page->setCopiesNr(1);

    for (i = 0; i < (color ? 4u : 1u); i++)
    {
        planes[i] = new unsigned char[(size_t)stride * height];
        memset(planes[i], 0, (size_t)stride * height);
        page->setPlaneBuffer(i, planes[i]);
    }

    /* The edges stay white */
    edgeX = ((unsigned)ceil(kind->marginX * dpi / 72) + 7) / 8;
    edgeY = (unsigned)ceil(kind->marginY * dpi / 72);
    line = stride - 2 * edgeX;
    x = edgeX * 8;
    for (y = 0; y < height - edgeY; y++)
    {
        row = NextRow(pages);
        if (!row)
            break;
        if (y < edgeY)
            continue;
        if (color)
        {
            unsigned char *bits[4];

            for (i = 0; i < 4; i++)
                bits[i] = planes[i] + (size_t)stride * y + edgeX;
            DitherColorRow(pages, row, x, line * 8, bits);
        }
        else
        {
            DitherRow(pages, row, x, line * 8, planes[0] + (size_t)stride * y + edgeX);
        }
    }
    return page;
}

int
PrintPages(const char *model, PAGES *pages, FILE *out)
{
    unsigned number = atoi(model);
    bool color = false, duplex = false;
    const char *paper = NULL, *name;
    PPDFile *ppd = NULL;
    Request *request = NULL;
    const KIND *kind;
    int result = 7;
    unsigned i;
    Page *page;

    if (number >= sizeof(Kinds) / sizeof(Kinds[0]))
        return 4;
    kind = &Kinds[number];
    SplixOutput = out;

    while (NextPage(pages))
    {
        name = MediaName(pages->width * 2540 / pages->dpi, pages->height * 2540 / pages->dpi);
        for (i = 0; i < sizeof(Papers) / sizeof(Papers[0]) - 1 && strcmp(Papers[i].name, name); i++);
        name = Papers[i].splix;

        /* Other paper needs a new job */
        if (!request || strcmp(name, paper) || color != (kind->color && pages->color) || duplex != (kind->duplex && pages->duplex))
        {
            if (request)
            {
                request->printer()->sendPJLFooter(*request);
                delete request;
                delete ppd;
            }
            paper = name;
            color = kind->color && pages->color;
            duplex = kind->duplex && pages->duplex;
            ppd = new PPDFile(kind, paper, !duplex ? "None" : pages->tumble ? "DuplexTumble" : "DuplexNoTumble", color);
            request = new Request;
            /* Nothing about the user goes to the printer */
            if (!request->loadRequest(ppd, "PawOS", "PawOS", "PawOS", 1) ||
                !request->printer()->sendPJLHeader(*request, kind->compression, pages->dpi, pages->dpi))
            {
                return 8;
            }
        }

        page = LoadPage(*request, kind, pages, color);
        applyBlackOptimization(page);
        result = (compressPage(*request, page) && renderPage(*request, page)) ? 0 : 9;
        delete page;
        if (result || ferror(out))
            break;
    }

    if (request)
    {
        request->printer()->sendPJLFooter(*request);
        delete request;
        delete ppd;
    }
    return result;
}
