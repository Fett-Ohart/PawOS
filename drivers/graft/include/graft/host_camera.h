/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     The border for cameras. Same rules as host.h: plain C types, both sides may read it.
 *
 * Linux's driver makes a video device (kernel/families/camera/camera.c), PawOS's camera door hands its
 * pictures to programs (lxuvc/camera_nt.c, with door.c and stream.c of drivers/usb/pawcam).
 */

#pragma once
#include <graft/host.h>

struct host_cam_format
{
    h_u32 fourcc;                   /* as Windows writes it */
    h_u32 bits;                     /* 0: compressed */
    h_u32 width, height, size;
    h_u32 interval_default;         /* all in units of 100 ns */
    h_u32 intervals;                /* 0: from interval[0] to [1] in steps of [2] */
    h_u32 interval[16];
};

struct host_cam_property            /* numbers as in <drivers/pawcam.h> */
{
    h_u32 property;
    int   value, minimum, maximum, step, normal;
    h_u32 flags, can;               /* 1: by itself, 2: by hand */
};

/* ---- NT side ---- */

/* A picture, or a broken one (data NULL). From a thread of Linux's, between kpi_cam_start() and the end of kpi_cam_stop() */
BORDER void  host_cam_picture(void *door, const void *data, h_u32 size);

/* ---- Linux side. All at PASSIVE_LEVEL, 0 or one of Linux's (negative) error numbers ---- */

BORDER void *kpi_cam_find(void *dev, char *name, int length, h_u16 *vendor, h_u16 *product); /* dev: from kpi_usb_probe(). NULL: no camera in there */
BORDER void  kpi_cam_forget(void *cam);
BORDER int   kpi_cam_format(void *cam, int index, struct host_cam_format *f);
BORDER int   kpi_cam_start(void *cam, int format, h_u32 *interval, void *door);
BORDER void  kpi_cam_stop(void *cam);
BORDER int   kpi_cam_get(void *cam, struct host_cam_property *p);
BORDER int   kpi_cam_set(void *cam, const struct host_cam_property *p);
