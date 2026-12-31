/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     HP's inkjets and lasers, with the help of HP's own open driver hpcups
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 *
 * Takes the place of hpcups' HPCupsFilter.cpp, which gets its pages and settings from CUPS.
 */

#include <algorithm>
#include <cmath>
#include <vector>
#include "../common/pawdrv.h"
#include <time.h>
#include "src/CommonDefinitions.h"
#include "src/SystemServices.h"
#include "src/Job.h"

/* What the list of models is made of, see models.py. Lengths are in points */
typedef struct _PAPER
{
    unsigned char id;               /* HP's number for it */
    float width, height;
    float left, top, right, bottom; /* Edges the printer can't reach */
    bool duplex;                    /* Only for printing on both sides */
} PAPER;

typedef struct _SETTING
{
    unsigned short dpiX, dpiY;
    unsigned char space;            /* One of SPACE_ */
    signed char colorMode, quality, integer2;
    const char *modeName;
} SETTING;

typedef struct _KIND
{
    const char *language, *platform;
    short mechOffset, mechOffsetWide;
    unsigned char spd;
    short overX, overY;             /* 1/1000 inch */
    bool duplex, even;              /* even: a sheet has always both sides */
    unsigned char back;
    short media, subMedia;
    unsigned char source;
    unsigned short papers;          /* In PaperLists */
    SETTING color, gray;
    signed char integer1;           /* Which cartridges are in */
} KIND;

/* Numbers of CUPS */
#define SPACE_RGB   1
#define SPACE_K     3               /* Black dots */
#define SPACE_RGBW  17              /* Black dots apart from the colors */

#include "models.h"

#define MODEL_COUNT (sizeof(Models) / sizeof(Models[0]))

static unsigned
PageDpi(const KIND *kind)
{
    /* The finer one. The other gets the average of several dots */
    return kind->color.dpiX > kind->gray.dpiX ? kind->color.dpiX : kind->gray.dpiX;
}

void
FindDriver(const char *id, FOUND *found)
{
    const PAPER *paper;
    const KIND *kind;
    FOUND_MEDIA *media;
    unsigned best = 0, i;
    int score;

    for (i = 0; i < MODEL_COUNT; i++)
    {
        score = SameId(id, Models[i].id) ? SCORE_EXACT : ScoreName(id, "HP", Models[i].name);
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
    found->color = (kind->color.space != SPACE_K && kind->color.colorMode != 2);
    found->duplex = kind->duplex;
    found->back = kind->back;
    found->dpi = PageDpi(kind);

    paper = &Papers[PaperLists[kind->papers].first];
    for (i = 0; i < PaperLists[kind->papers].count; i++, paper++)
    {
        if (paper->duplex || found->mediaCount == sizeof(found->media) / sizeof(found->media[0]))
            continue;
        media = &found->media[found->mediaCount++];
        media->width = (unsigned)(paper->width * 2540 / 72 + 0.5);
        media->height = (unsigned)(paper->height * 2540 / 72 + 0.5);
        media->left = (unsigned)(paper->left * 2540 / 72 + 0.5);
        media->top = (unsigned)(paper->top * 2540 / 72 + 0.5);
        media->right = (unsigned)(paper->right * 2540 / 72 + 0.5);
        media->bottom = (unsigned)(paper->bottom * 2540 / 72 + 0.5);
    }
}

/* WHAT HPCUPS WRITES ********************************************************/

static FILE *Output;

SystemServices::SystemServices(int iLogLevel, int job_id, char *user_name) : m_iLogLevel(iLogLevel), m_fp(NULL)
{
}

SystemServices::~SystemServices()
{
}

DRIVER_ERROR
SystemServices::Send(const BYTE *pData, int iLength)
{
    return fwrite(pData, 1, iLength, Output) == (size_t)iLength ? NO_ERROR : IO_ERROR;
}

/* hpcups forgets to set some of its variables. Like this it's the same every time */
void *
operator new(size_t size)
{
    void *memory = calloc(1, size ? size : 1);

    if (!memory)
        exit(10);
    return memory;
}

void *
operator new[](size_t size)
{
    return operator new(size);
}

void operator delete(void *memory) noexcept { free(memory); }
void operator delete[](void *memory) noexcept { free(memory); }
void operator delete(void *memory, size_t) noexcept { free(memory); }
void operator delete[](void *memory, size_t) noexcept { free(memory); }

/* THE PAGES *****************************************************************/

static const PAPER *
FindPaper(const KIND *kind, const PAGES *pages)
{
    const PAPER *best = NULL, *paper = &Papers[PaperLists[kind->papers].first];
    float away, bestAway = 0, height = pages->height * 72.0f / pages->dpi, width = pages->width * 72.0f / pages->dpi;
    unsigned i;

    for (i = 0; i < PaperLists[kind->papers].count; i++, paper++)
    {
        if (paper->duplex && !(kind->duplex && pages->duplex))
            continue;
        away = std::fabs(paper->width - width) + std::fabs(paper->height - height);
        /* Paper for both sides comes first. Some of it says it's an eighth of an inch shorter than it is */
        if (paper->duplex)
            away = std::min(away, std::fabs(paper->width - width) + std::fabs(paper->height + 9 - height)) - 2;
        if (!best || away < bestAway)
        {
            best = paper;
            bestAway = away;
        }
    }
    return best;
}

class PageWriter
{
public:
    PageWriter(const KIND *kind, PAGES *pages, bool noGray) :
        m_kind(kind), m_set((pages->color || noGray) ? &kind->color : &kind->gray), m_noGray(noGray), m_pages(pages), m_paper(FindPaper(kind, pages)),
        m_services(0, 1, NULL)
    {
    }

    bool Start()
    {
        MediaAttributes *media = &m_attributes.media_attributes;
        QualityAttributes *quality = &m_attributes.quality_attributes;
        time_t now = time(NULL);

        memset(&m_attributes, 0, sizeof(m_attributes));
        quality->media_type = m_kind->media;
        quality->media_subtype = m_kind->subMedia;
        quality->print_quality = m_set->quality;
        quality->horizontal_resolution = m_set->dpiX;
        quality->vertical_resolution = quality->actual_vertical_resolution = m_set->dpiY;
        snprintf(quality->print_mode_name, sizeof(quality->print_mode_name), "%s", m_set->modeName);

        media->pcl_id = m_paper->id;
        /* CUPS hands these on in whole points, so hpcups is used to that */
        media->physical_width = (int)m_paper->width * m_set->dpiX / 72;
        media->physical_height = (int)m_paper->height * m_set->dpiY / 72;
        media->printable_width = Dots(m_paper->width - m_paper->left - m_paper->right, m_set->dpiX);
        media->printable_height = Dots(m_paper->height - m_paper->top - m_paper->bottom, m_set->dpiY);
        media->printable_start_x = (int)m_paper->left * m_set->dpiX / 72;
        media->printable_start_y = ((int)m_paper->height - (int)(m_paper->height - m_paper->top + 0.001f)) * m_set->dpiY / 72;
        media->horizontal_overspray = m_kind->overX * m_set->dpiX / 1000;
        media->vertical_overspray = m_kind->overY * m_set->dpiY / 1000;
        media->left_overspray = media->horizontal_overspray / 2;
        media->top_overspray = media->vertical_overspray / 2;

        m_attributes.color_mode = m_set->colorMode;
        m_attributes.media_source = m_kind->source;
        m_attributes.print_borderless = (m_paper->left == 0);
        m_attributes.e_duplex_mode = !(m_kind->duplex && m_pages->duplex) ? DUPLEXMODE_NONE : m_pages->tumble ? DUPLEXMODE_TABLET : DUPLEXMODE_BOOK;
        m_attributes.krgb_mode = (m_set->space == SPACE_RGBW);
        m_attributes.mech_offset = (m_paper->width > 612 && m_kind->mechOffsetWide) ? m_kind->mechOffsetWide : m_kind->mechOffset;
        m_attributes.HPSPDClass = m_kind->spd;
        m_attributes.integer_values[0] = m_paper->id;
        m_attributes.integer_values[1] = m_kind->integer1;
        m_attributes.integer_values[2] = m_set->integer2;
        m_attributes.integer_values[6] = m_kind->subMedia;
        m_attributes.job_id = 1;

        /* Nothing about the user or the PC goes to the printer */
        strcpy(m_attributes.job_title, "PawOS");
        strcpy(m_attributes.user_name, "PawOS");
        strcpy(m_attributes.host_name, "PawOS");
        strcpy(m_attributes.os_name, "PawOS");
        strcpy(m_attributes.driver_name, "hpcups");
        strftime(m_attributes.job_start_time, sizeof(m_attributes.job_start_time), "%a %b %d %H:%M:%S %Y", localtime(&now));
        snprintf(m_attributes.printer_platform, sizeof(m_attributes.printer_platform), "%s", m_kind->platform);
        snprintf(m_attributes.printer_language, sizeof(m_attributes.printer_language), "%s", m_kind->language);

        m_width = media->printable_width;
        m_height = media->printable_height;
        /* hpcups reads a little past the end here and there */
        m_dots.resize(m_width + 64);
        m_colors.resize(m_width * 3 + 64);
        m_sums.resize(m_width * 3);
        m_counts.resize(m_width);
        return m_job.Init(&m_services, &m_attributes, EncapsulatorFactory::GetEncapsulator(m_attributes.printer_language)) == NO_ERROR;
    }

    bool Fits() const
    {
        return m_set == ((m_pages->color || m_noGray) ? &m_kind->color : &m_kind->gray) && m_paper == FindPaper(m_kind, m_pages) &&
               (m_attributes.e_duplex_mode != DUPLEXMODE_NONE) == (m_kind->duplex && m_pages->duplex);
    }

    /* Prints the page that "pages" stands at, or an empty one */
    bool Page(bool empty)
    {
        int y;

        if (m_job.StartPage(&m_attributes) != NO_ERROR)
            return false;
        m_row = NULL;
        m_rowNumber = -1;
        for (y = 0; y < m_height; y++)
        {
            if (!Line(y, empty))
                return false;
        }
        m_job.NewPage();
        return !ferror(Output);
    }

    void End()
    {
        m_job.Cleanup();
    }

private:
    static int Dots(float points, int dpi)
    {
        return (int)(points * dpi / 72 + 0.5f);
    }

    /* Row "number" of the page, or NULL below it. Only ever goes down */
    const unsigned char *Row(int number)
    {
        while (m_rowNumber < number)
        {
            m_row = NextRow(m_pages);
            m_rowNumber++;
            if (!m_row)
                m_rowNumber = 0x7FFFFFFF;
        }
        return m_row;
    }

    bool Line(int y, bool empty)
    {
        const int pixel = m_pages->color ? 3 : 1, dpi = m_pages->dpi;
        const unsigned char *row;
        int from, to, source, x;
        bool white = true;
        unsigned i;

        if (m_set->space == SPACE_K)
        {
            row = empty ? NULL : Row(m_attributes.media_attributes.printable_start_y + y);
            if (row)
                DitherRow(m_pages, row, m_attributes.media_attributes.printable_start_x, m_width, &m_dots[0]);
            else
                memset(&m_dots[0], 0, m_dots.size());
            /* Some lasers get the page wrong if it begins with white (hpcups knows about it) */
            if (!y && !strcmp(m_kind->language, "ljmono"))
                m_dots[0] = 1;
            for (i = 0; i < (m_width + 7u) / 8 && white; i++)
                white = !m_dots[i];
            return m_job.SendRasters(white ? NULL : &m_dots[0], NULL) == NO_ERROR;
        }

        if (!empty)
        {
            std::fill(m_sums.begin(), m_sums.end(), 0);
            std::fill(m_counts.begin(), m_counts.end(), 0);
            from = (m_attributes.media_attributes.printable_start_y + y) * dpi / m_set->dpiY;
            to = (m_attributes.media_attributes.printable_start_y + y + 1) * dpi / m_set->dpiY;
            for (source = from; source < to || source == from; source++)
            {
                row = Row(source);
                if (!row)
                    break;
                for (x = 0; x < m_width; x++)
                {
                    int left = (m_attributes.media_attributes.printable_start_x + x) * dpi / m_set->dpiX;
                    int right = (m_attributes.media_attributes.printable_start_x + x + 1) * dpi / m_set->dpiX;
                    do
                    {
                        if (left >= (int)m_pages->width)
                            break;
                        const unsigned char *p = row + left * pixel;
                        m_sums[x * 3] += p[0];
                        m_sums[x * 3 + 1] += p[pixel / 2];
                        m_sums[x * 3 + 2] += p[pixel - 1];
                        m_counts[x]++;
                    } while (++left < right);
                }
            }
            memset(&m_dots[0], 0, m_dots.size());
            for (x = 0; x < m_width; x++)
            {
                unsigned char *p = &m_colors[x * 3];
                for (i = 0; i < 3; i++)
                    p[i] = m_counts[x] ? m_sums[x * 3 + i] / m_counts[x] : 0xFF;
                if ((p[0] & p[1] & p[2]) == 0xFF)
                    continue;
                white = false;
                if (m_set->space == SPACE_RGBW && !(p[0] | p[1] | p[2]))
                {
                    m_dots[x / 8] |= 0x80 >> (x & 7);
                    p[0] = p[1] = p[2] = 0xFF;
                }
            }
        }
        return m_job.SendRasters((white || m_set->space != SPACE_RGBW) ? NULL : &m_dots[0], white ? NULL : &m_colors[0]) == NO_ERROR;
    }

    const KIND *m_kind;
    const SETTING *m_set;
    bool m_noGray;
    PAGES *m_pages;
    const PAPER *m_paper;
    SystemServices m_services;
    JobAttributes m_attributes;
    Job m_job;
    int m_width, m_height;
    const unsigned char *m_row;
    int m_rowNumber;
    std::vector<unsigned char> m_dots, m_colors;
    std::vector<unsigned> m_sums, m_counts;
};

int
PrintPages(const char *model, PAGES *pages, FILE *out)
{
    unsigned number = atoi(model), printed = 0;
    PageWriter *writer = NULL;
    bool noGray = false;
    const KIND *kind;
    int result = 7;

    if (number >= sizeof(Kinds) / sizeof(Kinds[0]))
        return 4;
    kind = &Kinds[number];
    Output = out;

    while (NextPage(pages))
    {
        if (kind->gray.space == SPACE_K && pages->dpi != kind->gray.dpiX)
        {
            result = 6;
            break;
        }

        /* Other paper needs a new job, hpcups only looks at the first page */
        if (writer && !writer->Fits())
        {
            writer->End();
            delete writer;
            writer = NULL;
        }
        if (!writer)
        {
            writer = new PageWriter(kind, pages, noGray);
            printed = 0;
            if (!writer->Start())
            {
                /* HP's list says that some can print with black ink only, but hpcups can't. Gray out of color ink then */
                delete writer;
                noGray = true;
                writer = new PageWriter(kind, pages, noGray);
                if (!writer->Start())
                {
                    delete writer;
                    return 8;
                }
            }
        }
        result = writer->Page(false) ? 0 : 9;
        if (result)
            break;
        printed++;
    }

    if (writer)
    {
        if (!result && kind->duplex && pages->duplex && kind->even && (printed & 1))
            result = writer->Page(true) ? 0 : 9;
        writer->End();
        delete writer;
    }
    return result;
}
