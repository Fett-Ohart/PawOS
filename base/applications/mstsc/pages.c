/*
 * PROJECT:     PawOS Remote Desktop Connection
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The pages behind "Options"
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "mstsc.h"

enum { PAGE_GENERAL, PAGE_DISPLAY, PAGE_LOCAL, PAGE_PROGRAMS, PAGE_EXPERIENCE, PAGE_ADVANCED };

const UINT g_PageDialogs[PAGE_COUNT] =
    { IDD_GENERAL, IDD_DISPLAY, IDD_LOCAL, IDD_PROGRAMS, IDD_EXPERIENCE, IDD_ADVANCED };
const UINT g_PageNames[PAGE_COUNT] =
    { IDS_TAB, IDS_TAB + 1, IDS_TAB + 2, IDS_TAB + 3, IDS_TAB + 4, IDS_TAB + 5 };

/* The sizes for the slider, smaller than the screen; the last step is always the full screen */
static const SIZE g_AllSizes[] =
{
    { 800, 600 }, { 1024, 768 }, { 1280, 720 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1600, 900 },
    { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1080 }, { 2560, 1440 }, { 2560, 1600 },
    { 3440, 1440 }, { 3840, 2160 },
};
static SIZE g_Sizes[RTL_NUMBER_OF_V1(g_AllSizes) + 1];
static INT g_SizeCount;

static const INT g_Depths[] = { 15, 16, 24, 32 };

/* Ticks on the page and the names in the file. "disable" settings are the other way round. */
static const struct
{
    BYTE Page;
    BYTE Default;
    BYTE Inverse;
    WORD Id;
    PCWSTR Key;
} g_Ticks[] =
{
    { PAGE_DISPLAY, 1, 0, IDC_BAR, L"displayconnectionbar" },
    { PAGE_DISPLAY, 0, 0, IDC_ALLSCREENS, L"use multimon" },
    { PAGE_DISPLAY, 1, 0, IDC_FOLLOW, L"dynamic resolution" },
    { PAGE_LOCAL, 0, 0, IDC_MICROPHONE, L"audiocapturemode" },
    { PAGE_LOCAL, 1, 0, IDC_CLIPBOARD, L"redirectclipboard" },
    { PAGE_LOCAL, 0, 0, IDC_PRINTERS, L"redirectprinters" },
    { PAGE_EXPERIENCE, 1, 1, IDC_WALLPAPER, L"disable wallpaper" },
    { PAGE_EXPERIENCE, 1, 0, IDC_SMOOTHFONTS, L"allow font smoothing" },
    { PAGE_EXPERIENCE, 1, 1, IDC_FULLDRAG, L"disable full window drag" },
    { PAGE_EXPERIENCE, 1, 1, IDC_ANIMATION, L"disable menu anims" },
    { PAGE_EXPERIENCE, 1, 1, IDC_THEMES, L"disable themes" },
    { PAGE_EXPERIENCE, 1, 0, IDC_RECONNECT, L"autoreconnection enabled" },
};

/* What each speed switches on: background, letters, dragging, animation, themes */
static const WORD g_SpeedIds[] = { IDC_WALLPAPER, IDC_SMOOTHFONTS, IDC_FULLDRAG, IDC_ANIMATION, IDC_THEMES };
static const BYTE g_Speeds[3][RTL_NUMBER_OF_V1(g_SpeedIds)] = { { 0, 0, 0, 0, 1 }, { 0, 1, 1, 0, 1 }, { 1, 1, 1, 1, 1 } };
#define SPEED_CUSTOM    3

static VOID
FillCombo(HWND hDlg, UINT Id, UINT FirstText, INT Count)
{
    INT i;

    for (i = 0; i < Count; ++i)
        SendDlgItemMessageW(hDlg, Id, CB_ADDSTRING, 0, (LPARAM)Text(FirstText + i));
}

static INT
GetChoice(HWND hDlg, UINT Id, INT Default)
{
    INT Choice = (INT)SendDlgItemMessageW(hDlg, Id, CB_GETCURSEL, 0, 0);

    return Choice == CB_ERR ? Default : Choice;
}

static VOID
SetChoice(HWND hDlg, UINT Id, INT Choice, INT Count)
{
    SendDlgItemMessageW(hDlg, Id, CB_SETCURSEL, (Choice >= 0 && Choice < Count) ? Choice : 0, 0);
}

static VOID
ShowSize(HWND hDlg)
{
    INT Pos = (INT)SendDlgItemMessageW(hDlg, IDC_DESKSIZE, TBM_GETPOS, 0, 0);
    WCHAR Line[64];

    if (Pos >= g_SizeCount)
        StringCchCopyW(Line, ARRAYSIZE(Line), Text(IDS_FULLSCREEN));
    else
        StringCchPrintfW(Line, ARRAYSIZE(Line), Text(IDS_PIXELS), g_Sizes[Pos].cx, g_Sizes[Pos].cy);
    SetDlgItemTextW(hDlg, IDC_SIZETEXT, Line);
    /* Following the window means nothing without a window, all screens nothing without the full one */
    EnableWindow(GetDlgItem(hDlg, IDC_FOLLOW), Pos < g_SizeCount);
    EnableWindow(GetDlgItem(hDlg, IDC_ALLSCREENS), Pos >= g_SizeCount);
}

static VOID
ShowSpeed(HWND hDlg)
{
    INT Speed, i;

    for (Speed = 0; Speed < SPEED_CUSTOM; ++Speed)
    {
        for (i = 0; i < ARRAYSIZE(g_SpeedIds); ++i)
        {
            if ((IsDlgButtonChecked(hDlg, g_SpeedIds[i]) == BST_CHECKED) != g_Speeds[Speed][i])
                break;
        }
        if (i == ARRAYSIZE(g_SpeedIds))
            break;
    }
    SendDlgItemMessageW(hDlg, IDC_SPEED, CB_SETCURSEL, Speed, 0);
}

static VOID
ShowProgram(HWND hDlg)
{
    BOOL On = IsDlgButtonChecked(hDlg, IDC_STARTPROGRAM) == BST_CHECKED;

    EnableWindow(GetDlgItem(hDlg, IDC_PROGRAM), On);
    EnableWindow(GetDlgItem(hDlg, IDC_FOLDER), On);
}

static VOID
OnInit(HWND hDlg, INT Page)
{
    INT i;

    switch (Page)
    {
        case PAGE_GENERAL:
            FillComputers(GetDlgItem(hDlg, IDC_COMPUTER));
            SendDlgItemMessageW(hDlg, IDC_COMPUTER, CB_LIMITTEXT, 255, 0);
            SendDlgItemMessageW(hDlg, IDC_USER, EM_LIMITTEXT, 255, 0);
            break;

        case PAGE_DISPLAY:
            g_SizeCount = 0;
            for (i = 0; i < ARRAYSIZE(g_AllSizes); ++i)
            {
                if (g_AllSizes[i].cx < GetSystemMetrics(SM_CXSCREEN) && g_AllSizes[i].cy < GetSystemMetrics(SM_CYSCREEN))
                    g_Sizes[g_SizeCount++] = g_AllSizes[i];
            }
            SendDlgItemMessageW(hDlg, IDC_DESKSIZE, TBM_SETRANGE, TRUE, MAKELPARAM(0, g_SizeCount));
            SendDlgItemMessageW(hDlg, IDC_DESKSIZE, TBM_SETPAGESIZE, 0, 1);
            FillCombo(hDlg, IDC_COLORS, IDS_COLORS, ARRAYSIZE(g_Depths));
            break;

        case PAGE_LOCAL:
            FillCombo(hDlg, IDC_SOUND, IDS_SOUND, 3);
            FillCombo(hDlg, IDC_KEYS, IDS_KEYS, 3);
            break;

        case PAGE_EXPERIENCE:
            FillCombo(hDlg, IDC_SPEED, IDS_SPEED, SPEED_CUSTOM + 1);
            break;

        case PAGE_ADVANCED:
            FillCombo(hDlg, IDC_AUTH, IDS_AUTH, 3);
            break;
    }
}

INT_PTR CALLBACK
PageProc(HWND hDlg, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    INT i, Speed;

    switch (Msg)
    {
        case WM_INITDIALOG:
            OnInit(hDlg, (INT)lParam);
            return FALSE;

        case WM_HSCROLL:
            ShowSize(hDlg);
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_SAVE:
                case IDC_SAVEAS:
                case IDC_OPEN:
                    PostMessageW(GetParent(hDlg), WM_COMMAND, wParam, lParam);
                    return TRUE;

                case IDC_SPEED:
                    Speed = GetChoice(hDlg, IDC_SPEED, SPEED_CUSTOM);
                    if (HIWORD(wParam) == CBN_SELCHANGE && Speed < SPEED_CUSTOM)
                    {
                        for (i = 0; i < ARRAYSIZE(g_SpeedIds); ++i)
                            CheckDlgButton(hDlg, g_SpeedIds[i], g_Speeds[Speed][i]);
                    }
                    return TRUE;

                case IDC_WALLPAPER:
                case IDC_SMOOTHFONTS:
                case IDC_FULLDRAG:
                case IDC_ANIMATION:
                case IDC_THEMES:
                    ShowSpeed(hDlg);
                    return TRUE;

                case IDC_STARTPROGRAM:
                    ShowProgram(hDlg);
                    return TRUE;
            }
            break;
    }
    return FALSE;
}

VOID
Pages_Load(HWND *Pages)
{
    HWND hDlg;
    INT i, Pos, Width, Height;

    for (i = 0; i < ARRAYSIZE(g_Ticks); ++i)
    {
        BOOL On = Rdp_GetInt(g_Ticks[i].Key, g_Ticks[i].Default ^ g_Ticks[i].Inverse) != 0;
        CheckDlgButton(Pages[g_Ticks[i].Page], g_Ticks[i].Id, On != g_Ticks[i].Inverse);
    }

    SetDlgItemTextW(Pages[PAGE_GENERAL], IDC_COMPUTER, Rdp_GetString(L"full address"));
    SetDlgItemTextW(Pages[PAGE_GENERAL], IDC_USER, Rdp_GetString(L"username"));

    hDlg = Pages[PAGE_DISPLAY];
    Width = Rdp_GetInt(L"desktopwidth", 0);
    Height = Rdp_GetInt(L"desktopheight", 0);
    Pos = g_SizeCount;
    if (Rdp_GetInt(L"screen mode id", 2) == 1)
    {
        /* The biggest step that isn't bigger than what the file asks for */
        for (Pos = 0; Pos + 1 < g_SizeCount && g_Sizes[Pos + 1].cx <= Width && g_Sizes[Pos + 1].cy <= Height; ++Pos);
    }
    SendDlgItemMessageW(hDlg, IDC_DESKSIZE, TBM_SETPOS, TRUE, Pos);
    ShowSize(hDlg);
    for (i = ARRAYSIZE(g_Depths) - 1; i > 0 && g_Depths[i] > Rdp_GetInt(L"session bpp", 32); --i);
    SendDlgItemMessageW(hDlg, IDC_COLORS, CB_SETCURSEL, i, 0);

    hDlg = Pages[PAGE_LOCAL];
    SetChoice(hDlg, IDC_SOUND, Rdp_GetInt(L"audiomode", 0), 3);
    SetChoice(hDlg, IDC_KEYS, Rdp_GetInt(L"keyboardhook", 2), 3);
    CheckDlgButton(hDlg, IDC_DRIVES, *Rdp_GetString(L"drivestoredirect") != 0);

    hDlg = Pages[PAGE_PROGRAMS];
    SetDlgItemTextW(hDlg, IDC_PROGRAM, Rdp_GetString(L"alternate shell"));
    SetDlgItemTextW(hDlg, IDC_FOLDER, Rdp_GetString(L"shell working directory"));
    CheckDlgButton(hDlg, IDC_STARTPROGRAM, *Rdp_GetString(L"alternate shell") != 0);
    ShowProgram(hDlg);

    ShowSpeed(Pages[PAGE_EXPERIENCE]);

    hDlg = Pages[PAGE_ADVANCED];
    SetChoice(hDlg, IDC_AUTH, Rdp_GetInt(L"authentication level", 2), 3);
    SetDlgItemTextW(hDlg, IDC_GATEWAY, Rdp_GetString(L"gatewayhostname"));
    SetDlgItemTextW(hDlg, IDC_GATEWAYUSER, Rdp_GetString(L"gatewayusername"));
    CheckDlgButton(hDlg, IDC_GATEWAYSAME, Rdp_GetInt(L"promptcredentialonce", 1) != 0);
}

static VOID
StoreText(HWND hDlg, UINT Id, PCWSTR Key)
{
    WCHAR Value[MAX_VALUE];

    GetDlgItemTextW(hDlg, Id, Value, ARRAYSIZE(Value));
    StrTrimW(Value, L" \t");
    /* An empty line is only written over something that was there */
    if (*Value || *Rdp_GetString(Key))
        Rdp_SetString(Key, Value);
}

VOID
Pages_Store(HWND *Pages)
{
    HWND hDlg;
    WCHAR Value[MAX_VALUE];
    INT i, Pos;

    for (i = 0; i < ARRAYSIZE(g_Ticks); ++i)
    {
        BOOL On = IsDlgButtonChecked(Pages[g_Ticks[i].Page], g_Ticks[i].Id) == BST_CHECKED;
        Rdp_SetInt(g_Ticks[i].Key, On != g_Ticks[i].Inverse);
    }

    StoreText(Pages[PAGE_GENERAL], IDC_COMPUTER, L"full address");
    StoreText(Pages[PAGE_GENERAL], IDC_USER, L"username");

    hDlg = Pages[PAGE_DISPLAY];
    Pos = (INT)SendDlgItemMessageW(hDlg, IDC_DESKSIZE, TBM_GETPOS, 0, 0);
    Rdp_SetInt(L"screen mode id", Pos >= g_SizeCount ? 2 : 1);
    if (Pos < g_SizeCount)
    {
        Rdp_SetInt(L"desktopwidth", g_Sizes[Pos].cx);
        Rdp_SetInt(L"desktopheight", g_Sizes[Pos].cy);
    }
    Rdp_SetInt(L"session bpp", g_Depths[GetChoice(hDlg, IDC_COLORS, 3)]);

    hDlg = Pages[PAGE_LOCAL];
    Rdp_SetInt(L"audiomode", GetChoice(hDlg, IDC_SOUND, 0));
    Rdp_SetInt(L"keyboardhook", GetChoice(hDlg, IDC_KEYS, 2));
    if (IsDlgButtonChecked(hDlg, IDC_DRIVES) != BST_CHECKED)
        Rdp_SetString(L"drivestoredirect", L"");
    else if (!*Rdp_GetString(L"drivestoredirect"))
        Rdp_SetString(L"drivestoredirect", L"*");

    hDlg = Pages[PAGE_PROGRAMS];
    if (IsDlgButtonChecked(hDlg, IDC_STARTPROGRAM) == BST_CHECKED)
    {
        StoreText(hDlg, IDC_PROGRAM, L"alternate shell");
        StoreText(hDlg, IDC_FOLDER, L"shell working directory");
    }
    else
    {
        Rdp_SetString(L"alternate shell", L"");
        Rdp_SetString(L"shell working directory", L"");
    }

    hDlg = Pages[PAGE_ADVANCED];
    Rdp_SetInt(L"authentication level", GetChoice(hDlg, IDC_AUTH, 2));
    StoreText(hDlg, IDC_GATEWAY, L"gatewayhostname");
    StoreText(hDlg, IDC_GATEWAYUSER, L"gatewayusername");
    GetDlgItemTextW(hDlg, IDC_GATEWAY, Value, ARRAYSIZE(Value));
    StrTrimW(Value, L" \t");
    Rdp_SetInt(L"gatewayusagemethod", *Value ? 2 : 0);          /* 2: only when it doesn't work without */
    Rdp_SetInt(L"gatewayprofileusagemethod", *Value ? 1 : 0);
    Rdp_SetInt(L"promptcredentialonce", IsDlgButtonChecked(hDlg, IDC_GATEWAYSAME) == BST_CHECKED);
}
