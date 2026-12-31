/*
 * PROJECT:     PawOS
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Turns what a touchpad reports into what a mouse would say
 */

#ifdef PAD_TEST
#include "tests/shim.h"
#else
#include <ntddk.h>
#endif
#include "touchpad.h"

#define BUTTON_LEFT     1
#define BUTTON_RIGHT    2
#define BUTTON_MIDDLE   4

#define APP_MOUSE       0x0102
#define APP_TOUCHPAD    0x0D05

#define TAP_TIME        200         /* ms a finger may stay for a tap */
#define TAP_DISTANCE    150         /* 1/100 mm it may move */
#define TAP_HOLD        170         /* ms in which the next touch turns a tap into a drag */
#define SETTLE_TIME     30          /* ms of quiet after the number of fingers changed */
#define SCROLL_STEP     350         /* 1/100 mm for one step of the wheel */
#define SCROLL_START    80

/* ---- The report descriptor ---- */

typedef struct _PAD_GLOBAL
{
    USHORT Page;
    LONG   Minimum, Maximum, PhysicalMinimum, PhysicalMaximum;
    ULONG  Unit, Size, Count;
    LONG   Exponent;
    UCHAR  Report;
} PAD_GLOBAL;

static LONG PadLength(const PAD_GLOBAL *Global)
{
    LONGLONG Length = (LONGLONG)Global->PhysicalMaximum - Global->PhysicalMinimum;
    LONG Exponent = Global->Exponent;

    if (Length <= 0 || Length > 1000000)
        return 0;

    /* To 1/100 mm: a centimeter is 1000 of them, an inch 2540 */
    if (Global->Unit == 0x11)
        Length *= 1000;
    else if (Global->Unit == 0x13)
        Length *= 2540;
    else
        return 0;

    for (; Exponent < 0; Exponent++)
        Length /= 10;
    for (; Exponent > 0 && Length < 1000000; Exponent--)
        Length *= 10;

    /* Between a centimeter and half a meter, or it's made up */
    return (Length >= 1000 && Length <= 50000) ? (LONG)Length : 0;
}

BOOLEAN PadParse(PPAD_LAYOUT Layout, const UCHAR *Descriptor, ULONG Length)
{
    PAD_GLOBAL Global, Saved[4];
    USHORT Usages[16], UsagePages[16];
    USHORT InputBits[256];
    USHORT Application = 0;
    ULONG UsageCount = 0, SavedCount = 0, Position = 0, Depth = 0, FingerDepth = 0, Fingers = 0;
    ULONG LastFingerReport = 0;

    RtlZeroMemory(Layout, sizeof(*Layout));
    RtlZeroMemory(&Global, sizeof(Global));
    RtlZeroMemory(InputBits, sizeof(InputBits));

    while (Position < Length)
    {
        UCHAR Item = Descriptor[Position++];
        ULONG Size = Item & 3, Value = 0, Index;
        LONG Signed;

        if (Item == 0xFE)
        {
            if (Position >= Length)
                return FALSE;
            Position += 2 + Descriptor[Position];
            continue;
        }

        if (Size == 3)
            Size = 4;
        if (Position + Size > Length)
            return FALSE;
        for (Index = 0; Index < Size; Index++)
            Value |= (ULONG)Descriptor[Position + Index] << (8 * Index);
        Position += Size;
        Signed = Size == 1 ? (LONG)(signed char)Value : Size == 2 ? (LONG)(SHORT)Value : (LONG)Value;

        switch (Item & 0xFC)
        {
            /* Global items */
            case 0x04: Global.Page = (USHORT)Value; break;
            case 0x14: Global.Minimum = Signed; break;
            case 0x24: Global.Maximum = Global.Minimum >= 0 ? (LONG)Value : Signed; break;
            case 0x34: Global.PhysicalMinimum = Signed; break;
            case 0x44: Global.PhysicalMaximum = Global.PhysicalMinimum >= 0 ? (LONG)Value : Signed; break;
            case 0x54: Global.Exponent = (Value & 0x8) ? (LONG)(Value & 0xF) - 16 : (LONG)(Value & 0xF); break;
            case 0x64: Global.Unit = Value; break;
            case 0x74: Global.Size = Value; break;
            case 0x94: Global.Count = Value; break;

            case 0x84:
                Global.Report = (UCHAR)Value;
                Layout->ReportNumbers = TRUE;
                break;

            case 0xA4:
                if (SavedCount < RTL_NUMBER_OF(Saved))
                    Saved[SavedCount++] = Global;
                break;

            case 0xB4:
                if (SavedCount)
                    Global = Saved[--SavedCount];
                break;

            /* Local items */
            case 0x08:
                if (UsageCount < RTL_NUMBER_OF(Usages))
                {
                    UsagePages[UsageCount] = Size == 4 ? (USHORT)(Value >> 16) : Global.Page;
                    Usages[UsageCount++] = (USHORT)Value;
                }
                break;

            case 0x18:
                /* A range: remember its start, the loop below counts up from the last usage */
                UsageCount = 1;
                UsagePages[0] = Global.Page;
                Usages[0] = (USHORT)Value;
                break;

            /* Main items */
            case 0xA0:
                if (Depth == 0)
                    Application = UsageCount ? (USHORT)(UsagePages[0] << 8 | (Usages[0] & 0xFF)) : 0;
                Depth++;
                if (UsageCount && UsagePages[0] == 0x0D && Usages[0] == 0x22 && Application == APP_TOUCHPAD && !FingerDepth)
                {
                    if (Global.Report != LastFingerReport)
                        Fingers = 0;
                    LastFingerReport = Global.Report;
                    Fingers++;
                    FingerDepth = Depth;
                }
                UsageCount = 0;
                break;

            case 0xC0:
                if (Depth == FingerDepth)
                    FingerDepth = 0;
                if (Depth)
                    Depth--;
                UsageCount = 0;
                break;

            case 0x80:
            case 0xB0:
            {
                BOOLEAN Feature = (Item & 0xFC) == 0xB0;
                PUSHORT Bits = Feature ? &Layout->FeatureBits[Global.Report] : &InputBits[Global.Report];

                if (Global.Count > 4096 || Global.Size > 4096 ||
                    *Bits + (ULONGLONG)Global.Count * Global.Size > 0x7FFF)
                {
                    return FALSE;
                }

                /* Bit 0: constant, just padding */
                for (Index = 0; !(Value & 1) && UsageCount && Global.Size && Index < Global.Count; Index++)
                {
                    PPAD_FIELD Field = &Layout->Fields[Layout->Count];
                    ULONG Which = min(Index, UsageCount - 1);

                    if (Layout->Count == PAD_MAX_FIELDS || Index >= 16)
                        break;

                    Field->Kind = Feature ? 'F' : 'I';
                    Field->Report = Global.Report;
                    Field->Bits = (UCHAR)min(Global.Size, 32);
                    Field->Finger = FingerDepth ? (UCHAR)min(Fingers, 255) : 0;
                    Field->Offset = (USHORT)(*Bits + Index * Global.Size);
                    Field->Application = Application;
                    Field->Page = UsagePages[Which];
                    Field->Usage = (USHORT)(Usages[Which] + (Index - Which));
                    Field->Minimum = Global.Minimum;
                    Field->Maximum = Global.Maximum;
                    Field->Length = PadLength(&Global);
                    Layout->Count++;
                }

                *Bits = (USHORT)(*Bits + Global.Count * Global.Size);
                UsageCount = 0;
                break;
            }

            case 0x90:
                UsageCount = 0;
                break;
        }
    }

    return Layout->Count != 0;
}

const PAD_FIELD *PadFind(const PAD_LAYOUT *Layout, UCHAR Kind, USHORT Application, USHORT Page, USHORT Usage)
{
    ULONG Index;

    for (Index = 0; Index < Layout->Count; Index++)
    {
        const PAD_FIELD *Field = &Layout->Fields[Index];

        if (Field->Kind == Kind && Field->Page == Page && Field->Usage == Usage &&
            (!Application || Field->Application == Application))
        {
            return Field;
        }
    }

    return NULL;
}

/* ---- Reports ---- */

static LONG PadValue(const PAD_FIELD *Field, const UCHAR *Data, ULONG Length)
{
    ULONG Value = 0, Bit;

    if (((ULONG)Field->Offset + Field->Bits + 7) / 8 > Length)
        return 0;

    for (Bit = 0; Bit < Field->Bits; Bit++)
    {
        ULONG At = Field->Offset + Bit;

        if (Data[At / 8] & (1 << (At % 8)))
            Value |= 1u << Bit;
    }

    if (Field->Minimum < 0 && Field->Bits < 32 && (Value & (1u << (Field->Bits - 1))))
        Value |= ~0u << Field->Bits;
    return (LONG)Value;
}

BOOLEAN PadInitialize(PPAD_STATE Pad, PPAD_SINK Sink, PVOID Context)
{
    const PAD_FIELD *X, *Y;

    Pad->Sink = Sink;
    Pad->Context = Context;

    X = PadFind(&Pad->Layout, 'I', APP_TOUCHPAD, 0x01, 0x30);
    Y = PadFind(&Pad->Layout, 'I', APP_TOUCHPAD, 0x01, 0x31);
    if (X && Y && X->Finger && X->Maximum > X->Minimum && Y->Maximum > Y->Minimum &&
        PadFind(&Pad->Layout, 'I', APP_TOUCHPAD, 0x0D, 0x42) &&
        PadFind(&Pad->Layout, 'I', APP_TOUCHPAD, 0x0D, 0x51) &&
        PadFind(&Pad->Layout, 'I', APP_TOUCHPAD, 0x0D, 0x54))
    {
        Pad->IsPad = TRUE;
        Pad->Width = X->Length;
        Pad->Height = Y->Length;

        /* Without a size, take that of an ordinary laptop */
        if (!Pad->Width || !Pad->Height)
        {
            Pad->Width = 10500;
            Pad->Height = 7000;
        }
        return TRUE;
    }

    return PadFind(&Pad->Layout, 'I', APP_MOUSE, 0x01, 0x30) != NULL &&
           PadFind(&Pad->Layout, 'I', APP_MOUSE, 0x01, 0x31) != NULL;
}

static VOID PadSay(PPAD_STATE Pad, UCHAR Buttons, LONG X, LONG Y, LONG Wheel)
{
    PAD_MOUSE Mouse;

    if (Buttons == Pad->Buttons && !X && !Y && !Wheel)
        return;

    Pad->Buttons = Buttons;
    Mouse.Buttons = Buttons;
    Mouse.X = X;
    Mouse.Y = Y;
    Mouse.Wheel = Wheel;
    Pad->Sink(Pad->Context, &Mouse);
}

static UCHAR PadHeld(PPAD_STATE Pad)
{
    return (UCHAR)(Pad->Pressed | ((Pad->TapUntil || Pad->Dragging) ? Pad->TapButton : 0));
}

static LONG PadScale(LONG Value, const PAD_FIELD *Field, LONG Length)
{
    LONGLONG Range = (LONGLONG)Field->Maximum - Field->Minimum;

    if (Range <= 0)
        return 0;
    Value = max(min(Value, Field->Maximum), Field->Minimum);
    return (LONG)(((LONGLONG)Value - Field->Minimum) * Length / Range);
}

static VOID PadFinger(PPAD_STATE Pad, UCHAR Id, BOOLEAN Down, BOOLEAN Palm, LONG X, LONG Y)
{
    PPAD_CONTACT Contact = NULL;
    ULONG Index;

    for (Index = 0; Index < PAD_MAX_CONTACTS; Index++)
    {
        if (Pad->Contacts[Index].Used && Pad->Contacts[Index].Id == Id)
        {
            Contact = &Pad->Contacts[Index];
            break;
        }
    }

    if (!Down)
    {
        if (Contact)
            Contact->Used = FALSE;
        return;
    }

    if (!Contact)
    {
        for (Index = 0; Index < PAD_MAX_CONTACTS && Pad->Contacts[Index].Used; Index++);
        if (Index == PAD_MAX_CONTACTS)
            return;
        Contact = &Pad->Contacts[Index];
        RtlZeroMemory(Contact, sizeof(*Contact));
        Contact->Used = TRUE;
        Contact->Id = Id;
        Contact->X = Contact->StartX = X;
        Contact->Y = Contact->StartY = Y;
    }

    Contact->Seen = TRUE;
    Contact->Palm |= Palm;
    Contact->DeltaX = X - Contact->X;
    Contact->DeltaY = Y - Contact->Y;
    Contact->X = X;
    Contact->Y = Y;
}

static LONG PadAbs(LONG Value)
{
    return Value < 0 ? -Value : Value;
}

/* Pixels for a movement: slow fingers get precision, fast ones get across the screen */
static VOID PadMove(PPAD_STATE Pad, LONG DeltaX, LONG DeltaY, LONG *X, LONG *Y)
{
    LONG Speed = max(PadAbs(DeltaX), PadAbs(DeltaY)) + min(PadAbs(DeltaX), PadAbs(DeltaY)) / 2;
    LONG Gain = 90 + min(Speed, 200) * 110 / 100;  /* 1/1000 pixel for 1/100 mm: 9 to 31 pixels a mm */

    Pad->RestX += DeltaX * Gain;
    Pad->RestY += DeltaY * Gain;
    *X = Pad->RestX / 1000;
    *Y = Pad->RestY / 1000;
    Pad->RestX -= *X * 1000;
    Pad->RestY -= *Y * 1000;
}

/* All fingers of one moment are known */
static VOID PadFrame(PPAD_STATE Pad, ULONGLONG Now)
{
    PPAD_CONTACT Fingers[PAD_MAX_CONTACTS], Fastest = NULL;
    ULONG Count = 0, Index;
    LONG X = 0, Y = 0, Wheel = 0, SumY = 0;
    UCHAR Extra;

    for (Index = 0; Index < PAD_MAX_CONTACTS; Index++)
    {
        PPAD_CONTACT Contact = &Pad->Contacts[Index];

        /* Lifted without a word */
        if (Contact->Used && !Contact->Seen)
            Contact->Used = FALSE;
        Contact->Seen = FALSE;

        if (Contact->Used && !Contact->Palm)
        {
            Fingers[Count++] = Contact;
            if (!Fastest || PadAbs(Contact->DeltaX) + PadAbs(Contact->DeltaY) >
                            PadAbs(Fastest->DeltaX) + PadAbs(Fastest->DeltaY))
            {
                Fastest = Contact;
            }
            if (PadAbs(Contact->X - Contact->StartX) > TAP_DISTANCE ||
                PadAbs(Contact->Y - Contact->StartY) > TAP_DISTANCE)
            {
                Pad->Moved = TRUE;
            }
        }
    }

    if (Count != Pad->Fingers)
    {
        if (!Pad->Fingers)
        {
            /* The first finger of a new touch */
            Pad->DownAt = Now;
            Pad->MostFingers = 0;
            Pad->Moved = FALSE;
            if (Pad->TapUntil)
            {
                Pad->TapUntil = 0;
                Pad->Dragging = TRUE;
            }
        }

        Pad->MostFingers = max(Pad->MostFingers, Count);
        Pad->SettledAt = Now + SETTLE_TIME;
        Pad->Scroll = 0;
        Pad->Scrolling = FALSE;
        Pad->RestX = Pad->RestY = 0;

        if (!Count)
        {
            BOOLEAN Tap = !Pad->Moved && !Pad->Pressed && Now - Pad->DownAt <= TAP_TIME;
            BOOLEAN Again = Pad->Dragging;

            if (Again)
            {
                /* The end of a drag, or the second tap of a double click */
                Pad->Dragging = FALSE;
                PadSay(Pad, PadHeld(Pad), 0, 0, 0);
            }

            if (Tap)
            {
                Pad->TapButton = Pad->MostFingers == 1 ? BUTTON_LEFT :
                                 Pad->MostFingers == 2 ? BUTTON_RIGHT : BUTTON_MIDDLE;
                /* Only a plain tap can start a drag, the others let go at once */
                Pad->TapUntil = Now + (Pad->TapButton == BUTTON_LEFT ? TAP_HOLD : 1);
            }
        }
        Pad->Fingers = Count;
    }

    /* The real button under the pad */
    if (Pad->Button && !Pad->Pressed)
    {
        Pad->Pressed = BUTTON_LEFT;
        if (Count == 2)
            Pad->Pressed = BUTTON_RIGHT;
        else if (Count == 1 && Fingers[0]->Y > Pad->Height * 4 / 5 && Fingers[0]->X > Pad->Width * 11 / 20)
            Pad->Pressed = BUTTON_RIGHT;
        /* A press is no tap, and it shakes the finger */
        Pad->Moved = TRUE;
        Pad->SettledAt = Now + SETTLE_TIME * 2;
    }
    else if (!Pad->Button)
    {
        Pad->Pressed = 0;
    }

    if (Count && Now >= Pad->SettledAt)
    {
        if (Count == 1 || Pad->Pressed || Pad->Dragging)
        {
            /* While holding the button one finger presses and another one moves */
            PadMove(Pad, Fastest->DeltaX, Fastest->DeltaY, &X, &Y);
        }
        else if (Count == 2)
        {
            for (Index = 0; Index < Count; Index++)
                SumY += Fingers[Index]->DeltaY;
            Pad->Scroll += SumY / 2;

            if (!Pad->Scrolling && PadAbs(Pad->Scroll) >= SCROLL_START)
                Pad->Scrolling = TRUE;
            if (Pad->Scrolling)
            {
                /* The page follows the fingers, as on a phone */
                Wheel = Pad->Scroll / SCROLL_STEP;
                Pad->Scroll -= Wheel * SCROLL_STEP;
            }
        }
    }

    Extra = PadHeld(Pad);
    PadSay(Pad, Extra, X, Y, Wheel);

    for (Index = 0; Index < PAD_MAX_CONTACTS; Index++)
        Pad->Contacts[Index].DeltaX = Pad->Contacts[Index].DeltaY = 0;
}

static VOID PadPlainMouse(PPAD_STATE Pad, UCHAR Number, const UCHAR *Data, ULONG Length)
{
    LONG X = 0, Y = 0, Wheel = 0;
    UCHAR Buttons = 0;
    BOOLEAN Mine = FALSE;
    ULONG Index;

    for (Index = 0; Index < Pad->Layout.Count; Index++)
    {
        const PAD_FIELD *Field = &Pad->Layout.Fields[Index];
        LONG Value;

        if (Field->Kind != 'I' || Field->Report != Number || Field->Application != APP_MOUSE)
            continue;

        Mine = TRUE;
        Value = PadValue(Field, Data, Length);
        if (Field->Page == 0x09 && Field->Usage >= 1 && Field->Usage <= 3 && Value)
            Buttons |= 1 << (Field->Usage - 1);
        else if (Field->Page == 0x01 && Field->Usage == 0x30)
            X = max(min(Value, 32767), -32767);
        else if (Field->Page == 0x01 && Field->Usage == 0x31)
            Y = max(min(Value, 32767), -32767);
        else if (Field->Page == 0x01 && Field->Usage == 0x38)
            Wheel = max(min(Value, 127), -127);
    }

    if (Mine)
        PadSay(Pad, Buttons, X, Y, Wheel);
}

VOID PadReport(PPAD_STATE Pad, const UCHAR *Report, ULONG Length, ULONGLONG Now)
{
    const PAD_FIELD *Field, *XField = NULL, *YField = NULL;
    UCHAR Number = 0, Finger = 0;
    BOOLEAN Tip = FALSE, Confident = TRUE, IsPad = FALSE;
    LONG Id = 0, X = 0, Y = 0, Value;
    ULONG Total = 0, Index;

    if (!Length)
        return;

    if (Pad->Layout.ReportNumbers)
    {
        Number = *Report++;
        Length--;
    }

    /* How many fingers, and the button, stand behind the fingers in the report */
    for (Index = 0; Index < Pad->Layout.Count; Index++)
    {
        Field = &Pad->Layout.Fields[Index];
        if (Field->Kind != 'I' || Field->Report != Number || Field->Application != APP_TOUCHPAD || !Pad->IsPad)
            continue;

        IsPad = TRUE;
        if (Field->Finger)
            continue;
        if (Field->Page == 0x0D && Field->Usage == 0x54)
            Total = PadValue(Field, Report, Length);
        else if (Field->Page == 0x09 && Field->Usage == 1)
            Pad->Button = PadValue(Field, Report, Length) != 0;
    }

    if (!IsPad)
    {
        PadPlainMouse(Pad, Number, Report, Length);
        return;
    }

    /* Only the first report of a frame says how many fingers it has */
    if (Total)
    {
        Pad->Expected = Total;
        Pad->Gathered = 0;
    }
    else if (Pad->Gathered >= Pad->Expected)
    {
        Pad->Expected = Pad->Gathered = 0;
    }

    for (Index = 0; Index <= Pad->Layout.Count; Index++)
    {
        Field = Index < Pad->Layout.Count ? &Pad->Layout.Fields[Index] : NULL;
        if (Field && (Field->Kind != 'I' || Field->Report != Number ||
                      Field->Application != APP_TOUCHPAD || !Field->Finger))
        {
            continue;
        }

        if (Finger && (!Field || Field->Finger != Finger))
        {
            if (Pad->Gathered < Pad->Expected && XField && YField)
            {
                PadFinger(Pad, (UCHAR)Id, Tip, !Confident,
                          PadScale(X, XField, Pad->Width), PadScale(Y, YField, Pad->Height));
                Pad->Gathered++;
            }
            Tip = FALSE;
            Confident = TRUE;
            Id = X = Y = 0;
            XField = YField = NULL;
        }

        if (!Field)
            break;

        Finger = Field->Finger;
        Value = PadValue(Field, Report, Length);
        if (Field->Page == 0x0D && Field->Usage == 0x42)
            Tip = Value != 0;
        else if (Field->Page == 0x0D && Field->Usage == 0x47)
            Confident = Value != 0;
        else if (Field->Page == 0x0D && Field->Usage == 0x51)
            Id = Value;
        else if (Field->Page == 0x01 && Field->Usage == 0x30)
        {
            X = Value;
            XField = Field;
        }
        else if (Field->Page == 0x01 && Field->Usage == 0x31)
        {
            Y = Value;
            YField = Field;
        }
    }

    if (Pad->Gathered >= Pad->Expected)
        PadFrame(Pad, Now);
}

VOID PadTick(PPAD_STATE Pad, ULONGLONG Now)
{
    if (Pad->TapUntil && Now >= Pad->TapUntil)
    {
        Pad->TapUntil = 0;
        PadSay(Pad, PadHeld(Pad), 0, 0, 0);
    }
}
