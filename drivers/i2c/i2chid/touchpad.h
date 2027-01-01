/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Turns what a touchpad reports into what a mouse would say
 *
 * No system calls in here, so tests/touchtest.c can run it anywhere.
 */

#pragma once

#define PAD_MAX_CONTACTS    5
#define PAD_MAX_FIELDS      96

typedef struct _PAD_FIELD
{
    UCHAR  Kind;                    /* 'I'nput or 'F'eature */
    UCHAR  Report;
    UCHAR  Bits;
    UCHAR  Finger;                  /* 1 for the first finger of the report, 0 outside fingers */
    USHORT Offset;                  /* in bits, after the report number */
    USHORT Application;             /* page << 8 | usage of the outer collection */
    USHORT Page;
    USHORT Usage;
    LONG   Minimum;
    LONG   Maximum;
    LONG   Length;                  /* of the whole range, in 1/100 mm, 0 if unknown */
} PAD_FIELD, *PPAD_FIELD;

typedef struct _PAD_LAYOUT
{
    ULONG     Count;
    BOOLEAN   ReportNumbers;        /* reports start with their number */
    PAD_FIELD Fields[PAD_MAX_FIELDS];
    USHORT    FeatureBits[256];
    USHORT    InputBits[256];
} PAD_LAYOUT, *PPAD_LAYOUT;

typedef struct _PAD_CONTACT
{
    BOOLEAN Used;
    BOOLEAN Down;
    BOOLEAN Palm;                   /* stays one until it lifts */
    BOOLEAN Seen;
    UCHAR   Id;
    LONG    X, Y;                   /* 1/100 mm */
    LONG    StartX, StartY;
    LONG    DeltaX, DeltaY;         /* since the last frame */
    ULONGLONG SeenAt;               /* ms */
} PAD_CONTACT, *PPAD_CONTACT;

/* What the made-up mouse says, sent as is after report number */
typedef struct _PAD_MOUSE
{
    UCHAR Buttons;
    LONG  X, Y, Wheel;
} PAD_MOUSE, *PPAD_MOUSE;

typedef VOID (*PPAD_SINK)(PVOID Context, const PAD_MOUSE *Mouse);

typedef struct _PAD_STATE
{
    PAD_LAYOUT  Layout;
    BOOLEAN     IsPad;              /* full touchpad reports, not just a mouse */
    LONG        Width, Height;      /* 1/100 mm */
    PPAD_SINK   Sink;
    PVOID       Context;

    PAD_CONTACT Contacts[PAD_MAX_CONTACTS];
    ULONG       Expected, Gathered; /* fingers of a frame split over several reports */
    ULONG       Reports, Broken, Headless, Unfinished;  /* for the log */
    ULONG       GatheredIds;        /* one bit each */
    LONG        ScanTime;           /* the touchpad's own clock, 1/10 ms */
    ULONG       Elapsed;            /* ms between the last two frames */
    ULONGLONG   FrameAt;            /* ms */
    BOOLEAN     Button;

    UCHAR       Buttons;            /* what the sink was last told */
    UCHAR       Pressed;            /* mouse button the real button stands for */
    LONG        RestX, RestY;       /* fractions of a pixel, 1/1000 */
    LONG        Scroll;             /* 1/100 mm not yet turned into wheel steps */
    BOOLEAN     Scrolling;

    ULONG       Fingers;            /* down now */
    ULONG       MostFingers;        /* since the first one came down */
    ULONG       Frames;             /* since then */
    PAD_CONTACT Last;               /* the finger that lifted last */
    BOOLEAN     Leaving;            /* all fingers are gone, but perhaps only a report got lost */
    LONG        TapX, TapY;         /* 1/100 mm */
    BOOLEAN     Moved;              /* too far for a tap */
    ULONGLONG   DownAt;             /* ms */
    ULONGLONG   SettledAt;          /* ms, no pointer movement before */
    ULONGLONG   TapUntil;           /* ms, a tap holds its button down until then, 0 if none */
    UCHAR       TapButton;
    BOOLEAN     Dragging;
} PAD_STATE, *PPAD_STATE;

BOOLEAN PadParse(PPAD_LAYOUT Layout, const UCHAR *Descriptor, ULONG Length);
const PAD_FIELD *PadFind(const PAD_LAYOUT *Layout, UCHAR Kind, USHORT Application, USHORT Page, USHORT Usage);

/* TRUE if the device is something this file can handle */
BOOLEAN PadInitialize(PPAD_STATE Pad, PPAD_SINK Sink, PVOID Context);
VOID PadReport(PPAD_STATE Pad, const UCHAR *Report, ULONG Length, ULONGLONG Now);
VOID PadTick(PPAD_STATE Pad, ULONGLONG Now);
