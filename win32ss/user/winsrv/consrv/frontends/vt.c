/*
 * PROJECT:     PawOS Console Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Escape sequences: colors, cursor moves and questions that programs send as text
 *              (ENABLE_VIRTUAL_TERMINAL_PROCESSING), and keys as text (ENABLE_VIRTUAL_TERMINAL_INPUT)
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Written after the public descriptions: ECMA-48, the VT100/VT220 manuals, xterm's "Control Sequences"
 * and Microsoft's "Console Virtual Terminal Sequences". Sequences we don't know are swallowed, never shown.
 *
 * Rows count from the top of the visible part of the buffer, as on Windows. The console has 16 colors,
 * so everything finer becomes the nearest one of them.
 */

/* INCLUDES *******************************************************************/

#include <consrv.h>
#include "vt.h"
#include "../coninput.h"
#include "../console.h"

#define NDEBUG
#include <debug.h>

#define ATTRIBUTE_COLORS 0x00FF

enum { VtText, VtEscape, VtCharset, VtCsi, VtString, VtStringEscape };

typedef struct _VT_WRITE
{
    PFRONTEND FrontEnd;
    PCONSRV_CONSOLE Console;
    PTEXTMODE_SCREEN_BUFFER Buff;
    PVT_STATE Vt;
    SHORT Width, Height;    /* of the visible part; as wide as the buffer */
    SHORT Top;              /* the buffer's row that is the first visible one */
    SMALL_RECT Dirty;
} VT_WRITE, *PVT_WRITE;

/* CELLS **********************************************************************/

static VOID
VtTouch(PVT_WRITE This, SHORT Left, SHORT Top, SHORT Right, SHORT Bottom)
{
    This->Dirty.Left   = min(This->Dirty.Left  , Left);
    This->Dirty.Top    = min(This->Dirty.Top   , Top);
    This->Dirty.Right  = max(This->Dirty.Right , Right);
    This->Dirty.Bottom = max(This->Dirty.Bottom, Bottom);
}

/* Row: of the buffer, From to To (included) */
static VOID
VtErase(PVT_WRITE This, SHORT Row, SHORT From, SHORT To)
{
    PCHAR_INFO Cell;
    SHORT X;

    From = max(From, 0);
    To = min(To, This->Width - 1);
    if (From > To || Row < 0 || Row >= This->Buff->ScreenBufferSize.Y)
        return;

    Cell = ConioCoordToPointer(This->Buff, From, Row);
    for (X = From; X <= To; ++X, ++Cell)
    {
        Cell->Char.UnicodeChar = L' ';
        Cell->Attributes = This->Buff->ScreenDefaultAttrib & ATTRIBUTE_COLORS;
    }
    VtTouch(This, From, Row, To, Row);
}

/* Rows of the buffer from First to Last (included) move up by Count, or down if it's negative */
static VOID
VtScroll(PVT_WRITE This, SHORT First, SHORT Last, SHORT Count)
{
    SHORT Rows = Last - First + 1, Row;

    if (Rows <= 0 || !Count)
        return;
    if (Count >= Rows || Count <= -Rows)
    {
        for (Row = First; Row <= Last; ++Row)
            VtErase(This, Row, 0, This->Width - 1);
        return;
    }
    if (Count > 0)
    {
        for (Row = First; Row <= Last - Count; ++Row)
        {
            RtlCopyMemory(ConioCoordToPointer(This->Buff, 0, Row), ConioCoordToPointer(This->Buff, 0, Row + Count),
                          This->Width * sizeof(CHAR_INFO));
        }
        for (; Row <= Last; ++Row)
            VtErase(This, Row, 0, This->Width - 1);
    }
    else
    {
        for (Row = Last; Row >= First - Count; --Row)
        {
            RtlCopyMemory(ConioCoordToPointer(This->Buff, 0, Row), ConioCoordToPointer(This->Buff, 0, Row + Count),
                          This->Width * sizeof(CHAR_INFO));
        }
        for (; Row >= First; --Row)
            VtErase(This, Row, 0, This->Width - 1);
    }
    VtTouch(This, 0, First, This->Width - 1, Last);
}

/* Cells of the cursor's row, from the cursor on, move right by Count, or left if it's negative */
static VOID
VtShift(PVT_WRITE This, SHORT Count)
{
    SHORT X = This->Buff->CursorPosition.X, Y = This->Buff->CursorPosition.Y;
    SHORT Rest = This->Width - X, Kept;
    PCHAR_INFO Cell = ConioCoordToPointer(This->Buff, X, Y);

    if (Count > 0)
    {
        Count = min(Count, Rest);
        Kept = Rest - Count;
        RtlMoveMemory(Cell + Count, Cell, Kept * sizeof(CHAR_INFO));
        VtErase(This, Y, X, X + Count - 1);
    }
    else
    {
        Count = min(-Count, Rest);
        Kept = Rest - Count;
        RtlMoveMemory(Cell, Cell + Count, Kept * sizeof(CHAR_INFO));
        VtErase(This, Y, X + Kept, This->Width - 1);
    }
    VtTouch(This, X, Y, This->Width - 1, Y);
}

/* CURSOR *********************************************************************/

static VOID
VtMargins(PVT_WRITE This, PSHORT First, PSHORT Last)
{
    /* Margins from before the window got another size don't count any more */
    if (This->Vt->MarginBottom > This->Vt->MarginTop && This->Vt->MarginBottom < This->Height)
    {
        *First = This->Vt->MarginTop;
        *Last = This->Vt->MarginBottom;
    }
    else
    {
        *First = 0;
        *Last = This->Height - 1;
    }
}

/* X, Y: from the top left of the visible part */
static VOID
VtMoveTo(PVT_WRITE This, INT X, INT Y)
{
    This->Buff->CursorPosition.X = (SHORT)max(0, min(X, This->Width - 1));
    This->Buff->CursorPosition.Y = This->Top + (SHORT)max(0, min(Y, This->Height - 1));
    This->Vt->WrapNext = FALSE;
}

static VOID
VtLineFeed(PVT_WRITE This)
{
    PTEXTMODE_SCREEN_BUFFER Buff = This->Buff;
    SHORT Row = Buff->CursorPosition.Y - This->Top, First, Last;

    VtMargins(This, &First, &Last);
    if (Row != Last)
    {
        if (Row < This->Height - 1)
            Buff->CursorPosition.Y++;
        return;
    }
    if (First != 0 || Last != This->Height - 1 || This->Vt->SavedCells)
    {
        VtScroll(This, This->Top + First, This->Top + Last, 1);
        return;
    }

    /* The whole window: what goes out at the top stays in the buffer above */
    if (Buff->CursorPosition.Y < Buff->ScreenBufferSize.Y - 1)
    {
        Buff->CursorPosition.Y++;
        This->Top++;
    }
    else
    {
        if (++Buff->VirtualY == Buff->ScreenBufferSize.Y)
            Buff->VirtualY = 0;
        if (This->Vt->SavedRow > 0)
            This->Vt->SavedRow--;
    }
    VtErase(This, Buff->CursorPosition.Y, 0, This->Width - 1);
    VtTouch(This, 0, This->Top, This->Width - 1, This->Top + This->Height - 1);
}

static VOID
VtReverseLineFeed(PVT_WRITE This)
{
    SHORT Row = This->Buff->CursorPosition.Y - This->Top, First, Last;

    VtMargins(This, &First, &Last);
    if (Row == First)
        VtScroll(This, This->Top + First, This->Top + Last, -1);
    else if (Row > 0)
        This->Buff->CursorPosition.Y--;
}

static VOID
VtSaveCursor(PVT_WRITE This)
{
    This->Vt->SavedColumn = This->Buff->CursorPosition.X;
    This->Vt->SavedRow = This->Buff->CursorPosition.Y - This->Top;
    This->Vt->SavedLook = This->Vt->Look;
}

/* COLORS *********************************************************************/

/* The console's colors have red and blue the other way round */
static const UCHAR VtOrder[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

static UCHAR
VtNearest(PVT_WRITE This, INT Red, INT Green, INT Blue)
{
    INT i, r, g, b, Distance, Least = MAXLONG;
    UCHAR Best = 7;

    for (i = 0; i < 16; ++i)
    {
        COLORREF Color = This->Console->Colors[i];
        r = GetRValue(Color) - Red;
        g = GetGValue(Color) - Green;
        b = GetBValue(Color) - Blue;
        /* Eyes see green best and blue worst */
        Distance = 3 * r * r + 4 * g * g + 2 * b * b;
        if (Distance < Least)
        {
            Least = Distance;
            Best = (UCHAR)i;
        }
    }
    return Best;
}

static UCHAR
VtColor256(PVT_WRITE This, INT Number)
{
    if (Number < 16)
        return VtOrder[Number & 7] | (Number & 8);
    if (Number >= 232)
    {
        Number = 8 + 10 * (min(Number, 255) - 232);
        return VtNearest(This, Number, Number, Number);
    }
    Number -= 16;
#define LEVEL(n) ((n) ? 55 + 40 * (n) : 0)
    return VtNearest(This, LEVEL(Number / 36), LEVEL(Number / 6 % 6), LEVEL(Number % 6));
#undef LEVEL
}

/* From the wishes to the console's attributes */
static VOID
VtApplyLook(PVT_WRITE This)
{
    PVT_LOOK Look = &This->Vt->Look;
    USHORT Fore = (Look->Fore == VT_DEFAULT) ? (This->Vt->Default & 15) : Look->Fore;
    USHORT Back = (Look->Back == VT_DEFAULT) ? ((This->Vt->Default >> 4) & 15) : Look->Back;

    if (Look->Bold && Fore < 8)
        Fore |= 8;
    if (Look->Dim)
        Fore = (Fore == 7 || Fore == 15) ? 8 : (Fore > 8 ? Fore & 7 : Fore);
    if (Look->Reverse)
    {
        USHORT Swap = Fore;
        Fore = Back;
        Back = Swap;
    }
    /* Two fine shades that became the same color: keep the text readable */
    if (Fore == Back && !Look->Hidden)
        Fore ^= 8;
    if (Look->Hidden)
        Fore = Back;
    This->Buff->ScreenDefaultAttrib = Fore | (Back << 4) | (Look->Underline ? COMMON_LVB_UNDERSCORE : 0);
}

static VOID
VtResetLook(PVT_LOOK Look)
{
    RtlZeroMemory(Look, sizeof(*Look));
    Look->Fore = Look->Back = VT_DEFAULT;
}

static VOID
VtSetLook(PVT_WRITE This)
{
    PVT_STATE Vt = This->Vt;
    PVT_LOOK Look = &Vt->Look;
    ULONG i;

    for (i = 0; i < Vt->Count; ++i)
    {
        INT n = Vt->Numbers[i];

        if (n == 0) VtResetLook(Look);
        else if (n == 1) Look->Bold = TRUE;
        else if (n == 2) Look->Dim = TRUE;
        else if (n == 4)
        {
            /* 4:0 is "no line", 4:3 a wavy one */
            Look->Underline = TRUE;
            if (i + 1 < Vt->Count && (Vt->Joined & (1 << (i + 1))))
                Look->Underline = (Vt->Numbers[++i] != 0);
        }
        else if (n == 7) Look->Reverse = TRUE;
        else if (n == 8) Look->Hidden = TRUE;
        else if (n == 21) Look->Underline = TRUE;
        else if (n == 22) Look->Bold = Look->Dim = FALSE;
        else if (n == 24) Look->Underline = FALSE;
        else if (n == 27) Look->Reverse = FALSE;
        else if (n == 28) Look->Hidden = FALSE;
        else if (n >= 30 && n <= 37) Look->Fore = VtOrder[n - 30];
        else if (n >= 40 && n <= 47) Look->Back = VtOrder[n - 40];
        else if (n >= 90 && n <= 97) Look->Fore = VtOrder[n - 90] | 8;
        else if (n >= 100 && n <= 107) Look->Back = VtOrder[n - 100] | 8;
        else if (n == 39) Look->Fore = VT_DEFAULT;
        else if (n == 49) Look->Back = VT_DEFAULT;
        else if (n == 38 || n == 48 || n == 58)
        {
            UCHAR Color;

            if (i + 2 < Vt->Count && Vt->Numbers[i + 1] == 5)
            {
                Color = VtColor256(This, Vt->Numbers[i + 2]);
                i += 2;
            }
            else if (i + 4 < Vt->Count && Vt->Numbers[i + 1] == 2)
            {
                /* 38:2::r:g:b has an empty place for a color space */
                if (i + 5 < Vt->Count && (Vt->Joined & (1 << (i + 5))))
                    i++;
                Color = VtNearest(This, Vt->Numbers[i + 2], Vt->Numbers[i + 3], Vt->Numbers[i + 4]);
                i += 4;
            }
            else
            {
                break;
            }
            if (n == 38) Look->Fore = Color;
            if (n == 48) Look->Back = Color;
        }
    }
    VtApplyLook(This);
}

/* ANSWERS AND SWITCHES *******************************************************/

static VOID
VtAnswer(PVT_WRITE This, PCWSTR Format, ...)
{
    WCHAR Text[64];
    va_list Args;
    INT Length;

    va_start(Args, Format);
    Length = _vsnwprintf(Text, ARRAYSIZE(Text), Format, Args);
    va_end(Args);
    if (Length > 0 && Length < (INT)ARRAYSIZE(Text))
        ConioAddInputText(This->Console, Text, Length);
}

/* The other screen: full-screen programs draw there and leave the old one as it was */
static VOID
VtOtherScreen(PVT_WRITE This, BOOLEAN On)
{
    PVT_STATE Vt = This->Vt;
    SHORT Row;

    if (On == (Vt->SavedCells != NULL))
        return;
    if (On)
    {
        Vt->SavedCells = ConsoleAllocHeap(0, This->Width * This->Height * sizeof(CHAR_INFO));
        if (!Vt->SavedCells)
            return;
        Vt->SavedSize.X = This->Width;
        Vt->SavedSize.Y = This->Height;
        for (Row = 0; Row < This->Height; ++Row)
        {
            RtlCopyMemory(Vt->SavedCells + Row * This->Width, ConioCoordToPointer(This->Buff, 0, This->Top + Row),
                          This->Width * sizeof(CHAR_INFO));
        }
    }
    for (Row = 0; Row < This->Height; ++Row)
        VtErase(This, This->Top + Row, 0, This->Width - 1);
    if (!On)
    {
        for (Row = 0; Row < min(This->Height, Vt->SavedSize.Y); ++Row)
        {
            RtlCopyMemory(ConioCoordToPointer(This->Buff, 0, This->Top + Row), Vt->SavedCells + Row * Vt->SavedSize.X,
                          min(This->Width, Vt->SavedSize.X) * sizeof(CHAR_INFO));
        }
        ConsoleFreeHeap(Vt->SavedCells);
        Vt->SavedCells = NULL;
    }
}

static VOID
VtSwitch(PVT_WRITE This, BOOLEAN On)
{
    PVT_STATE Vt = This->Vt;
    ULONG i;

    if (Vt->Prefix != L'?')
        return;
    for (i = 0; i < Vt->Count; ++i)
    {
        switch (Vt->Numbers[i])
        {
            case 1:
                Vt->ApplicationKeys = On;
                break;
            case 7:
                Vt->NoWrap = !On;
                break;
            case 25:
                This->Buff->CursorInfo.bVisible = On;
                break;
            case 47:
            case 1047:
                VtOtherScreen(This, On);
                break;
            case 1048:
            case 1049:
                if (On)
                    VtSaveCursor(This);
                if (Vt->Numbers[i] == 1049)
                    VtOtherScreen(This, On);
                if (!On)
                {
                    VtMoveTo(This, Vt->SavedColumn, Vt->SavedRow);
                    Vt->Look = Vt->SavedLook;
                    VtApplyLook(This);
                }
                break;
        }
    }
}

/* CSI, i.e. ESC [ numbers letter */
static VOID
VtControl(PVT_WRITE This, WCHAR Letter)
{
    PVT_STATE Vt = This->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = This->Buff;
    SHORT X = Buff->CursorPosition.X, Y = Buff->CursorPosition.Y - This->Top, First, Last, Row;
    /* Most of them count "nothing" and 0 as 1 */
    INT n = max(Vt->Numbers[0], 1), Kind = Vt->Numbers[0];

    n = min(n, MAXSHORT);
    VtMargins(This, &First, &Last);

    if (Vt->Between)
    {
        if (Vt->Between == L'$' && Letter == L'p' && Vt->Prefix == L'?')
            VtAnswer(This, L"\x1B[?%d;0$y", Kind);      /* do you know this switch? No */
        else if (Vt->Between == L'!' && Letter == L'p')
        {
            Vt->ApplicationKeys = Vt->NoWrap = FALSE;
            Vt->MarginTop = Vt->MarginBottom = 0;
            Buff->CursorInfo.bVisible = TRUE;
            VtResetLook(&Vt->Look);
            VtApplyLook(This);
        }
        return;
    }
    if (Vt->Prefix && Letter != L'h' && Letter != L'l' && Letter != L'J' && Letter != L'K')
        return;

    switch (Letter)
    {
        case L'A':
            VtMoveTo(This, X, max(Y - n, Y >= First ? First : 0));
            break;
        case L'B':
        case L'e':
            VtMoveTo(This, X, min(Y + n, Y <= Last ? Last : This->Height - 1));
            break;
        case L'C':
        case L'a':
            VtMoveTo(This, X + n, Y);
            break;
        case L'D':
            VtMoveTo(This, X - n, Y);
            break;
        case L'E':
            VtMoveTo(This, 0, Y + n);
            break;
        case L'F':
            VtMoveTo(This, 0, Y - n);
            break;
        case L'G':
        case L'`':
            VtMoveTo(This, n - 1, Y);
            break;
        case L'd':
            VtMoveTo(This, X, n - 1);
            break;
        case L'H':
        case L'f':
            VtMoveTo(This, (Vt->Count > 1 ? max(Vt->Numbers[1], 1) : 1) - 1, n - 1);
            break;
        case L'J':
            if (Kind == 0)
            {
                VtErase(This, This->Top + Y, X, This->Width - 1);
                for (Row = Y + 1; Row < This->Height; ++Row)
                    VtErase(This, This->Top + Row, 0, This->Width - 1);
            }
            else if (Kind == 1)
            {
                for (Row = 0; Row < Y; ++Row)
                    VtErase(This, This->Top + Row, 0, This->Width - 1);
                VtErase(This, This->Top + Y, 0, X);
            }
            else if (Kind == 2)
            {
                for (Row = 0; Row < This->Height; ++Row)
                    VtErase(This, This->Top + Row, 0, This->Width - 1);
            }
            else if (Kind == 3 && !Vt->SavedCells)
            {
                /* Forget what went out at the top: the visible part becomes the first one */
                for (Row = 0; Row < This->Height && This->Top > 0; ++Row)
                {
                    RtlMoveMemory(ConioCoordToPointer(Buff, 0, Row), ConioCoordToPointer(Buff, 0, This->Top + Row),
                                  This->Width * sizeof(CHAR_INFO));
                }
                This->Top = 0;
                Buff->CursorPosition.Y = Y;
                for (Row = This->Height; Row < Buff->ScreenBufferSize.Y; ++Row)
                    VtErase(This, Row, 0, This->Width - 1);
                VtTouch(This, 0, 0, This->Width - 1, This->Height - 1);
            }
            break;
        case L'K':
            VtErase(This, This->Top + Y, Kind == 0 ? X : 0, Kind == 1 ? X : This->Width - 1);
            break;
        case L'L':
        case L'M':
            if (Y >= First && Y <= Last)
            {
                VtScroll(This, This->Top + Y, This->Top + Last, (SHORT)(Letter == L'L' ? -n : n));
                VtMoveTo(This, 0, Y);
            }
            break;
        case L'S':
            VtScroll(This, This->Top + First, This->Top + Last, (SHORT)n);
            break;
        case L'T':
            VtScroll(This, This->Top + First, This->Top + Last, (SHORT)-n);
            break;
        case L'@':
            VtShift(This, (SHORT)n);
            break;
        case L'P':
            VtShift(This, (SHORT)-n);
            break;
        case L'X':
            VtErase(This, This->Top + Y, X, (SHORT)min(X + n - 1, This->Width - 1));
            break;
        case L'I':
            VtMoveTo(This, (X / 8 + n) * 8, Y);
            break;
        case L'Z':
            VtMoveTo(This, ((X + 7) / 8 - n) * 8, Y);
            break;
        case L'm':
            VtSetLook(This);
            break;
        case L'r':
            Vt->MarginTop = (SHORT)min(n - 1, This->Height - 1);
            Vt->MarginBottom = (SHORT)((Vt->Count > 1 && Vt->Numbers[1]) ? min(Vt->Numbers[1], This->Height) - 1
                                                                          : This->Height - 1);
            /* All of the window is the same as none, also when the window grows later */
            if (Vt->MarginTop == 0 && Vt->MarginBottom == This->Height - 1)
                Vt->MarginBottom = 0;
            VtMoveTo(This, 0, 0);
            break;
        case L's':
            VtSaveCursor(This);
            break;
        case L'u':
            VtMoveTo(This, Vt->SavedColumn, Vt->SavedRow);
            break;
        case L'h':
            VtSwitch(This, TRUE);
            break;
        case L'l':
            VtSwitch(This, FALSE);
            break;
        case L'n':
            if (Kind == 5)
                VtAnswer(This, L"\x1B[0n");
            else if (Kind == 6)
                VtAnswer(This, L"\x1B[%d;%dR", Y + 1, X + 1);
            break;
        case L'c':
            if (Kind == 0)
                VtAnswer(This, L"\x1B[?1;0c");      /* a VT101 without extras, as on Windows */
            break;
        case L't':
            if (Kind == 18)
                VtAnswer(This, L"\x1B[8;%d;%dt", This->Height, This->Width);
            break;
    }
}

/* OSC, i.e. ESC ] number ; text: the title, and questions about the colors */
static VOID
VtCommand(PVT_WRITE This)
{
    PVT_STATE Vt = This->Vt;
    PWSTR Text = Vt->Text, New;
    INT Number = 0;
    COLORREF Color;

    if (Vt->TextKind != L']')
        return;
    Vt->Text[Vt->TextLength] = UNICODE_NULL;
    if (*Text < L'0' || *Text > L'9')
        return;
    for (; *Text >= L'0' && *Text <= L'9' && Number < 10000; ++Text)
        Number = Number * 10 + (*Text - L'0');
    if (*Text++ != L';')
        return;

    if (Number == 0 || Number == 2)
    {
        SIZE_T Bytes = wcslen(Text) * sizeof(WCHAR);

        New = ConsoleAllocHeap(HEAP_ZERO_MEMORY, Bytes + sizeof(WCHAR));
        if (!New)
            return;
        RtlCopyMemory(New, Text, Bytes);
        ConsoleFreeUnicodeString(&This->Console->Title);
        This->Console->Title.Buffer = New;
        This->Console->Title.Length = (USHORT)Bytes;
        This->Console->Title.MaximumLength = (USHORT)(Bytes + sizeof(WCHAR));
        TermChangeTitle(This->Console);
    }
    else if ((Number == 10 || Number == 11) && !wcscmp(Text, L"?"))
    {
        Color = This->Console->Colors[(Number == 10) ? (Vt->Default & 15) : ((Vt->Default >> 4) & 15)];
        VtAnswer(This, L"\x1B]%d;rgb:%02x%02x/%02x%02x/%02x%02x\x1B\\", Number, GetRValue(Color), GetRValue(Color),
                 GetGValue(Color), GetGValue(Color), GetBValue(Color), GetBValue(Color));
    }
}

/* TEXT ***********************************************************************/

/* Marks that sit on the character before, joiners, and "show it as a picture" */
static BOOLEAN
VtHasNoWidth(WCHAR Char)
{
    return (Char >= 0x0300 && Char <= 0x036F) || (Char >= 0x200B && Char <= 0x200F) ||
           (Char >= 0x2060 && Char <= 0x2064) || (Char >= 0xFE00 && Char <= 0xFE0F) || Char == 0xFEFF;
}

static VOID
VtPrint(PVT_WRITE This, WCHAR Char)
{
    PTEXTMODE_SCREEN_BUFFER Buff = This->Buff;
    PCHAR_INFO Cell;
    BOOLEAN Wide;

    if (VtHasNoWidth(Char) || IS_HIGH_SURROGATE(Char))
        return;
    Wide = IS_LOW_SURROGATE(Char) || mk_wcwidth(Char) == 2;
    if (IS_LOW_SURROGATE(Char))
        Char = 0x25A1;  /* a cell has no room for these: an empty square */

    if (This->Vt->WrapNext || (Wide && Buff->CursorPosition.X >= This->Width - 1))
    {
        This->Vt->WrapNext = FALSE;
        if (!This->Vt->NoWrap && (Buff->Mode & ENABLE_WRAP_AT_EOL_OUTPUT))
        {
            Buff->CursorPosition.X = 0;
            VtLineFeed(This);
        }
    }

    Cell = ConioCoordToPointer(Buff, Buff->CursorPosition.X, Buff->CursorPosition.Y);
    Cell->Char.UnicodeChar = Char;
    Cell->Attributes = Buff->ScreenDefaultAttrib;
    VtTouch(This, Buff->CursorPosition.X, Buff->CursorPosition.Y, Buff->CursorPosition.X, Buff->CursorPosition.Y);
    if (Wide && Buff->CursorPosition.X < This->Width - 1)
    {
        Buff->CursorPosition.X++;
        Cell[1].Char.UnicodeChar = L' ';
        Cell[1].Attributes = Buff->ScreenDefaultAttrib;
        VtTouch(This, Buff->CursorPosition.X, Buff->CursorPosition.Y, Buff->CursorPosition.X, Buff->CursorPosition.Y);
    }

    /* After the last column the cursor waits there; only the next character goes to the next line */
    if (Buff->CursorPosition.X < This->Width - 1)
        Buff->CursorPosition.X++;
    else
        This->Vt->WrapNext = TRUE;
}

static VOID
VtOne(PVT_WRITE This, WCHAR Char)
{
    PVT_STATE Vt = This->Vt;
    PTEXTMODE_SCREEN_BUFFER Buff = This->Buff;

    /* Inside a long text only its end counts */
    if (Vt->State == VtString || Vt->State == VtStringEscape)
    {
        if (Vt->State == VtStringEscape)
        {
            VtCommand(This);
            Vt->State = VtText;
            if (Char != L'\\')
            {
                Vt->State = VtEscape;
                VtOne(This, Char);
            }
        }
        else if (Char == 0x1B)
            Vt->State = VtStringEscape;
        else if (Char == L'\a' || Char == 0x9C)
        {
            VtCommand(This);
            Vt->State = VtText;
        }
        else if (Char == 0x18 || Char == 0x1A)
            Vt->State = VtText;
        else if (Vt->TextLength < ARRAYSIZE(Vt->Text) - 1)
            Vt->Text[Vt->TextLength++] = Char;
        return;
    }

    /* These work everywhere, also in the middle of a sequence */
    if (Char < L' ')
    {
        switch (Char)
        {
            case 0x1B:
                Vt->State = VtEscape;
                break;
            case 0x18:
            case 0x1A:
                Vt->State = VtText;
                break;
            case L'\r':
                Buff->CursorPosition.X = 0;
                Vt->WrapNext = FALSE;
                break;
            case L'\n':
            case L'\v':
            case L'\f':
                if (!(Buff->Mode & DISABLE_NEWLINE_AUTO_RETURN))
                    Buff->CursorPosition.X = 0;
                Vt->WrapNext = FALSE;
                VtLineFeed(This);
                break;
            case L'\b':
                if (Buff->CursorPosition.X > 0)
                    Buff->CursorPosition.X--;
                Vt->WrapNext = FALSE;
                break;
            case L'\t':
                Buff->CursorPosition.X = min((Buff->CursorPosition.X / 8 + 1) * 8, This->Width - 1);
                Vt->WrapNext = FALSE;
                break;
            case L'\a':
                This->FrontEnd->Vtbl->RingBell(This->FrontEnd);
                break;
        }
        return;
    }

    switch (Vt->State)
    {
        case VtText:
            if (Char != 0x7F)
                VtPrint(This, Char);
            return;

        case VtCharset:
            Vt->State = VtText;
            return;

        case VtEscape:
            Vt->State = VtText;
            switch (Char)
            {
                case L'[':
                    Vt->State = VtCsi;
                    Vt->Count = 1;
                    Vt->Joined = 0;
                    Vt->Prefix = Vt->Between = 0;
                    RtlZeroMemory(Vt->Numbers, sizeof(Vt->Numbers));
                    break;
                case L']':
                case L'P':
                case L'X':
                case L'^':
                case L'_':
                    Vt->State = VtString;
                    Vt->TextKind = Char;
                    Vt->TextLength = 0;
                    break;
                case L' ':
                case L'#':
                case L'%':
                case L'(':
                case L')':
                case L'*':
                case L'+':
                    Vt->State = VtCharset;
                    break;
                case L'7':
                    VtSaveCursor(This);
                    break;
                case L'8':
                    VtMoveTo(This, Vt->SavedColumn, Vt->SavedRow);
                    Vt->Look = Vt->SavedLook;
                    VtApplyLook(This);
                    break;
                case L'D':
                    VtLineFeed(This);
                    break;
                case L'E':
                    Buff->CursorPosition.X = 0;
                    VtLineFeed(This);
                    break;
                case L'M':
                    VtReverseLineFeed(This);
                    break;
                case L'c':
                    VtOtherScreen(This, FALSE);
                    Vt->ApplicationKeys = Vt->NoWrap = Vt->WrapNext = FALSE;
                    Vt->MarginTop = Vt->MarginBottom = 0;
                    Buff->CursorInfo.bVisible = TRUE;
                    VtResetLook(&Vt->Look);
                    VtApplyLook(This);
                    VtMoveTo(This, 0, 0);
                    Vt->Prefix = Vt->Between = 0;
                    Vt->Numbers[0] = 2;
                    VtControl(This, L'J');
                    break;
            }
            return;

        case VtCsi:
            if (Char >= L'0' && Char <= L'9')
            {
                if (Vt->Numbers[Vt->Count - 1] < 10000)
                    Vt->Numbers[Vt->Count - 1] = Vt->Numbers[Vt->Count - 1] * 10 + (Char - L'0');
            }
            else if (Char == L';' || Char == L':')
            {
                if (Vt->Count < ARRAYSIZE(Vt->Numbers))
                {
                    if (Char == L':')
                        Vt->Joined |= 1 << Vt->Count;
                    Vt->Count++;
                }
            }
            else if (Char >= L'<' && Char <= L'?')
                Vt->Prefix = Char;
            else if (Char < L'0')
                Vt->Between = Char;
            else
            {
                Vt->State = VtText;
                VtControl(This, Char);
            }
            return;
    }
}

/* PUBLIC FUNCTIONS ***********************************************************/

NTSTATUS
VtWriteConsole(PFRONTEND FrontEnd,
               PTEXTMODE_SCREEN_BUFFER Buff,
               PWCHAR Buffer,
               DWORD Length)
{
    VT_WRITE This;
    PCONSRV_CONSOLE Console = FrontEnd->Console;
    SHORT OldTop, OldX, OldY;
    BOOLEAN OldVisible;
    DWORD i;

    if (!Length)
        return STATUS_SUCCESS;

    This.FrontEnd = FrontEnd;
    This.Console = Console;
    This.Buff = Buff;
    This.Vt = &Console->Vt;
    This.Width = Buff->ScreenBufferSize.X;
    This.Height = min(Buff->ViewSize.Y, Buff->ScreenBufferSize.Y);
    if (This.Width <= 0 || This.Height <= 0)
        return STATUS_SUCCESS;

    if (!This.Vt->Ready)
    {
        This.Vt->Ready = TRUE;
        This.Vt->Default = Buff->ScreenDefaultAttrib & ATTRIBUTE_COLORS;
        This.Vt->State = VtText;
        VtResetLook(&This.Vt->Look);
        This.Vt->SavedLook = This.Vt->Look;
        This.Vt->LastAttribute = Buff->ScreenDefaultAttrib;
    }
    else if (This.Vt->LastAttribute != Buff->ScreenDefaultAttrib)
    {
        /* Somebody used SetConsoleTextAttribute meanwhile: those are the wishes now */
        VtResetLook(&This.Vt->Look);
        This.Vt->Look.Fore = Buff->ScreenDefaultAttrib & 15;
        This.Vt->Look.Back = (Buff->ScreenDefaultAttrib >> 4) & 15;
    }

    OldX = Buff->CursorPosition.X;
    OldY = Buff->CursorPosition.Y;
    OldVisible = !!Buff->CursorInfo.bVisible;
    if (This.Vt->WrapColumn != OldX || This.Vt->WrapRow != OldY)
        This.Vt->WrapNext = FALSE;

    /* The visible part follows the cursor, as it does for ordinary text */
    OldTop = Buff->ViewOrigin.Y;
    This.Top = OldTop;
    if (OldY >= This.Top + This.Height)
        This.Top = OldY - This.Height + 1;
    else if (OldY < This.Top)
        This.Top = OldY;

    This.Dirty.Left = This.Dirty.Top = MAXSHORT;
    This.Dirty.Right = This.Dirty.Bottom = -1;

    for (i = 0; i < Length; ++i)
        VtOne(&This, Buffer[i]);

    This.Vt->LastAttribute = Buff->ScreenDefaultAttrib;
    This.Vt->WrapColumn = Buff->CursorPosition.X;
    This.Vt->WrapRow = Buff->CursorPosition.Y;
    Buff->ViewOrigin.Y = This.Top;

    if ((PCONSOLE_SCREEN_BUFFER)Buff != Console->ActiveBuffer)
        return STATUS_SUCCESS;

    if (This.Top != OldTop)
    {
        /* This puts the scroll bar right, too */
        VtTouch(&This, 0, This.Top, This.Width - 1, This.Top + This.Height - 1);
        FrontEnd->Vtbl->ResizeTerminal(FrontEnd);
    }
    if (This.Dirty.Right >= 0)
        FrontEnd->Vtbl->DrawRegion(FrontEnd, &This.Dirty);
    if (OldX != Buff->CursorPosition.X || OldY != Buff->CursorPosition.Y || OldVisible != !!Buff->CursorInfo.bVisible)
        FrontEnd->Vtbl->SetScreenInfo(FrontEnd, (PCONSOLE_SCREEN_BUFFER)Buff, OldX, OldY);
    return STATUS_SUCCESS;
}

VOID
VtFree(PCONSRV_CONSOLE Console)
{
    if (Console->Vt.SavedCells)
        ConsoleFreeHeap(Console->Vt.SavedCells);
    RtlZeroMemory(&Console->Vt, sizeof(Console->Vt));
}

/*
 * A key for a program that wants keys as text. TRUE: done, the event itself
 * must not go into the queue any more.
 */
BOOLEAN
VtProcessKey(PCONSRV_CONSOLE Console,
             PKEY_EVENT_RECORD Key)
{
    static const struct { UCHAR Key; WCHAR Letter; UCHAR Number; } Keys[] =
    {
        { VK_UP, L'A', 0 }, { VK_DOWN, L'B', 0 }, { VK_RIGHT, L'C', 0 }, { VK_LEFT, L'D', 0 },
        { VK_HOME, L'H', 0 }, { VK_END, L'F', 0 },
        { VK_F1, L'P', 0 }, { VK_F2, L'Q', 0 }, { VK_F3, L'R', 0 }, { VK_F4, L'S', 0 },
        { VK_INSERT, 0, 2 }, { VK_DELETE, 0, 3 }, { VK_PRIOR, 0, 5 }, { VK_NEXT, 0, 6 },
        { VK_F5, 0, 15 }, { VK_F6, 0, 17 }, { VK_F7, 0, 18 }, { VK_F8, 0, 19 },
        { VK_F9, 0, 20 }, { VK_F10, 0, 21 }, { VK_F11, 0, 23 }, { VK_F12, 0, 24 },
    };
    DWORD State = Key->dwControlKeyState;
    BOOLEAN Shift = !!(State & SHIFT_PRESSED);
    BOOLEAN Alt = !!(State & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED));
    BOOLEAN Control = !!(State & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED));
    INT Modifiers = 1 + (Shift ? 1 : 0) + (Alt ? 2 : 0) + (Control ? 4 : 0);
    WCHAR Text[16], Char = Key->uChar.UnicodeChar;
    ULONG i;

    /* Text has no "key let go"; Alt with numbers gives its character then */
    if (!Key->bKeyDown)
        return !(Key->wVirtualKeyCode == VK_MENU && Char);

    if (Key->wVirtualKeyCode == VK_BACK)
    {
        Text[0] = 0x1B;
        Text[1] = Control ? L'\b' : 0x7F;
        ConioAddInputText(Console, Alt ? Text : Text + 1, Alt ? 2 : 1);
        return TRUE;
    }
    if (Key->wVirtualKeyCode == VK_TAB && Shift)
    {
        ConioAddInputText(Console, L"\x1B[Z", 3);
        return TRUE;
    }
    if (Char)
    {
        if (!Alt || Control)
            return FALSE;       /* Ctrl and Alt together are AltGr */
        Text[0] = 0x1B;
        Text[1] = Char;
        ConioAddInputText(Console, Text, 2);
        return TRUE;
    }

    for (i = 0; i < ARRAYSIZE(Keys); ++i)
    {
        if (Keys[i].Key != Key->wVirtualKeyCode)
            continue;
        if (Keys[i].Number && Modifiers == 1)
            _snwprintf(Text, ARRAYSIZE(Text), L"\x1B[%d~", Keys[i].Number);
        else if (Keys[i].Number)
            _snwprintf(Text, ARRAYSIZE(Text), L"\x1B[%d;%d~", Keys[i].Number, Modifiers);
        else if (Modifiers != 1)
            _snwprintf(Text, ARRAYSIZE(Text), L"\x1B[1;%d%c", Modifiers, Keys[i].Letter);
        else
            _snwprintf(Text, ARRAYSIZE(Text), L"\x1B%c%c",
                       (Console->Vt.ApplicationKeys || Keys[i].Letter >= L'P') ? L'O' : L'[', Keys[i].Letter);
        ConioAddInputText(Console, Text, (ULONG)wcslen(Text));
        return TRUE;
    }
    return TRUE;    /* Shift and the like alone say nothing */
}

/* EOF */
