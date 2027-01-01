/*
 * PROJECT:     PawOS voices for speaking programs
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later), as eSpeak NG
 * PURPOSE:     A SAPI 5 voice (ISpTTSEngine) that speaks with eSpeak NG
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * It uses the same voices as Read Aloud (system32\speech\espeak-ng-data). Which language
 * a voice speaks stands in its registry key, value "EspeakVoice" (see pawvoice.rgs).
 */

#define COBJMACROS
#define CONST_VTABLE
#include <stdarg.h>
#include <windef.h>
#include <winbase.h>
#include <winnls.h>
#include <initguid.h>
#include <objbase.h>
#include <sapiddk.h>
#include <sperror.h>
#include <strsafe.h>
#include <math.h>

#include <espeak-ng/speak_lib.h>

DEFINE_GUID(CLSID_PawVoice, 0x5b7d5ed2, 0x3c1f, 0x4c0c, 0x9f, 0x6e, 0x7a, 0x41, 0xd2, 0x0b, 0x63, 0x18);
DEFINE_GUID(SPDFID_WaveFormatEx, 0xc31adbae, 0x527f, 0x4ff5, 0xa2, 0x30, 0xf6, 0x2b, 0xb6, 0x1f, 0xf7, 0x0c);

typedef struct
{
    ISpTTSEngine ISpTTSEngine_iface;
    ISpObjectWithToken ISpObjectWithToken_iface;
    LONG Ref;
    ISpObjectToken *Token;
    char Voice[40];         /* eSpeak NG's name, empty = the desktop's language */
} PAWVOICE;

/* eSpeak NG can only do one thing at a time in a program. s_Lock guards all of this. */
static CRITICAL_SECTION s_Lock;
static INT s_Rate;          /* samples per second, 0 = not started yet */
static ISpTTSEngineSite *s_Site;
static HRESULT s_Result;
static INT s_Volume;        /* 0 to 100 * 100 */

static LONG s_Objects;
static HINSTANCE s_hInstance;

/* Called by eSpeak NG with a piece of sound. Not 0 stops it. */
static int
VoiceCallback(short *Wave, int Samples, espeak_EVENT *Events)
{
    short Buffer[1024];
    USHORT Volume;
    INT i, Count;

    UNREFERENCED_PARAMETER(Events);

    if (!s_Site || FAILED(s_Result))
        return 1;
    if (ISpTTSEngineSite_GetActions(s_Site) & SPVES_ABORT)
    {
        s_Result = S_FALSE;
        return 1;
    }
    if (!Wave)
        return 0;

    for (; Samples > 0; Samples -= Count, Wave += Count)
    {
        Count = min(Samples, (INT)ARRAYSIZE(Buffer));
        if (FAILED(ISpTTSEngineSite_GetVolume(s_Site, &Volume)))
            Volume = 100;
        for (i = 0; i < Count; i++)
            Buffer[i] = (short)(Wave[i] * (s_Volume * Volume / 100) / 100);

        s_Result = ISpTTSEngineSite_Write(s_Site, Buffer, Count * sizeof(short), NULL);
        if (FAILED(s_Result))
            return 1;
    }
    return 0;
}

static BOOL
HasVoices(PCWSTR Folder)
{
    WCHAR Path[MAX_PATH];

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\espeak-ng-data\\phondata", Folder);
    return GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL
StartEspeak(VOID)
{
    WCHAR Windows[MAX_PATH], Path[MAX_PATH];
    char PathA[MAX_PATH];

    if (s_Rate > 0)
        return TRUE;

    /* 32-bit programs find the real system32 under the name Sysnative */
    GetSystemWindowsDirectoryW(Windows, ARRAYSIZE(Windows));
    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\Sysnative\\speech", Windows);
    if (!HasVoices(Path))
        StringCchPrintfW(Path, ARRAYSIZE(Path), L"%s\\system32\\speech", Windows);
    WideCharToMultiByte(CP_ACP, 0, Path, -1, PathA, sizeof(PathA), NULL, NULL);

    s_Rate = espeak_Initialize(AUDIO_OUTPUT_SYNCHRONOUS, 100, PathA, espeakINITIALIZE_DONT_EXIT);
    if (s_Rate <= 0)
        return FALSE;
    espeak_SetSynthCallback(VoiceCallback);
    return TRUE;
}

static VOID
ChooseVoice(PCSTR Voice, LANGID Language)
{
    WCHAR Lang[16], Country[16];
    LCID Locale = MAKELCID(Language ? Language : GetUserDefaultUILanguage(), SORT_DEFAULT);
    char Name[40];

    if (Voice[0] && !Language && espeak_SetVoiceByName(Voice) == EE_OK)
        return;

    if (GetLocaleInfoW(Locale, LOCALE_SISO639LANGNAME, Lang, ARRAYSIZE(Lang)) &&
        GetLocaleInfoW(Locale, LOCALE_SISO3166CTRYNAME, Country, ARRAYSIZE(Country)))
    {
        StringCchPrintfA(Name, ARRAYSIZE(Name), "%S-%S", Lang, Country);
        _strlwr(Name);
        if (espeak_SetVoiceByName(Name) == EE_OK)
            return;
        StringCchPrintfA(Name, ARRAYSIZE(Name), "%S", Lang);
        if (espeak_SetVoiceByName(Name) == EE_OK)
            return;
    }
    if (!Voice[0] || espeak_SetVoiceByName(Voice) != EE_OK)
        espeak_SetVoiceByName("en-us");
}

static VOID
SpeakText(PCWSTR Text, ULONG Length, BOOL Spell)
{
    PWSTR Copy;
    PSTR Utf8;
    INT i, n = 0, cb;

    Copy = HeapAlloc(GetProcessHeap(), 0, (Length * 3 + 1) * sizeof(WCHAR));
    if (!Copy)
    {
        s_Result = E_OUTOFMEMORY;
        return;
    }
    for (i = 0; i < (INT)Length && Text[i]; i++)
    {
        Copy[n++] = Text[i];
        if (Spell && !IS_HIGH_SURROGATE(Text[i]))
        {
            Copy[n++] = L',';
            Copy[n++] = L' ';
        }
    }
    Copy[n] = UNICODE_NULL;

    cb = WideCharToMultiByte(CP_UTF8, 0, Copy, -1, NULL, 0, NULL, NULL);
    Utf8 = HeapAlloc(GetProcessHeap(), 0, cb);
    if (Utf8)
    {
        WideCharToMultiByte(CP_UTF8, 0, Copy, -1, Utf8, cb, NULL, NULL);
        espeak_Synth(Utf8, cb, 0, POS_CHARACTER, 0, espeakCHARS_UTF8, NULL, NULL);
        HeapFree(GetProcessHeap(), 0, Utf8);
    }
    else
    {
        s_Result = E_OUTOFMEMORY;
    }
    HeapFree(GetProcessHeap(), 0, Copy);
}

static VOID
SpeakSilence(ULONG Milliseconds)
{
    static const short Nothing[1024];
    ULONGLONG Samples = (ULONGLONG)Milliseconds * s_Rate / 1000;
    ULONG Count;

    for (; Samples && SUCCEEDED(s_Result); Samples -= Count)
    {
        if (ISpTTSEngineSite_GetActions(s_Site) & SPVES_ABORT)
            break;
        Count = (ULONG)min(Samples, ARRAYSIZE(Nothing));
        s_Result = ISpTTSEngineSite_Write(s_Site, Nothing, Count * sizeof(short), NULL);
    }
}

/* ISpTTSEngine */

static PAWVOICE *
FromEngine(ISpTTSEngine *iface)
{
    return CONTAINING_RECORD(iface, PAWVOICE, ISpTTSEngine_iface);
}

static HRESULT WINAPI
Engine_QueryInterface(ISpTTSEngine *iface, REFIID riid, void **ppv)
{
    PAWVOICE *This = FromEngine(iface);

    if (!ppv)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ISpTTSEngine))
    {
        *ppv = &This->ISpTTSEngine_iface;
    }
    else if (IsEqualIID(riid, &IID_ISpObjectWithToken))
    {
        *ppv = &This->ISpObjectWithToken_iface;
    }
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    ISpTTSEngine_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI
Engine_AddRef(ISpTTSEngine *iface)
{
    return InterlockedIncrement(&FromEngine(iface)->Ref);
}

static ULONG WINAPI
Engine_Release(ISpTTSEngine *iface)
{
    PAWVOICE *This = FromEngine(iface);
    ULONG Ref = InterlockedDecrement(&This->Ref);

    if (!Ref)
    {
        if (This->Token)
            ISpObjectToken_Release(This->Token);
        HeapFree(GetProcessHeap(), 0, This);
        InterlockedDecrement(&s_Objects);
    }
    return Ref;
}

static HRESULT WINAPI
Engine_Speak(ISpTTSEngine *iface, DWORD Flags, REFGUID Format, const WAVEFORMATEX *Wave,
             const SPVTEXTFRAG *Part, ISpTTSEngineSite *Site)
{
    PAWVOICE *This = FromEngine(iface);
    HRESULT hr;
    LONG Rate;

    UNREFERENCED_PARAMETER(Format);
    UNREFERENCED_PARAMETER(Wave);

    if (!Site || !Part)
        return E_INVALIDARG;

    EnterCriticalSection(&s_Lock);
    if (!StartEspeak())
    {
        LeaveCriticalSection(&s_Lock);
        return SPERR_NOT_FOUND;
    }

    s_Site = Site;
    s_Result = S_OK;
    espeak_SetParameter(espeakPUNCTUATION, (Flags & SPF_NLP_SPEAK_PUNC) ? espeakPUNCT_ALL : espeakPUNCT_NONE, 0);

    for (; Part && s_Result == S_OK && !(ISpTTSEngineSite_GetActions(Site) & SPVES_ABORT); Part = Part->pNext)
    {
        /* 10 steps are three times as fast */
        if (FAILED(ISpTTSEngineSite_GetRate(Site, &Rate)))
            Rate = 0;
        Rate = max(-10, min(10, Rate + Part->State.RateAdj));
        espeak_SetParameter(espeakRATE, (int)(170 * pow(3.0, Rate / 10.0)), 0);
        espeak_SetParameter(espeakPITCH, max(0, min(99, 50 + Part->State.PitchAdj.MiddleAdj * 4)), 0);
        s_Volume = min(Part->State.Volume, 100);

        switch (Part->State.eAction)
        {
            case SPVA_Speak:
            case SPVA_SpellOut:
            case SPVA_Pronounce: /* The text itself, until sounds can be given too */
                ChooseVoice(This->Voice, Part->State.LangID);
                SpeakText(Part->pTextStart, Part->ulTextLen, Part->State.eAction == SPVA_SpellOut);
                break;

            case SPVA_Silence:
                SpeakSilence(Part->State.SilenceMSecs);
                break;

            default:
                break;
        }
    }

    hr = FAILED(s_Result) ? s_Result : S_OK;
    s_Site = NULL;
    LeaveCriticalSection(&s_Lock);
    return hr;
}

static HRESULT WINAPI
Engine_GetOutputFormat(ISpTTSEngine *iface, const GUID *Wanted, const WAVEFORMATEX *WantedWave,
                       GUID *Format, WAVEFORMATEX **ppWave)
{
    WAVEFORMATEX *Wave;
    INT Rate;

    UNREFERENCED_PARAMETER(iface);
    UNREFERENCED_PARAMETER(Wanted);
    UNREFERENCED_PARAMETER(WantedWave);

    if (!Format || !ppWave)
        return E_POINTER;

    EnterCriticalSection(&s_Lock);
    Rate = StartEspeak() ? s_Rate : 0;
    LeaveCriticalSection(&s_Lock);
    if (!Rate)
        return SPERR_NOT_FOUND;

    Wave = CoTaskMemAlloc(sizeof(*Wave));
    if (!Wave)
        return E_OUTOFMEMORY;
    Wave->wFormatTag = WAVE_FORMAT_PCM;
    Wave->nChannels = 1;
    Wave->nSamplesPerSec = Rate;
    Wave->nAvgBytesPerSec = Rate * sizeof(short);
    Wave->nBlockAlign = sizeof(short);
    Wave->wBitsPerSample = 16;
    Wave->cbSize = 0;

    *Format = SPDFID_WaveFormatEx;
    *ppWave = Wave;
    return S_OK;
}

static const ISpTTSEngineVtbl s_EngineVtbl =
{
    Engine_QueryInterface,
    Engine_AddRef,
    Engine_Release,
    Engine_Speak,
    Engine_GetOutputFormat
};

/* ISpObjectWithToken */

static PAWVOICE *
FromToken(ISpObjectWithToken *iface)
{
    return CONTAINING_RECORD(iface, PAWVOICE, ISpObjectWithToken_iface);
}

static HRESULT WINAPI
Token_QueryInterface(ISpObjectWithToken *iface, REFIID riid, void **ppv)
{
    return Engine_QueryInterface(&FromToken(iface)->ISpTTSEngine_iface, riid, ppv);
}

static ULONG WINAPI
Token_AddRef(ISpObjectWithToken *iface)
{
    return Engine_AddRef(&FromToken(iface)->ISpTTSEngine_iface);
}

static ULONG WINAPI
Token_Release(ISpObjectWithToken *iface)
{
    return Engine_Release(&FromToken(iface)->ISpTTSEngine_iface);
}

static HRESULT WINAPI
Token_SetObjectToken(ISpObjectWithToken *iface, ISpObjectToken *Token)
{
    PAWVOICE *This = FromToken(iface);
    PWSTR Voice;

    if (!Token)
        return E_INVALIDARG;
    if (This->Token)
        return SPERR_ALREADY_INITIALIZED;

    ISpObjectToken_AddRef(Token);
    This->Token = Token;
    if (SUCCEEDED(ISpObjectToken_GetStringValue(Token, L"EspeakVoice", &Voice)))
    {
        StringCchPrintfA(This->Voice, ARRAYSIZE(This->Voice), "%S", Voice);
        CoTaskMemFree(Voice);
    }
    return S_OK;
}

static HRESULT WINAPI
Token_GetObjectToken(ISpObjectWithToken *iface, ISpObjectToken **pToken)
{
    PAWVOICE *This = FromToken(iface);

    if (!pToken)
        return E_POINTER;
    *pToken = This->Token;
    if (!This->Token)
        return S_FALSE;
    ISpObjectToken_AddRef(This->Token);
    return S_OK;
}

static const ISpObjectWithTokenVtbl s_TokenVtbl =
{
    Token_QueryInterface,
    Token_AddRef,
    Token_Release,
    Token_SetObjectToken,
    Token_GetObjectToken
};

/* IClassFactory */

static HRESULT WINAPI
Factory_QueryInterface(IClassFactory *iface, REFIID riid, void **ppv)
{
    if (!ppv)
        return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI
Factory_AddRef(IClassFactory *iface)
{
    UNREFERENCED_PARAMETER(iface);
    return 2;
}

static ULONG WINAPI
Factory_Release(IClassFactory *iface)
{
    UNREFERENCED_PARAMETER(iface);
    return 1;
}

static HRESULT WINAPI
Factory_CreateInstance(IClassFactory *iface, IUnknown *Outer, REFIID riid, void **ppv)
{
    PAWVOICE *This;
    HRESULT hr;

    UNREFERENCED_PARAMETER(iface);

    *ppv = NULL;
    if (Outer)
        return CLASS_E_NOAGGREGATION;
    This = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*This));
    if (!This)
        return E_OUTOFMEMORY;

    InterlockedIncrement(&s_Objects);
    This->ISpTTSEngine_iface.lpVtbl = &s_EngineVtbl;
    This->ISpObjectWithToken_iface.lpVtbl = &s_TokenVtbl;
    This->Ref = 1;
    hr = Engine_QueryInterface(&This->ISpTTSEngine_iface, riid, ppv);
    Engine_Release(&This->ISpTTSEngine_iface);
    return hr;
}

static HRESULT WINAPI
Factory_LockServer(IClassFactory *iface, BOOL Lock)
{
    UNREFERENCED_PARAMETER(iface);
    if (Lock)
        InterlockedIncrement(&s_Objects);
    else
        InterlockedDecrement(&s_Objects);
    return S_OK;
}

static const IClassFactoryVtbl s_FactoryVtbl =
{
    Factory_QueryInterface,
    Factory_AddRef,
    Factory_Release,
    Factory_CreateInstance,
    Factory_LockServer
};
static IClassFactory s_Factory = { &s_FactoryVtbl };

HRESULT WINAPI
DllGetClassObject(REFCLSID rclsid, REFIID riid, void **ppv)
{
    if (!IsEqualCLSID(rclsid, &CLSID_PawVoice))
        return CLASS_E_CLASSNOTAVAILABLE;
    return Factory_QueryInterface(&s_Factory, riid, ppv);
}

HRESULT WINAPI
DllCanUnloadNow(VOID)
{
    return s_Objects ? S_FALSE : S_OK;
}

BOOL WINAPI
DllMain(HINSTANCE hInstance, DWORD Reason, PVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        s_hInstance = hInstance;
        DisableThreadLibraryCalls(hInstance);
        InitializeCriticalSection(&s_Lock);
    }
    else if (Reason == DLL_PROCESS_DETACH && !Reserved)
    {
        if (s_Rate > 0)
            espeak_Terminate();
        DeleteCriticalSection(&s_Lock);
    }
    return TRUE;
}
