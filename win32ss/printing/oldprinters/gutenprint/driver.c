/*
 * PROJECT:     PawOS drivers for older printers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gutenprint: older printers from Epson, Canon, HP and many others
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#include <gutenprint/gutenprint.h>
#include "../common/pawdrv.h"

#define POINTS_TO_HMM(points)   ((unsigned)((points) * 2540.0 / 72.0 + 0.5))

/* The papers worth showing, the drivers know hundreds */
static const char *const Papers[] =
{
    "Letter", "Legal", "Executive", "Statement", "Tabloid", "A4", "A3", "A5", "A6", "B4", "B5",
    "w288h432", "w360h504", "4x6", "5x7", "8x10", "w100mmh150mm", "w5h7", "w4h6", "Postcard",
    "COM10", "DL", "C5", "C6", "Monarch"
};

static void
WriteOut(void *file, const char *data, size_t size)
{
    fwrite(data, 1, size, (FILE*)file);
}

static void
WriteError(void *file, const char *data, size_t size)
{
    fwrite(data, 1, size, stderr);
}

static int
HasChoice(stp_vars_t *v, const char *parameter, const char *choice)
{
    stp_parameter_t p;
    int has;

    stp_describe_parameter(v, parameter, &p);
    has = p.p_type == STP_PARAMETER_TYPE_STRING_LIST && p.is_active && p.bounds.str &&
          stp_string_list_is_present(p.bounds.str, choice);
    stp_parameter_description_destroy(&p);
    return has;
}

/* FINDING THE DRIVER ********************************************************/

static const stp_printer_t *
FindGeneric(const char *id)
{
    /* Languages that printers of many makers share. The best one first */
    static const struct { const char *language, *driver; } Generic[] =
    {
        { "PCL5C", "pcl-g_c_l" }, { "PCL5c", "pcl-g_c_l" },
        { "PCL5", "pcl-g_5e_l" }, { "PCLXL", "pcl-g_6_l" }, { "PCL6", "pcl-g_6_l" }, { "PCL4", "pcl-g_4_l" }, { "PCL", "pcl-g_5e_l" },
        { "POSTSCRIPT", "ps2" }, { "PostScript", "ps2" }, { "PS", "ps2" },
    };
    char commands[512];
    unsigned i;

    /* PCL3 is for ink printers, and those that say PCL without a number may mean that. They need their own driver */
    if (SpeaksLanguage(id, "PCL3") || SpeaksLanguage(id, "LIDIL"))
        return NULL;
    GetIdField(id, "CMD", "COMMAND SET", commands, sizeof(commands));
    for (i = 0; i < sizeof(Generic) / sizeof(Generic[0]); i++)
    {
        if (SpeaksLanguage(id, Generic[i].language))
            return stp_get_printer_by_driver(Generic[i].driver);
    }
    return NULL;
}

static void
AddMedia(FOUND *found, stp_vars_t *v, const char *name)
{
    const stp_papersize_t *paper = stp_describe_papersize(v, name);
    FOUND_MEDIA *media = &found->media[found->mediaCount];
    stp_dimension_t bottom, left, right, top;
    unsigned i;

    if (!paper || paper->width <= 0 || paper->height <= 0 || found->mediaCount == sizeof(found->media) / sizeof(found->media[0]))
        return;

    media->width = POINTS_TO_HMM(paper->width);
    media->height = POINTS_TO_HMM(paper->height);
    if (media->width > media->height)
        return;
    for (i = 0; i < found->mediaCount; i++)
    {
        if (abs((int)found->media[i].width - (int)media->width) < 60 && abs((int)found->media[i].height - (int)media->height) < 60)
            return;
    }

    stp_set_string_parameter(v, "PageSize", name);
    stp_set_page_width(v, paper->width);
    stp_set_page_height(v, paper->height);
    stp_get_imageable_area(v, &left, &right, &bottom, &top);
    media->left = left > 0 ? POINTS_TO_HMM(left) : 0;
    media->top = top > 0 ? POINTS_TO_HMM(top) : 0;
    media->right = right < paper->width ? POINTS_TO_HMM(paper->width - right) : 0;
    media->bottom = bottom < paper->height ? POINTS_TO_HMM(paper->height - bottom) : 0;
    found->mediaCount++;
}

void
FindDriver(const char *id, FOUND *found)
{
    const char *known;
    const stp_printer_t *best = NULL, *printer;
    int count, i, score;
    stp_parameter_t p;
    stp_vars_t *v;
    unsigned k;

    if (stp_init())
        return;

    count = stp_printer_model_count();
    for (i = 0; i < count && found->score < SCORE_EXACT; i++)
    {
        printer = stp_get_printer_by_index(i);
        /* Only helpers for programs that make their own dots */
        if (!strcmp(stp_printer_get_family(printer), "raw"))
            continue;

        known = stp_printer_get_device_id(printer);
        if (known && known[0] && SameId(id, known))
            score = SCORE_EXACT;
        else
            score = ScoreName(id, stp_printer_get_manufacturer(printer), stp_printer_get_long_name(printer));
        if (score > found->score)
        {
            found->score = score;
            best = printer;
        }
    }
    if (!best)
    {
        best = FindGeneric(id);
        if (!best)
            return;
        found->score = SCORE_LANGUAGE;
    }

    snprintf(found->model, sizeof(found->model), "%s", stp_printer_get_driver(best));
    snprintf(found->name, sizeof(found->name), "%s", stp_printer_get_long_name(best));

    v = stp_vars_create();
    stp_set_errfunc(v, WriteError);
    stp_set_printer_defaults(v, best);

    stp_describe_parameter(v, "PrintingMode", &p);
    found->color = p.p_type == STP_PARAMETER_TYPE_STRING_LIST && p.bounds.str &&
                   stp_string_list_is_present(p.bounds.str, "Color");
    stp_parameter_description_destroy(&p);
    found->duplex = HasChoice(v, "Duplex", "DuplexNoTumble");
    /* Toner in black and white makes crisp letters, so it's worth sending more dots */
    found->dpi = (found->color || strcmp(stp_printer_get_family(best), "pcl")) ? 300 : 600;

    stp_describe_parameter(v, "PageSize", &p);
    if (p.p_type == STP_PARAMETER_TYPE_STRING_LIST && p.bounds.str)
    {
        for (k = 0; k < sizeof(Papers) / sizeof(Papers[0]); k++)
        {
            if (stp_string_list_is_present(p.bounds.str, Papers[k]))
                AddMedia(found, v, Papers[k]);
        }
        /* Label and photo printers have papers of their own */
        for (k = 0; !found->mediaCount && k < stp_string_list_count(p.bounds.str); k++)
            AddMedia(found, v, stp_string_list_param(p.bounds.str, k)->name);
    }
    stp_parameter_description_destroy(&p);
    stp_vars_destroy(v);

    if (!found->mediaCount)
        found->score = 0;
}

/* THE PAGES *****************************************************************/

typedef struct _CROP
{
    PAGES *pages;
    int left, top, width, height;       /* The part of the page that can be printed, in dots */
    int row;                            /* The next one of that part */
    int failed;
} CROP;

static void NoInit(stp_image_t *image) { }
static int GetWidth(stp_image_t *image) { return ((CROP*)image->rep)->width; }
static int GetHeight(stp_image_t *image) { return ((CROP*)image->rep)->height; }
static const char *GetAppName(stp_image_t *image) { return "PawOS"; }

static stp_image_status_t
GetRow(stp_image_t *image, unsigned char *data, size_t limit, int row)
{
    CROP *crop = image->rep;
    const unsigned char *line = NULL;
    int pixel = crop->pages->color ? 3 : 1;

    /* It may leave rows out, but never goes back */
    while (crop->row <= row)
    {
        do
        {
            line = NextRow(crop->pages);
            if (!line)
            {
                crop->failed = 1;
                return STP_IMAGE_STATUS_ABORT;
            }
        }
        while ((int)crop->pages->row <= crop->top);
        crop->row++;
    }
    line = crop->pages->line;
    memcpy(data, line + crop->left * pixel, crop->width * pixel);
    return STP_IMAGE_STATUS_OK;
}

static void
ChoosePaper(stp_vars_t *v, double width, double height)
{
    const stp_papersize_t *paper;
    double best = 6.0, off;
    int i;
    stp_parameter_t p;

    stp_set_page_width(v, width);
    stp_set_page_height(v, height);

    stp_describe_parameter(v, "PageSize", &p);
    if (p.p_type == STP_PARAMETER_TYPE_STRING_LIST && p.bounds.str)
    {
        for (i = 0; i < (int)stp_string_list_count(p.bounds.str); i++)
        {
            paper = stp_describe_papersize(v, stp_string_list_param(p.bounds.str, i)->name);
            if (!paper || paper->width <= 0 || paper->height <= 0)
                continue;
            off = abs((int)(paper->width - width)) + abs((int)(paper->height - height));
            if (off < best)
            {
                best = off;
                stp_set_string_parameter(v, "PageSize", stp_string_list_param(p.bounds.str, i)->name);
                stp_set_page_width(v, paper->width);
                stp_set_page_height(v, paper->height);
            }
        }
    }
    stp_parameter_description_destroy(&p);
}

int
PrintPages(const char *model, PAGES *pages, FILE *out)
{
    CROP crop;
    const stp_printer_t *printer;
    double scale;
    int started = 0, result = 0;
    stp_dimension_t bottom, height, left, right, top, width;
    stp_image_t image = { NoInit, NoInit, GetWidth, GetHeight, GetRow, GetAppName, NoInit, &crop };
    stp_vars_t *defaults, *v = NULL;

    if (stp_init() || !(printer = stp_get_printer_by_driver(model)))
    {
        fprintf(stderr, "No driver %s\n", model);
        return 5;
    }

    defaults = stp_vars_create();
    stp_set_outfunc(defaults, WriteOut);
    stp_set_outdata(defaults, out);
    stp_set_errfunc(defaults, WriteError);
    stp_set_printer_defaults(defaults, printer);
    stp_set_string_parameter(defaults, "JobMode", "Job");
    stp_set_string_parameter(defaults, "ChannelBitDepth", "8");
    if (HasChoice(defaults, "ImageType", "TextGraphics"))
        stp_set_string_parameter(defaults, "ImageType", "TextGraphics");

    while (NextPage(pages))
    {
        if (v)
            stp_vars_destroy(v);
        v = stp_vars_create_copy(defaults);

        stp_set_string_parameter(v, "InputImageType", pages->color ? "RGB" : "Whitescale");
        if (HasChoice(v, "PrintingMode", pages->color ? "Color" : "BW"))
            stp_set_string_parameter(v, "PrintingMode", pages->color ? "Color" : "BW");
        if (pages->duplex && HasChoice(v, "Duplex", "DuplexNoTumble"))
            stp_set_string_parameter(v, "Duplex", pages->tumble ? "DuplexTumble" : "DuplexNoTumble");
        else if (HasChoice(v, "Duplex", "None"))
            stp_set_string_parameter(v, "Duplex", "None");

        scale = pages->dpi / 72.0;
        ChoosePaper(v, pages->width / scale, pages->height / scale);
        stp_get_media_size(v, &width, &height);
        stp_get_imageable_area(v, &left, &right, &bottom, &top);

        /* Paper sizes are rounded to points, so the page may be a dot smaller */
        memset(&crop, 0, sizeof(crop));
        crop.pages = pages;
        crop.left = left > 0 ? (int)(left * scale + 0.5) : 0;
        crop.top = top > 0 ? (int)(top * scale + 0.5) : 0;
        crop.width = (int)((right - (left > 0 ? left : 0)) * scale + 0.5);
        crop.height = (int)((bottom - (top > 0 ? top : 0)) * scale + 0.5);
        if (crop.width > (int)pages->width - crop.left)
            crop.width = pages->width - crop.left;
        if (crop.height > (int)pages->height - crop.top)
            crop.height = pages->height - crop.top;
        if (crop.width <= 0 || crop.height <= 0)
        {
            fprintf(stderr, "The page is too small\n");
            return 6;
        }

        stp_set_left(v, left > 0 ? left : 0);
        stp_set_top(v, top > 0 ? top : 0);
        width = crop.width / scale;
        height = crop.height / scale;
        /* Half a dot too long would already be refused */
        stp_set_width(v, width < right - (left > 0 ? left : 0) ? width : right - (left > 0 ? left : 0));
        stp_set_height(v, height < bottom - (top > 0 ? top : 0) ? height : bottom - (top > 0 ? top : 0));
        stp_set_printer_defaults_soft(v, printer);
        stp_set_int_parameter(v, "PageNumber", pages->number - 1);

        if (!stp_verify(v))
        {
            fprintf(stderr, "The driver %s doesn't take these settings\n", model);
            return 7;
        }

        if (!started)
        {
            stp_start_job(v, &image);
            started = 1;
        }
        if (!stp_print(v, &image) || crop.failed)
        {
            fprintf(stderr, "Page %u failed\n", pages->number);
            result = 8;
            break;
        }
    }

    if (started)
        stp_end_job(v, &image);
    else
        result = 2;
    return result;
}
