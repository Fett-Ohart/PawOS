/*
 * PROJECT:     PawOS Xbox Controller Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What pawpad.sys tells besides the ordinary joystick axes and buttons
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/*
 * An ordinary joystick report has no room for two separate triggers and the
 * middle button, so games see both triggers as one axis (Z). XInput finds the
 * exact values under these usages, in the same report.
 */
#define PAWPAD_USAGE_PAGE           0xFF50

#define PAWPAD_USAGE_GUIDE          0x01    /* button */
#define PAWPAD_USAGE_LEFT_TRIGGER   0x02    /* 0 to 255 */
#define PAWPAD_USAGE_RIGHT_TRIGGER  0x03    /* 0 to 255 */
#define PAWPAD_USAGE_PLAYER         0x04    /* 1 to 4 as lit on the controller, 0 if none */

/* output, 0 to 255 */
#define PAWPAD_USAGE_LEFT_MOTOR     0x10    /* the heavy one */
#define PAWPAD_USAGE_RIGHT_MOTOR    0x11

#define PAWPAD_BUTTON_A         0x0001
#define PAWPAD_BUTTON_B         0x0002
#define PAWPAD_BUTTON_X         0x0004
#define PAWPAD_BUTTON_Y         0x0008
#define PAWPAD_BUTTON_LB        0x0010
#define PAWPAD_BUTTON_RB        0x0020
#define PAWPAD_BUTTON_BACK      0x0040
#define PAWPAD_BUTTON_START     0x0080
#define PAWPAD_BUTTON_L3        0x0100
#define PAWPAD_BUTTON_R3        0x0200
#define PAWPAD_HAT_SHIFT        10      /* 4 bits: 1 is up, on clockwise to 8, 0 is centred */
#define PAWPAD_BUTTON_GUIDE     0x4000

/* The input report. It has no report number, so programs read a 0 in front of it. */
#include <pshpack1.h>
typedef struct _PAWPAD_REPORT
{
    USHORT X, Y, Rx, Ry;    /* 0 to 65535, left and up are 0 */
    USHORT Z;               /* both triggers: left pulls it up, right down */
    USHORT Buttons;
    UCHAR LeftTrigger;
    UCHAR RightTrigger;
    UCHAR Player;
} PAWPAD_REPORT, *PPAWPAD_REPORT;
#include <poppack.h>
