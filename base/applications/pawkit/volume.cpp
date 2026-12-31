/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A slider for the sound of the whole PC, and one for each program that has sound
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Opens above the speaker beside the clock (dll/shellext/stobject/volume.cpp). The slider of the PC is the sound card's own
 * one, through winmm; those of the programs come from the audio engine (dll/win32/mmdevapi).
 */

#include "precomp.h"
#include <mmsystem.h>
#include <mmddk.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <winver.h>
#include <audiosrv/audioengine.h>
#include "canvas.h"
#include "volume.h"

#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000
#endif
extern "C" WINBASEAPI BOOL WINAPI QueryFullProcessImageNameW(HANDLE, DWORD, LPWSTR, PDWORD);

#define MARGIN      14
#define PAD         12
#define CX_PANEL    344
#define CY_HEADER   42
#define CY_ROW      54
#define CY_SWITCH   40
#define CY_FOOT     40
#define ROWS        4           /* of programs */
#define MAX_ROWS    32
#define MAX_PIDS    16
#define X_SLIDER    50          /* from the left end of a row */
#define W_NUMBER    52
#define TIMER_READ  1
#define TIMER_LEVEL 2

enum { HIT_NONE = -1, HIT_SETTINGS = 1000, HIT_MIXER = 1001, HIT_SURROUND = 1002 };
enum { PART_NONE, PART_PICTURE, PART_SLIDER };

/* Row 0 is the whole PC */
struct CSound
{
    WCHAR Path[MAX_PATH], Name[80];
    DWORD Pids[MAX_PIDS];       /* a program can run more than once and is still one row */
    INT cPids, Volume;          /* from 0 to 100 */
    BOOL Mute, Playing, Seen, Old;
    CPic Icon;
    IAudioMeterInformation *Meters[MAX_PIDS];
    INT cMeters, Level;         /* how loud it is right now, from 0 to 100 */

    CSound() : cMeters(0), Level(0) { }
    ~CSound() { DropMeters(); }
    void DropMeters()
    {
        while (cMeters)
            Meters[--cMeters]->Release();
    }
    void AddMeter(IUnknown *from)
    {
        if (cMeters < MAX_PIDS && SUCCEEDED(from->QueryInterface(IID_IAudioMeterInformation, (void **)&Meters[cMeters])))
            cMeters++;
    }
};

static HWND s_hwnd;
static CCanvas s_Canvas;
static CSound *s_Sounds[MAX_ROWS];
static INT s_cSounds, s_Hot = HIT_NONE, s_Top, s_Drag = HIT_NONE;
static BOOL s_NoCard;           /* there is no sound card, or it has no slider */
static DWORD s_HiddenAt;
static INT s_Surround = -1;     /* 1 on, 0 off, -1 the audio engine doesn't answer */

/***** the whole PC *****/

struct CMixer
{
    HMIXER hMixer;
    MIXERCONTROLW Volume, Mute;
    BOOL HasMute;
    DWORD cChannels;

    BOOL Find(DWORD line, DWORD type, MIXERCONTROLW &control)
    {
        MIXERLINECONTROLSW controls = { sizeof(controls) };
        ZeroMemory(&control, sizeof(control));
        control.cbStruct = sizeof(control);
        controls.dwLineID = line;
        controls.dwControlType = type;
        controls.cControls = 1;
        controls.cbmxctrl = sizeof(control);
        controls.pamxctrl = &control;
        return !mixerGetLineControlsW((HMIXEROBJ)hMixer, &controls, MIXER_OBJECTF_HMIXER | MIXER_GETLINECONTROLSF_ONEBYTYPE);
    }

    CMixer() : hMixer(NULL), HasMute(FALSE), cChannels(1)
    {
        DWORD wave = 0, status = 0;
        UINT id = 0;
        if (waveOutMessage((HWAVEOUT)(ULONG_PTR)WAVE_MAPPER, DRVM_MAPPER_PREFERRED_GET, (DWORD_PTR)&wave, (DWORD_PTR)&status))
            return;
        if (wave != (DWORD)-1 && mixerGetID((HMIXEROBJ)(ULONG_PTR)wave, &id, MIXER_OBJECTF_WAVEOUT))
            return;
        if (mixerOpen(&hMixer, id, 0, 0, MIXER_OBJECTF_MIXER))
        {
            hMixer = NULL;
            return;
        }
        MIXERLINEW line = { sizeof(line) };
        line.dwComponentType = MIXERLINE_COMPONENTTYPE_DST_SPEAKERS;
        if (mixerGetLineInfoW((HMIXEROBJ)hMixer, &line, MIXER_OBJECTF_HMIXER | MIXER_GETLINEINFOF_COMPONENTTYPE) ||
            !Find(line.dwLineID, MIXERCONTROL_CONTROLTYPE_VOLUME, Volume) || Volume.Bounds.dwMaximum <= Volume.Bounds.dwMinimum)
        {
            mixerClose(hMixer);
            hMixer = NULL;
            return;
        }
        cChannels = (Volume.fdwControl & MIXERCONTROL_CONTROLF_UNIFORM) ? 1 : max(1u, min((UINT)line.cChannels, 8u));
        HasMute = Find(line.dwLineID, MIXERCONTROL_CONTROLTYPE_MUTE, Mute);
    }
    ~CMixer()
    {
        if (hMixer)
            mixerClose(hMixer);
    }

    BOOL Details(const MIXERCONTROLW &control, DWORD channels, PVOID data, BOOL set)
    {
        MIXERCONTROLDETAILS details = { sizeof(details) };
        details.dwControlID = control.dwControlID;
        details.cChannels = channels;
        details.cbDetails = sizeof(DWORD);
        details.paDetails = data;
        return !(set ? mixerSetControlDetails((HMIXEROBJ)hMixer, &details, MIXER_OBJECTF_HMIXER | MIXER_SETCONTROLDETAILSF_VALUE)
                     : mixerGetControlDetailsW((HMIXEROBJ)hMixer, &details, MIXER_OBJECTF_HMIXER | MIXER_GETCONTROLDETAILSF_VALUE));
    }

    static DWORD Loudest(const DWORD *values, DWORD count)
    {
        DWORD loudest = 0;
        for (DWORD i = 0; i < count; i++)
            loudest = max(loudest, values[i]);
        return loudest;
    }

    BOOL Get(CSound *sound)
    {
        DWORD values[8] = { 0 }, mute = 0;
        if (!hMixer || !Details(Volume, cChannels, values, FALSE))
            return FALSE;
        DWORD range = Volume.Bounds.dwMaximum - Volume.Bounds.dwMinimum;
        sound->Volume = MulDiv(Loudest(values, cChannels) - Volume.Bounds.dwMinimum, 100, range);
        sound->Mute = HasMute && Details(Mute, 1, &mute, FALSE) && mute;
        return TRUE;
    }

    void Set(const CSound *sound)
    {
        DWORD values[8] = { 0 }, mute = sound->Mute;
        if (!hMixer || !Details(Volume, cChannels, values, FALSE))
            return;
        /* louder on one side stays that way */
        DWORD low = Volume.Bounds.dwMinimum, range = Volume.Bounds.dwMaximum - low;
        DWORD loudest = Loudest(values, cChannels) - low, wanted = MulDiv(sound->Volume, range, 100);
        for (DWORD i = 0; i < cChannels; i++)
            values[i] = low + (loudest ? MulDiv(values[i] - low, wanted, loudest) : wanted);
        Details(Volume, cChannels, values, TRUE);
        if (HasMute)
            Details(Mute, 1, &mute, TRUE);
    }
};

/***** surround sound in headphones *****/

/* on: 1 or 0 to change it, -1 only to ask. Gives back how it is now, or -1. */
static INT Surround(INT on)
{
    HANDLE pipe = CreateFileW(AE_PIPE_NAME, GENERIC_READ | FILE_WRITE_DATA, 0, NULL, OPEN_EXISTING, 0, NULL);
    INT result = -1;
    if (pipe == INVALID_HANDLE_VALUE)
        return -1;
    for (INT step = 0; step < (on < 0 ? 1 : 2); step++)
    {
        AE_REQUEST request = { AE_VERSION };
        AE_REPLY reply;
        DWORD done;
        result = -1;
        request.Op = step ? AeSetSurround : AeHello;
        request.Index = step ? on : GetCurrentProcessId();      /* the first request says who it is */
        if (!WriteFile(pipe, &request, sizeof(request), &done, NULL) || done != sizeof(request))
            break;
        DWORD have = 0;
        while (have < sizeof(reply) && ReadFile(pipe, (BYTE *)&reply + have, sizeof(reply) - have, &done, NULL) && done)
            have += done;
        if (have != sizeof(reply))
            break;
        result = reply.Surround != 0;
    }
    CloseHandle(pipe);
    return result;
}

/***** the programs *****/

static BOOL PathOf(DWORD pid, LPWSTR path)
{
    DWORD size = MAX_PATH;
    path[0] = 0;
    /* PawOS needs the full right for the name. Programs of an administrator may only give the small one */
    HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hProcess)
        hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProcess)
        return FALSE;
    BOOL good = QueryFullProcessImageNameW(hProcess, 0, path, &size);
    CloseHandle(hProcess);
    return good && path[0];
}

/* What the program calls itself */
static void NameOf(LPCWSTR path, LPWSTR name, INT size)
{
    DWORD zero, cb = GetFileVersionInfoSizeW(path, &zero);
    BYTE *data = cb ? new BYTE[cb] : NULL;
    struct { WORD Language, Page; } *words;
    UINT length;
    LPWSTR text;
    WCHAR key[64];
    name[0] = 0;
    if (data && GetFileVersionInfoW(path, 0, cb, data) &&
        VerQueryValueW(data, L"\\VarFileInfo\\Translation", (LPVOID *)&words, &length) && length >= sizeof(*words))
    {
        StringCchPrintfW(key, _countof(key), L"\\StringFileInfo\\%04x%04x\\FileDescription", words->Language, words->Page);
        if (VerQueryValueW(data, key, (LPVOID *)&text, &length) && length)
            lstrcpynW(name, text, size);
    }
    delete[] data;
    StrTrimW(name, L" ");
    if (!name[0])
    {
        lstrcpynW(name, PathFindFileNameW(path), size);
        PathRemoveExtensionW(name);
    }
}

static CSound *RowOf(DWORD pid, BOOL system)
{
    WCHAR path[MAX_PATH];
    /* the beeps and chimes are played by winlogon, which nobody knows by that name */
    if (!system)
    {
        if (!PathOf(pid, path))
            return NULL;
        system = !lstrcmpiW(PathFindFileNameW(path), L"winlogon.exe");
    }
    if (system)
        LoadStringW(g_hInstance, IDS_VOLUME_SYSTEM, path, _countof(path));      /* stands in for the path */
    for (INT i = 1; i < s_cSounds; i++)
    {
        if (!lstrcmpiW(s_Sounds[i]->Path, path))
            return s_Sounds[i];
    }
    if (s_cSounds == MAX_ROWS)
        return NULL;
    CSound *sound = new CSound;
    ZeroMemory(sound->Pids, sizeof(sound->Pids));
    sound->cPids = 0;
    sound->Seen = sound->Old = FALSE;
    lstrcpynW(sound->Path, path, _countof(sound->Path));
    if (system)
        lstrcpynW(sound->Name, path, _countof(sound->Name));
    else
        NameOf(path, sound->Name, _countof(sound->Name));
    SHFILEINFOW sfi = { 0 };
    if (!system && SHGetFileInfoW(path, 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_LARGEICON) && sfi.hIcon)
    {
        sound->Icon.FromIcon(sfi.hIcon, s_Canvas.S(28));
        DestroyIcon(sfi.hIcon);
    }
    return s_Sounds[s_cSounds++] = sound;
}

/* Goes through all sessions. set: gives those of this row its volume. Else: reads them all into the rows */
static void Sessions(const CSound *set)
{
    IMMDeviceEnumerator *devices = NULL;
    IMMDevice *device = NULL;
    IAudioSessionManager2 *manager = NULL;
    IAudioSessionEnumerator *list = NULL;
    INT count = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, IID_IMMDeviceEnumerator, (void **)&devices)) &&
        SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)) &&
        SUCCEEDED(device->Activate(IID_IAudioSessionManager2, CLSCTX_ALL, NULL, (void **)&manager)) &&
        SUCCEEDED(manager->GetSessionEnumerator(&list)))
    {
        list->GetCount(&count);
    }
    if (!set && device)
    {
        CSound *all = s_Sounds[0];
        all->DropMeters();
        if (SUCCEEDED(device->Activate(IID_IAudioMeterInformation, CLSCTX_ALL, NULL, (void **)&all->Meters[0])))
            all->cMeters = 1;
    }
    for (INT i = 0; i < count; i++)
    {
        IAudioSessionControl *control = NULL;
        IAudioSessionControl2 *control2 = NULL;
        ISimpleAudioVolume *volume = NULL;
        AudioSessionState state = AudioSessionStateExpired;
        DWORD pid = 0;
        float level = 1;
        BOOL mute = FALSE;
        if (SUCCEEDED(list->GetSession(i, &control)) && SUCCEEDED(control->GetState(&state)) &&
            state != AudioSessionStateExpired && SUCCEEDED(control->QueryInterface(IID_IAudioSessionControl2, (void **)&control2)) &&
            SUCCEEDED(control->QueryInterface(IID_ISimpleAudioVolume, (void **)&volume)) && SUCCEEDED(control2->GetProcessId(&pid)))
        {
            if (set)
            {
                for (INT j = 0; j < set->cPids; j++)
                {
                    if (set->Pids[j] != pid)
                        continue;
                    volume->SetMasterVolume(set->Volume / 100.0f, NULL);
                    volume->SetMute(set->Mute, NULL);
                }
            }
            else if (SUCCEEDED(volume->GetMasterVolume(&level)) && SUCCEEDED(volume->GetMute(&mute)))
            {
                CSound *sound = RowOf(pid, control2->IsSystemSoundsSession() == S_OK || !pid);
                if (sound)
                {
                    INT percent = (INT)(level * 100 + 0.5f);
                    if (!sound->Seen)
                    {
                        sound->Seen = TRUE;
                        sound->Playing = FALSE;
                        sound->cPids = 0;
                        sound->Volume = percent;
                        sound->Mute = mute;
                        sound->DropMeters();
                    }
                    sound->AddMeter(control);
                    sound->Playing |= state == AudioSessionStateActive;
                    if (sound->cPids < MAX_PIDS)
                        sound->Pids[sound->cPids++] = pid;
                }
            }
        }
        if (volume)
            volume->Release();
        if (control2)
            control2->Release();
        if (control)
            control->Release();
    }
    if (list)
        list->Release();
    if (manager)
        manager->Release();
    if (device)
        device->Release();
    if (devices)
        devices->Release();
}

static void ReadAll()
{
    if (!s_cSounds)
    {
        s_Sounds[0] = new CSound;
        s_Sounds[0]->Path[0] = 0;
        s_Sounds[0]->cPids = 0;
        s_Sounds[0]->Volume = 0;
        s_Sounds[0]->Mute = FALSE;
        LoadStringW(g_hInstance, IDS_VOLUME_ALL, s_Sounds[0]->Name, _countof(s_Sounds[0]->Name));
        s_cSounds = 1;
    }
    s_NoCard = !CMixer().Get(s_Sounds[0]);
    s_Surround = s_NoCard ? -1 : Surround(-1);
    for (INT i = 1; i < s_cSounds; i++)
        s_Sounds[i]->Seen = FALSE;
    Sessions(NULL);
    for (INT i = s_cSounds - 1; i > 0; i--)
    {
        if (s_Sounds[i]->Seen)
            continue;
        delete s_Sounds[i];
        s_cSounds--;
        for (INT j = i; j < s_cSounds; j++)
            s_Sounds[j] = s_Sounds[j + 1];
    }
    s_Top = max(0, min(s_Top, s_cSounds - 1 - ROWS));
    if (s_Hot < HIT_SETTINGS && s_Hot >= s_cSounds)
        s_Hot = HIT_NONE;
}

/* TRUE if there is something new to draw */
static BOOL ReadLevels()
{
    BOOL changed = FALSE;
    for (INT i = 0; i < s_cSounds; i++)
    {
        CSound *sound = s_Sounds[i];
        INT level = 0;
        for (INT j = 0; j < sound->cMeters; j++)
        {
            float peak = 0;
            if (SUCCEEDED(sound->Meters[j]->GetPeakValue(&peak)))
                level = max(level, (INT)(max(0.0f, min(peak, 1.0f)) * 100 + 0.5f));
        }
        /* up at once, down slowly */
        level = max(level, sound->Level - 8);
        changed |= level != sound->Level;
        sound->Level = level;
    }
    return changed;
}

static void Change(INT row, INT percent, BOOL mute)
{
    if (row < 0 || row >= s_cSounds)
        return;
    CSound *sound = s_Sounds[row];
    sound->Volume = max(0, min(percent, 100));
    sound->Mute = mute;
    if (row)
        Sessions(sound);
    else
        CMixer().Set(sound);
    InvalidateRect(s_hwnd, NULL, FALSE);
}

/***** drawing *****/

static RECT RowRect(INT row)
{
    CCanvas &c = s_Canvas;
    INT x = c.S(MARGIN + PAD), y = c.S(MARGIN + CY_HEADER) + (row ? c.S(CY_ROW + 8 + (row - 1 - s_Top) * CY_ROW) : 0);
    RECT rc = { x, y, c.cx - x, y + c.S(CY_ROW - 4) };
    return rc;
}

static RECT SliderRect(INT row)
{
    CCanvas &c = s_Canvas;
    RECT rc = RowRect(row);
    rc.left += c.S(X_SLIDER);
    rc.right -= c.S(W_NUMBER + 8);
    rc.top += c.S(26);
    rc.bottom -= c.S(4);
    return rc;
}

static RECT ButtonRect(INT button)
{
    CCanvas &c = s_Canvas;
    INT middle = c.cx / 2, y = c.cy - c.S(MARGIN + CY_FOOT);
    RECT rc = { c.S(MARGIN + PAD), y, middle - c.S(4), y + c.S(28) };
    if (button == HIT_MIXER)
    {
        rc.left = middle + c.S(4);
        rc.right = c.cx - c.S(MARGIN + PAD);
    }
    return rc;
}

static RECT SwitchRect()
{
    CCanvas &c = s_Canvas;
    INT y = c.cy - c.S(MARGIN + CY_FOOT + CY_SWITCH);
    RECT rc = { c.S(MARGIN + PAD), y, c.cx - c.S(MARGIN + PAD), y + c.S(CY_SWITCH - 8) };
    return rc;
}

static void DrawSwitch()
{
    CCanvas &c = s_Canvas;
    WCHAR label[80];
    RECT rc = SwitchRect();
    BOOL hot = s_Hot == HIT_SURROUND, on = s_Surround > 0;
    if (s_Surround < 0)
        return;
    c.Plate(rc, c.S(9), hot ? c.Accent : c.Words, hot ? c.Accent : c.Words, hot ? 40 : 12, c.Accent, hot ? 150 : 0);
    LoadStringW(g_hInstance, IDS_VOLUME_SURROUND, label, _countof(label));
    RECT text = { rc.left + c.S(11), rc.top, rc.right - c.S(56), rc.bottom };
    c.Text(c.Font, c.Words, label, text, DT_END_ELLIPSIS);

    INT middle = (rc.top + rc.bottom) / 2;
    RECT track = { rc.right - c.S(46), middle - c.S(9), rc.right - c.S(10), middle + c.S(9) };
    c.Plate(track, c.S(9), on ? c.Accent : c.Words, on ? c.Accent : c.Words, on ? 256 : 50, 0, 0);
    INT left = on ? track.right - c.S(16) : track.left + c.S(2);
    RECT knob = { left, middle - c.S(7), left + c.S(14), middle + c.S(7) };
    c.Plate(knob, c.S(7), RGB(255, 255, 255), RGB(235, 235, 235), 256, c.Page, 120);
}

/* A speaker, with waves or crossed out */
static void Speaker(INT x, INT y, INT volume, BOOL mute, COLORREF cr)
{
    CCanvas &c = s_Canvas;
    float u = c.Dpi / 96.0f, w = 1.8f * u;
    float at[][4] = { { 4, 11, 8, 11 }, { 8, 11, 14, 5 }, { 14, 5, 14, 23 }, { 14, 23, 8, 17 }, { 8, 17, 4, 17 }, { 4, 17, 4, 11 } };
    for (INT i = 0; i < (INT)_countof(at); i++)
        c.Line(x + at[i][0] * u, y + at[i][1] * u, x + at[i][2] * u, y + at[i][3] * u, w, cr);
    if (mute || !volume)
    {
        c.Line(x + 18 * u, y + 10.5f * u, x + 25 * u, y + 17.5f * u, w, cr);
        c.Line(x + 25 * u, y + 10.5f * u, x + 18 * u, y + 17.5f * u, w, cr);
        return;
    }
    for (INT i = 0; i < 1 + (volume > 33) + (volume > 66); i++)
    {
        float far_ = 18 + i * 3.6f, high = 3 + i * 2.4f;
        c.Line(x + far_ * u, y + (14 - high) * u, x + (far_ + 1.4f) * u, y + 14 * u, w, cr);
        c.Line(x + (far_ + 1.4f) * u, y + 14 * u, x + far_ * u, y + (14 + high) * u, w, cr);
    }
}

static void Button(INT button, UINT text)
{
    CCanvas &c = s_Canvas;
    WCHAR label[64];
    RECT rc = ButtonRect(button);
    BOOL hot = s_Hot == button;
    LoadStringW(g_hInstance, text, label, _countof(label));
    c.Plate(rc, c.S(8), c.Words, c.Words, hot ? 60 : 20, c.Sub, hot ? 220 : 90);
    c.Text(c.Small, c.Words, label, rc, DT_CENTER);
}

static void DrawRow(INT row)
{
    CCanvas &c = s_Canvas;
    CSound *sound = s_Sounds[row];
    RECT rc = RowRect(row);
    BOOL quiet = sound->Mute || !sound->Volume;
    if (row == s_Hot)
        c.Plate(rc, c.S(9), c.Accent, c.Accent, 40, c.Accent, 150);
    else
        c.Plate(rc, c.S(9), c.Words, c.Words, row ? 12 : 22, 0, 0);

    INT size = c.S(28), y = (rc.top + rc.bottom - size) / 2;
    if (sound->Icon.cx)
    {
        c.Picture(sound->Icon, rc.left + c.S(11), y);
        if (quiet)
        {
            /* a small sign on the picture */
            float u = c.Dpi / 96.0f, x1 = rc.left + 31 * u, y1 = y + 20 * u;
            RECT sign = { (INT)(x1 - 3 * u), (INT)(y1 - 3 * u), (INT)(x1 + 11 * u), (INT)(y1 + 11 * u) };
            c.Plate(sign, c.S(7), RGB(207, 47, 116), RGB(156, 14, 76), 256, 0, 0);
            c.Line(x1 + 1.5f * u, y1 + 1.5f * u, x1 + 6.5f * u, y1 + 6.5f * u, 1.6f * u, RGB(255, 255, 255));
            c.Line(x1 + 6.5f * u, y1 + 1.5f * u, x1 + 1.5f * u, y1 + 6.5f * u, 1.6f * u, RGB(255, 255, 255));
        }
    }
    else
    {
        Speaker(rc.left + c.S(10), y, sound->Volume, sound->Mute, quiet ? c.Sub : c.Accent);
    }

    RECT rcName = { rc.left + c.S(X_SLIDER), rc.top + c.S(5), rc.right - c.S(10), rc.top + c.S(25) };
    c.Text(c.Bold, c.Words, sound->Name, rcName, DT_END_ELLIPSIS);

    WCHAR number[32];
    RECT rcNumber = { rc.right - c.S(W_NUMBER + 10), rc.top + c.S(24), rc.right - c.S(10), rc.bottom - c.S(3) };
    if (sound->Mute)
        LoadStringW(g_hInstance, IDS_VOLUME_MUTED, number, _countof(number));
    else
        StringCchPrintfW(number, _countof(number), L"%d", sound->Volume);
    c.Text(c.Small, c.Sub, number, rcNumber, DT_RIGHT);

    RECT s = SliderRect(row);
    INT middle = (s.top + s.bottom) / 2, knob = s.left + MulDiv(s.right - s.left, sound->Volume, 100);
    RECT track = { s.left, middle - c.S(2), s.right, middle + c.S(2) };
    c.Plate(track, c.S(2), c.Words, c.Words, 50, 0, 0);
    track.right = knob;
    COLORREF cr = quiet ? c.Sub : c.Accent;
    BOOL level = sound->Level && !quiet;
    if (track.right > track.left + c.S(4))
        c.Plate(track, c.S(2), cr, cr, level ? 110 : 256, 0, 0);
    if (level)
    {
        /* The engine measures a program after its slider, but the whole PC before the sound card's */
        track.right = row ? min((LONG)knob, s.left + MulDiv(s.right - s.left, sound->Level, 100))
                          : s.left + MulDiv(knob - s.left, sound->Level, 100);
        if (track.right > track.left + c.S(4))
            c.Plate(track, c.S(2), Mix(cr, RGB(255, 255, 255), 90), Mix(cr, RGB(255, 255, 255), 90), 256, 0, 0);
    }
    RECT rcKnob = { knob - c.S(7), middle - c.S(7), knob + c.S(7), middle + c.S(7) };
    c.Plate(rcKnob, c.S(7), Mix(cr, RGB(255, 255, 255), 110), cr, 256, c.Page, 160);
}

static void Draw()
{
    CCanvas &c = s_Canvas;
    WCHAR text[256];
    c.Clear();
    RECT title = { c.S(MARGIN + PAD + 2), c.S(MARGIN), c.cx - c.S(MARGIN + PAD), c.S(MARGIN + CY_HEADER) };
    LoadStringW(g_hInstance, IDS_VOLUME_TITLE, text, _countof(text));
    c.Text(c.Bold, c.Words, text, title);

    if (s_NoCard)
    {
        RECT rc = RowRect(0);
        rc.left += c.S(10);
        rc.right -= c.S(10);
        LoadStringW(g_hInstance, IDS_VOLUME_NOCARD, text, _countof(text));
        c.Text(c.Font, c.Sub, text, rc, DT_WORDBREAK);
    }
    else
        DrawRow(0);
    for (INT i = 1 + s_Top; i < s_cSounds && i < 1 + s_Top + ROWS; i++)
        DrawRow(i);
    if (s_cSounds < 2)
    {
        RECT rc = RowRect(1);
        rc.left += c.S(10);
        rc.right -= c.S(10);
        LoadStringW(g_hInstance, IDS_VOLUME_EMPTY, text, _countof(text));
        c.Text(c.Font, c.Sub, text, rc, DT_WORDBREAK);
    }
    if (s_cSounds - 1 > ROWS)
    {
        /* where in the list this is */
        INT top = RowRect(1 + s_Top).top, height = c.S(ROWS * CY_ROW - 4), size = height * ROWS / (s_cSounds - 1);
        INT at = top + (height - size) * s_Top / (s_cSounds - 1 - ROWS);
        RECT bar = { c.cx - c.S(MARGIN + 8), at, c.cx - c.S(MARGIN + 4), at + size };
        c.Plate(bar, c.S(2), c.Sub, c.Sub, 150, 0, 0);
    }
    DrawSwitch();
    Button(HIT_SETTINGS, IDS_VOLUME_SETTINGS);
    Button(HIT_MIXER, IDS_VOLUME_MIXER);
}

/***** the window *****/

static void Hide()
{
    if (s_Drag != HIT_NONE)
    {
        s_Drag = HIT_NONE;
        ReleaseCapture();
    }
    KillTimer(s_hwnd, TIMER_READ);
    KillTimer(s_hwnd, TIMER_LEVEL);
    ShowWindow(s_hwnd, SW_HIDE);
    s_HiddenAt = GetTickCount();
    s_Canvas.Free();
    while (s_cSounds)
        delete s_Sounds[--s_cSounds];
}

static INT HitTest(LPARAM lParam, INT *part)
{
    POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
    *part = PART_NONE;
    for (INT button = HIT_SETTINGS; button <= HIT_MIXER; button++)
    {
        RECT rc = ButtonRect(button);
        if (PtInRect(&rc, pt))
            return button;
    }
    RECT rcSwitch = SwitchRect();
    if (s_Surround >= 0 && PtInRect(&rcSwitch, pt))
        return HIT_SURROUND;
    for (INT i = s_NoCard ? 1 : 0; i < s_cSounds && i < 1 + s_Top + ROWS; i++)
    {
        RECT rc = RowRect(i);
        if ((i && i < 1 + s_Top) || !PtInRect(&rc, pt))
            continue;
        RECT slider = SliderRect(i);
        if (pt.x < rc.left + s_Canvas.S(X_SLIDER - 8))
            *part = PART_PICTURE;
        else if (pt.y >= slider.top - s_Canvas.S(2) && pt.x <= slider.right + s_Canvas.S(8))
            *part = PART_SLIDER;
        return i;
    }
    return HIT_NONE;
}

static void DragTo(INT x)
{
    RECT rc = SliderRect(s_Drag);
    INT percent = max(0, min(MulDiv(x - rc.left, 100, rc.right - rc.left), 100));
    if (percent != s_Sounds[s_Drag]->Volume || s_Sounds[s_Drag]->Mute)
        Change(s_Drag, percent, FALSE);
}

static void Press(INT button)
{
    Hide();
    if (button == HIT_SETTINGS)
        ShellExecuteW(NULL, NULL, L"rundll32.exe", L"shell32.dll,Control_RunDLL mmsys.cpl", NULL, SW_SHOWNORMAL);
    else
        ShellExecuteW(NULL, NULL, L"sndvol32.exe", NULL, NULL, SW_SHOWNORMAL);
}

static void Key(WPARAM key)
{
    INT first = s_NoCard ? 1 : 0, row = s_Hot >= first && s_Hot < s_cSounds ? s_Hot : first;
    if (key == VK_ESCAPE)
    {
        Hide();
        return;
    }
    if (key == 'S' && s_Surround >= 0)
    {
        s_Surround = Surround(!s_Surround);
        InvalidateRect(s_hwnd, NULL, FALSE);
        return;
    }
    if (row >= s_cSounds)
        return;
    CSound *sound = s_Sounds[row];
    if (key == VK_LEFT || key == VK_RIGHT)
        Change(row, sound->Volume + (key == VK_LEFT ? -5 : 5), FALSE);
    else if (key == 'M' || key == VK_SPACE)
        Change(row, sound->Volume, !sound->Mute);
    else if (key == VK_UP || key == VK_DOWN)
    {
        if (s_Hot >= first && s_Hot < s_cSounds)
            row = max(first, min(row + (key == VK_UP ? -1 : 1), s_cSounds - 1));
        if (row && row < 1 + s_Top)
            s_Top = row - 1;
        if (row > s_Top + ROWS)
            s_Top = row - ROWS;
    }
    else
        return;
    s_Hot = row;
    InvalidateRect(s_hwnd, NULL, FALSE);
}

static LRESULT CALLBACK VolumeProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    INT part;
    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (s_Canvas.hdc)
            {
                Draw();
                s_Canvas.Show(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE && IsWindowVisible(hwnd))
                Hide();
            return 0;

        case WM_TIMER:
            if (wParam == TIMER_LEVEL && ReadLevels())
                InvalidateRect(hwnd, NULL, FALSE);
            if (wParam == TIMER_READ && s_Drag == HIT_NONE)
            {
                ReadAll();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;

        case WM_KEYDOWN:
            Key(wParam);
            return 0;

        case WM_LBUTTONDOWN:
        {
            INT hit = HitTest(lParam, &part);
            if (hit < 0 || hit >= s_cSounds)
                return 0;
            if (part == PART_PICTURE)
                Change(hit, s_Sounds[hit]->Volume, !s_Sounds[hit]->Mute);
            else if (part == PART_SLIDER)
            {
                s_Drag = hit;
                SetCapture(hwnd);
                DragTo(GET_X_LPARAM(lParam));
            }
            return 0;
        }

        case WM_MOUSEMOVE:
            if (s_Drag != HIT_NONE)
                DragTo(GET_X_LPARAM(lParam));
            else
            {
                INT hit = HitTest(lParam, &part);
                if (hit != s_Hot && hit != HIT_NONE)
                {
                    s_Hot = hit;
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;

        case WM_LBUTTONUP:
            if (s_Drag != HIT_NONE)
            {
                INT row = s_Drag;
                s_Drag = HIT_NONE;
                ReleaseCapture();
                if (!row)
                    MessageBeep(MB_OK);         /* so you hear how loud that is */
            }
            else
            {
                INT hit = HitTest(lParam, &part);
                if (hit == HIT_SURROUND)
                {
                    s_Surround = Surround(!s_Surround);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
                else if (hit >= HIT_SETTINGS)
                    Press(hit);
            }
            return 0;

        case WM_CAPTURECHANGED:
            s_Drag = HIT_NONE;
            return 0;

        case WM_MOUSEWHEEL:
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            INT hit = HitTest(MAKELPARAM(pt.x, pt.y), &part);
            if (hit >= 0 && hit < s_cSounds && s_Drag == HIT_NONE)
                Change(hit, s_Sounds[hit]->Volume + GET_WHEEL_DELTA_WPARAM(wParam) * 4 / WHEEL_DELTA, FALSE);
            return 0;
        }

        case WM_CLOSE:
            Hide();
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void Volume_Init()
{
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = VolumeProc;
    wc.hInstance = g_hInstance;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawKitVolume";
    RegisterClassExW(&wc);
    WCHAR title[64];
    LoadStringW(g_hInstance, IDS_VOLUME_TITLE, title, _countof(title));
    s_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, title, WS_POPUP, 0, 0, 10, 10, NULL, NULL,
                             g_hInstance, NULL);
}

void Volume_Toggle()
{
    if (IsWindowVisible(s_hwnd))
    {
        Hide();
        return;
    }
    /* the click on the speaker that closed it, because the taskbar became the active window */
    if (GetTickCount() - s_HiddenAt < 400)
        return;

    /* in the corner nearest to the mouse, which is where the speaker is */
    POINT pt;
    MONITORINFO mi = { sizeof(mi) };
    GetCursorPos(&pt);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    CCanvas &c = s_Canvas;
    c.ReadColors();
    s_Top = 0;
    s_Hot = HIT_NONE;
    ReadAll();
    INT cx = c.S(CX_PANEL + 2 * MARGIN), cy = c.S(2 * MARGIN + CY_HEADER + 8 + (1 + ROWS) * CY_ROW + CY_SWITCH + CY_FOOT);
    INT x = max(mi.rcWork.left, min(pt.x - cx / 2, mi.rcWork.right - cx));
    INT y = max(mi.rcWork.top, min(pt.y - cy / 2, mi.rcWork.bottom - cy));
    if (!c.Glass(x, y, cx, cy, c.S(MARGIN)))
        return;
    SetWindowPos(s_hwnd, HWND_TOPMOST, x, y, cx, cy, SWP_SHOWWINDOW);
    SetForegroundWindow(s_hwnd);
    SetFocus(s_hwnd);
    SetTimer(s_hwnd, TIMER_READ, 700, NULL);
    SetTimer(s_hwnd, TIMER_LEVEL, 50, NULL);
}
