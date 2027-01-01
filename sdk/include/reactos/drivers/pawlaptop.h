/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Screen brightness and the special keys of laptops, between the drivers, win32k and the shell
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * Brightness has two doors. Both speak Windows' own IOCTL_VIDEO_QUERY_SUPPORTED_BRIGHTNESS,
 * IOCTL_VIDEO_QUERY_DISPLAY_BRIGHTNESS and IOCTL_VIDEO_SET_DISPLAY_BRIGHTNESS (ntddvdeo.h), with levels from
 * 0 to 100. Anybody may open them for reading, that is enough. Try the graphics card's first: with a driver for
 * the card running, the firmware's way often does nothing.
 */

#pragma once

/* The graphics card's driver (drivers/graft) */
#define PAW_BACKLIGHT_CARD      L"\\Device\\PawBacklight0"
/* The laptop's firmware (acpi.sys) */
#define PAW_BACKLIGHT_FIRMWARE  L"\\Device\\PawBacklight1"

/* The same for programs, \\.\PawBacklight0 and \\.\PawBacklight1 */
#define PAW_BACKLIGHT_CARD_LINK      L"\\DosDevices\\PawBacklight0"
#define PAW_BACKLIGHT_FIRMWARE_LINK  L"\\DosDevices\\PawBacklight1"

/*
 * A driver tells about a special key with ExNotifyCallback(Callback, (PVOID)PAWKEY_*, NULL), at PASSIVE_LEVEL.
 * win32k listens and does it.
 */
#define PAW_KEY_CALLBACK        L"\\Callback\\PawSpecialKey"

/* These are done by win32k itself, so they also work before anybody has signed in */
#define PAWKEY_BRIGHTER         0x100
#define PAWKEY_DARKER           0x101
#define PAWKEY_SLEEP            0x102
/* Nothing handles these yet, they are only written to the log */
#define PAWKEY_TOUCHPAD         0x103
#define PAWKEY_WIRELESS         0x104
#define PAWKEY_SCREEN_OFF       0x105
#define PAWKEY_KEYS_BRIGHTER    0x106
#define PAWKEY_KEYS_DARKER      0x107
/* Below 0x100: a virtual key (VK_VOLUME_MUTE and so on), pressed and let go */

/* A USB or I2C keyboard's brightness keys (consumer page 0x6F and 0x70) as scan codes of our own, E0 in front */
#define PAWSCAN_BRIGHTER        0xE074
#define PAWSCAN_DARKER          0xE075

/* win32k tells all windows about a new brightness with this registered message. wParam: 0 to 100 */
#define PAW_BRIGHTNESS_MESSAGE  L"PawBrightnessChanged"
/* The same message to Shell_TrayWnd with this wParam: show the sign with the slider */
#define PAW_BRIGHTNESS_ASK      0x1000
