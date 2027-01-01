/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     How programs read and change a graphics card
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Every card on an open driver has this device today (drivers/graft/door). It
 * says which card it is, IOCTL_PAWDOOR_INFO. It doesn't pass on sensors yet,
 * so READ and WRITE are A PROPOSAL. The graft runs Linux's graphics
 * drivers unchanged, and those already describe themselves in small text files
 * (device attributes and hwmon). So the graft only has to pass these on:
 *
 *   \\.\PawCard0, \\.\PawCard1, ...   one device for each card
 *
 *   IOCTL_PAWCARD_READ    in:  the file's name, ending in 0
 *                         out: what the driver's `show` function gives
 *   IOCTL_PAWCARD_WRITE   in:  the file's name, 0, the text, 0
 *                         calls the driver's `store` function
 *
 * Names are as in FILES (card.h): "gpu_busy_percent", "hwmon/temp2_input".
 * "name" gives the card's name for people. A file the driver doesn't have
 * answers STATUS_OBJECT_NAME_NOT_FOUND.
 *
 * What the driver's side must see to:
 *  - only names on a fixed list can be written: pp_od_clk_voltage,
 *    power_dpm_force_performance_level, hwmon/power1_cap, hwmon/pwm1,
 *    hwmon/pwm1_enable
 *  - writing needs a handle opened for writing, and only SYSTEM gets one
 *  - when the last writing handle closes, the fan goes back to automatic
 */
#pragma once

/* A copy out of drivers/graft/include/graft/pawdoor.h, where the rest of that device is explained. */
#ifndef IOCTL_PAWDOOR_INFO
#define IOCTL_PAWDOOR_INFO CTL_CODE(FILE_DEVICE_VIDEO, 0x913, METHOD_BUFFERED, FILE_ANY_ACCESS)
struct pawdoor_info
{
    unsigned int size, is_pci;
    unsigned int vendor, device, subvendor, subdevice, revision;
    unsigned int domain, bus, slot, function;
    int card_minor, render_minor;
    char driver[32]; /* "nouveau" */
};
#endif

#define PAWCARD_DEVICE L"\\\\.\\PawCard%d"
#define IOCTL_PAWCARD_READ  CTL_CODE(FILE_DEVICE_VIDEO, 0x900, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_PAWCARD_WRITE CTL_CODE(FILE_DEVICE_VIDEO, 0x901, METHOD_BUFFERED, FILE_WRITE_ACCESS)
