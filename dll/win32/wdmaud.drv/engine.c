/*
 * PROJECT:     PawOS Audio Subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     waveOut and waveIn through the audio engine (mmdevapi)
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * The device itself plays one stream at a time, so programs that use the old
 * wave functions get a stream of the audio engine, next to everyone else's.
 * Only the engine (audiosrv) opens the device. When there's no engine, the
 * device is opened directly, as before.
 */

#include "wdmaud.h"

#include <wingdi.h>
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>

#define COBJMACROS
#include <objbase.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

#define NDEBUG
#include <debug.h>

#define STREAM_TIME         600000      /* 60 ms, in 100 ns */
#define BUFFERS_AT_ONCE     64

typedef struct _ENGINE_BUFFER
{
    LIST_ENTRY Entry;
    PSOUND_OVERLAPPED Overlap;
    LPOVERLAPPED_COMPLETION_ROUTINE Completion;
    PUCHAR Data;
    ULONG Length;
    ULONG Done;
    ULONG64 EndFrame;           /* Playing: finished when the engine took this many */
} ENGINE_BUFFER, *PENGINE_BUFFER;

typedef struct _ENGINE_WAVE
{
    LIST_ENTRY Entry;           /* In EngineWaves */
    CRITICAL_SECTION Lock;
    HANDLE Thread, Wake, StreamEvent, Acknowledge;
    HANDLE SoundThread;         /* The one that commits, and gets the completions */
    WAVEFORMATEX *Format;
    BOOL Recording;
    HRESULT Status;
    volatile BOOL Running, Reset, Close;
    LIST_ENTRY Buffers;
    IAudioClient *Client;
    IAudioClock *Clock;
} ENGINE_WAVE, *PENGINE_WAVE;

static CRITICAL_SECTION EngineWavesLock;
static LIST_ENTRY EngineWaves;
static BOOL UseEngine;

VOID
InitEngineWaves(VOID)
{
    WCHAR Path[MAX_PATH], *Name;

    InitializeCriticalSection(&EngineWavesLock);
    InitializeListHead(&EngineWaves);

    /* The engine must not become its own client */
    if (GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path)) < RTL_NUMBER_OF(Path))
    {
        Name = wcsrchr(Path, L'\\');
        UseEngine = _wcsicmp(Name ? Name + 1 : Path, L"audiosrv.exe") != 0;
    }
}

/* The stream of an instance, or NULL when it uses the device directly */
static PENGINE_WAVE
GetEngineWave(PSOUND_DEVICE_INSTANCE Instance)
{
    PENGINE_WAVE Wave = NULL;
    PLIST_ENTRY Entry;

    if (!UseEngine || !Instance || !Instance->Handle)
        return NULL;

    EnterCriticalSection(&EngineWavesLock);
    for (Entry = EngineWaves.Flink; Entry != &EngineWaves; Entry = Entry->Flink)
    {
        if (CONTAINING_RECORD(Entry, ENGINE_WAVE, Entry) == Instance->Handle)
        {
            Wave = Instance->Handle;
            break;
        }
    }
    LeaveCriticalSection(&EngineWavesLock);
    return Wave;
}

/* Runs in the sound thread */
static VOID CALLBACK
BufferDoneApc(ULONG_PTR Parameter)
{
    PENGINE_BUFFER Buffer = (PENGINE_BUFFER)Parameter;

    Buffer->Completion(ERROR_SUCCESS, Buffer->Done, &Buffer->Overlap->Standard);
    HeapFree(GetProcessHeap(), 0, Buffer);
}

/* Called with the lock held */
static VOID
FinishBuffer(PENGINE_WAVE Wave, PENGINE_BUFFER Buffer)
{
    RemoveEntryList(&Buffer->Entry);
    if (!QueueUserAPC(BufferDoneApc, Wave->SoundThread, (ULONG_PTR)Buffer))
        DPRINT1("The sound thread is gone (%lu)\n", GetLastError());
}

static HRESULT
OpenEngineStream(PENGINE_WAVE Wave)
{
    typedef HRESULT (WINAPI *PFN_GET_CLASS_OBJECT)(REFCLSID, REFIID, PVOID *);
    PFN_GET_CLASS_OBJECT GetClassObject;
    IMMDeviceEnumerator *Enumerator = NULL;
    IClassFactory *Factory = NULL;
    IMMDevice *Device = NULL;
    HMODULE Module;
    HRESULT Result;

    /* Directly, so it doesn't depend on how the program uses COM. Never freed. */
    Module = LoadLibraryW(L"mmdevapi.dll");
    GetClassObject = Module ? (PFN_GET_CLASS_OBJECT)GetProcAddress(Module, "DllGetClassObject") : NULL;
    if (!GetClassObject)
        return E_FAIL;

    Result = GetClassObject(&CLSID_MMDeviceEnumerator, &IID_IClassFactory, (PVOID *)&Factory);
    if (SUCCEEDED(Result))
        Result = IClassFactory_CreateInstance(Factory, NULL, &IID_IMMDeviceEnumerator, (PVOID *)&Enumerator);
    if (SUCCEEDED(Result))
        Result = IMMDeviceEnumerator_GetDefaultAudioEndpoint(Enumerator, Wave->Recording ? eCapture : eRender,
                                                             eMultimedia, &Device);
    if (SUCCEEDED(Result))
        Result = IMMDevice_Activate(Device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (PVOID *)&Wave->Client);
    if (SUCCEEDED(Result))
        Result = IAudioClient_Initialize(Wave->Client, AUDCLNT_SHAREMODE_SHARED,
                                         AUDCLNT_STREAMFLAGS_EVENTCALLBACK, STREAM_TIME, 0, Wave->Format, NULL);
    if (SUCCEEDED(Result))
        Result = IAudioClient_SetEventHandle(Wave->Client, Wave->StreamEvent);
    if (SUCCEEDED(Result))
        Result = IAudioClient_GetService(Wave->Client, &IID_IAudioClock, (PVOID *)&Wave->Clock);

    if (Device)
        IMMDevice_Release(Device);
    if (Enumerator)
        IMMDeviceEnumerator_Release(Enumerator);
    if (Factory)
        IClassFactory_Release(Factory);
    return Result;
}

/* Gives the stream what it has room for, and finishes what the engine took */
static VOID
PlayBuffers(PENGINE_WAVE Wave, IAudioRenderClient *Render, ULONG BufferFrames, ULONG64 *Written)
{
    ULONG Align = Wave->Format->nBlockAlign, Room;
    UINT32 Padding, Frames;
    PENGINE_BUFFER Buffer;
    PLIST_ENTRY Entry;
    ULONG64 Taken;
    PUCHAR Data;

    if (FAILED(IAudioClient_GetCurrentPadding(Wave->Client, &Padding)))
        return;
    Taken = *Written - min(Padding, *Written);
    Room = BufferFrames - min(Padding, BufferFrames);

    EnterCriticalSection(&Wave->Lock);
    Entry = Wave->Buffers.Flink;
    while (Entry != &Wave->Buffers)
    {
        Buffer = CONTAINING_RECORD(Entry, ENGINE_BUFFER, Entry);
        Entry = Entry->Flink;

        Frames = min((Buffer->Length - Buffer->Done) / Align, Room);
        if (Frames && SUCCEEDED(IAudioRenderClient_GetBuffer(Render, Frames, &Data)))
        {
            CopyMemory(Data, Buffer->Data + Buffer->Done, Frames * Align);
            IAudioRenderClient_ReleaseBuffer(Render, Frames, 0);
            Buffer->Done += Frames * Align;
            *Written += Frames;
            Room -= Frames;
            Buffer->EndFrame = *Written;
        }

        /* What's left can be less than a frame when the program counts badly */
        if ((Buffer->Length - Buffer->Done) / Align)
            break;
        if (!Buffer->EndFrame)
            Buffer->EndFrame = *Written;
        if (Buffer->EndFrame > Taken)
            continue;
        Buffer->Done = Buffer->Length;
        FinishBuffer(Wave, Buffer);
    }
    LeaveCriticalSection(&Wave->Lock);
}

static VOID
RecordBuffers(PENGINE_WAVE Wave, IAudioCaptureClient *Capture)
{
    ULONG Align = Wave->Format->nBlockAlign, Position, Count;
    UINT32 Frames;
    PENGINE_BUFFER Buffer;
    PUCHAR Data;
    DWORD Flags;

    while (IAudioCaptureClient_GetBuffer(Capture, &Data, &Frames, &Flags, NULL, NULL) == S_OK)
    {
        EnterCriticalSection(&Wave->Lock);
        for (Position = 0; Position < Frames && !IsListEmpty(&Wave->Buffers); Position += Count)
        {
            Buffer = CONTAINING_RECORD(Wave->Buffers.Flink, ENGINE_BUFFER, Entry);
            Count = min((Buffer->Length - Buffer->Done) / Align, Frames - Position);
            CopyMemory(Buffer->Data + Buffer->Done, Data + Position * Align, Count * Align);
            Buffer->Done += Count * Align;
            if (Buffer->Length - Buffer->Done < Align)
                FinishBuffer(Wave, Buffer);
        }
        LeaveCriticalSection(&Wave->Lock);
        IAudioCaptureClient_ReleaseBuffer(Capture, Frames);
    }
}

static DWORD WINAPI
EngineWaveThread(PVOID Parameter)
{
    PENGINE_WAVE Wave = Parameter;
    HANDLE Events[2] = { Wave->Wake, Wave->StreamEvent };
    IAudioRenderClient *Render = NULL;
    IAudioCaptureClient *Capture = NULL;
    UINT32 BufferFrames = 0;
    ULONG64 Written = 0;
    BOOL Started = FALSE, Release;

    Release = SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));

    Wave->Status = OpenEngineStream(Wave);
    if (SUCCEEDED(Wave->Status))
        Wave->Status = IAudioClient_GetBufferSize(Wave->Client, &BufferFrames);
    if (SUCCEEDED(Wave->Status))
    {
        if (Wave->Recording)
            Wave->Status = IAudioClient_GetService(Wave->Client, &IID_IAudioCaptureClient, (PVOID *)&Capture);
        else
            Wave->Status = IAudioClient_GetService(Wave->Client, &IID_IAudioRenderClient, (PVOID *)&Render);
    }
    if (FAILED(Wave->Status))
        Wave->Close = TRUE;
    SetEvent(Wave->Acknowledge);

    while (!Wave->Close)
    {
        if (Wave->Reset)
        {
            if (Started)
                IAudioClient_Stop(Wave->Client);
            Started = FALSE;
            IAudioClient_Reset(Wave->Client);
            Written = 0;

            EnterCriticalSection(&Wave->Lock);
            while (!IsListEmpty(&Wave->Buffers))
                FinishBuffer(Wave, CONTAINING_RECORD(Wave->Buffers.Flink, ENGINE_BUFFER, Entry));
            LeaveCriticalSection(&Wave->Lock);

            Wave->Reset = FALSE;
            SetEvent(Wave->Acknowledge);
        }

        if (!Wave->Recording)
            PlayBuffers(Wave, Render, BufferFrames, &Written);

        if (Wave->Running && !Started && (Wave->Recording || Written))
        {
            Started = SUCCEEDED(IAudioClient_Start(Wave->Client));
        }
        else if (!Wave->Running && Started)
        {
            IAudioClient_Stop(Wave->Client);
            Started = FALSE;
        }

        if (Wave->Recording)
            RecordBuffers(Wave, Capture);

        WaitForMultipleObjects(RTL_NUMBER_OF(Events), Events, FALSE, INFINITE);
    }

    if (Render)
        IAudioRenderClient_Release(Render);
    if (Capture)
        IAudioCaptureClient_Release(Capture);
    if (Wave->Clock)
        IAudioClock_Release(Wave->Clock);
    if (Wave->Client)
        IAudioClient_Release(Wave->Client);
    if (Release)
        CoUninitialize();
    return 0;
}

static VOID
FreeEngineWave(PENGINE_WAVE Wave)
{
    if (Wave->Thread)
    {
        Wave->Close = TRUE;
        SetEvent(Wave->Wake);
        WaitForSingleObject(Wave->Thread, INFINITE);
        CloseHandle(Wave->Thread);
    }
    if (Wave->SoundThread)
        CloseHandle(Wave->SoundThread);
    if (Wave->Wake)
        CloseHandle(Wave->Wake);
    if (Wave->StreamEvent)
        CloseHandle(Wave->StreamEvent);
    if (Wave->Acknowledge)
        CloseHandle(Wave->Acknowledge);
    DeleteCriticalSection(&Wave->Lock);
    HeapFree(GetProcessHeap(), 0, Wave->Format);
    HeapFree(GetProcessHeap(), 0, Wave);
}

/* THE FUNCTIONS FOR MMEBUDDY *************************************************/

MMRESULT
WdmAudSetWaveDeviceFormatByEngine(
    IN  PSOUND_DEVICE_INSTANCE Instance,
    IN  DWORD DeviceId,
    IN  PWAVEFORMATEX WaveFormat,
    IN  DWORD WaveFormatSize)
{
    PSOUND_DEVICE SoundDevice;
    MMDEVICE_TYPE DeviceType;
    PENGINE_WAVE Wave;
    MMRESULT Result;
    HRESULT Status;
    SIZE_T Size;

    /* The engine uses the first device. Another one is still opened directly. */
    if (!UseEngine || DeviceId != 0)
        return WdmAudSetWaveDeviceFormatByMMixer(Instance, DeviceId, WaveFormat, WaveFormatSize);

    Result = GetSoundDeviceFromInstance(Instance, &SoundDevice);
    if (!MMSUCCESS(Result))
        return TranslateInternalMmResult(Result);
    Result = GetSoundDeviceType(SoundDevice, &DeviceType);
    if (!MMSUCCESS(Result))
        return TranslateInternalMmResult(Result);

    Wave = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Wave));
    if (!Wave)
        return MMSYSERR_NOMEM;

    InitializeCriticalSection(&Wave->Lock);
    InitializeListHead(&Wave->Buffers);
    Wave->Recording = DeviceType == WAVE_IN_DEVICE_TYPE;
    Wave->Running = !Wave->Recording;

    /* PCM formats of old programs may lack cbSize */
    Size = sizeof(WAVEFORMATEX);
    if (WaveFormat->wFormatTag != WAVE_FORMAT_PCM)
        Size += WaveFormat->cbSize;
    Wave->Format = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    Wave->Wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    Wave->StreamEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    Wave->Acknowledge = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!Wave->Format || !Wave->Wake || !Wave->StreamEvent || !Wave->Acknowledge)
    {
        FreeEngineWave(Wave);
        return MMSYSERR_NOMEM;
    }
    CopyMemory(Wave->Format, WaveFormat, WaveFormat->wFormatTag == WAVE_FORMAT_PCM ? sizeof(PCMWAVEFORMAT) : Size);

    Wave->Thread = CreateThread(NULL, 0, EngineWaveThread, Wave, 0, NULL);
    if (!Wave->Thread)
    {
        FreeEngineWave(Wave);
        return MMSYSERR_NOMEM;
    }
    SetThreadPriority(Wave->Thread, THREAD_PRIORITY_TIME_CRITICAL);
    WaitForSingleObject(Wave->Acknowledge, INFINITE);

    if (FAILED(Wave->Status))
    {
        Status = Wave->Status;
        FreeEngineWave(Wave);
        if (Status == AUDCLNT_E_UNSUPPORTED_FORMAT || Status == E_INVALIDARG)
            return WAVERR_BADFORMAT;

        DPRINT1("No audio engine (%08lx), using the device directly\n", Status);
        return WdmAudSetWaveDeviceFormatByMMixer(Instance, DeviceId, WaveFormat, WaveFormatSize);
    }

    /* Large pieces, and enough of them for programs with many small buffers */
    Instance->FrameSize = max(WaveFormat->nAvgBytesPerSec / 10 / WaveFormat->nBlockAlign, 1) *
                          WaveFormat->nBlockAlign;
    Instance->BufferCount = BUFFERS_AT_ONCE;

    EnterCriticalSection(&EngineWavesLock);
    InsertTailList(&EngineWaves, &Wave->Entry);
    LeaveCriticalSection(&EngineWavesLock);
    Instance->Handle = Wave;
    return MMSYSERR_NOERROR;
}

MMRESULT
WdmAudCloseSoundDeviceByEngine(
    IN  struct _SOUND_DEVICE_INSTANCE* SoundDeviceInstance,
    IN  PVOID Handle)
{
    PENGINE_WAVE Wave = GetEngineWave(SoundDeviceInstance);

    if (!Wave)
        return WdmAudCloseSoundDeviceByMMixer(SoundDeviceInstance, Handle);

    EnterCriticalSection(&EngineWavesLock);
    RemoveEntryList(&Wave->Entry);
    LeaveCriticalSection(&EngineWavesLock);
    FreeEngineWave(Wave);
    return MMSYSERR_NOERROR;
}

MMRESULT
WdmAudSetWaveStateByEngine(
    IN  struct _SOUND_DEVICE_INSTANCE* SoundDeviceInstance,
    IN  BOOL bStart)
{
    PENGINE_WAVE Wave = GetEngineWave(SoundDeviceInstance);

    if (!Wave)
        return WdmAudSetWaveStateByMMixer(SoundDeviceInstance, bStart);

    Wave->Running = bStart;
    SetEvent(Wave->Wake);
    return MMSYSERR_NOERROR;
}

/* Called from the sound thread, which gets the finished buffers afterwards */
MMRESULT
WdmAudResetStreamByEngine(
    IN  struct _SOUND_DEVICE_INSTANCE* SoundDeviceInstance,
    IN  MMDEVICE_TYPE DeviceType,
    IN  BOOLEAN bStartReset)
{
    PENGINE_WAVE Wave = GetEngineWave(SoundDeviceInstance);

    if (!Wave)
        return WdmAudResetStreamByMMixer(SoundDeviceInstance, DeviceType, bStartReset);

    if (bStartReset)
    {
        if (Wave->Recording)
            Wave->Running = FALSE;
        Wave->Reset = TRUE;
        SetEvent(Wave->Wake);
        WaitForSingleObject(Wave->Acknowledge, INFINITE);
    }
    else if (!Wave->Recording)
    {
        /* A reset also ends a pause */
        Wave->Running = TRUE;
        SetEvent(Wave->Wake);
    }
    return MMSYSERR_NOERROR;
}

MMRESULT
WdmAudGetWavePositionByEngine(
    IN  struct _SOUND_DEVICE_INSTANCE* SoundDeviceInstance,
    IN  MMTIME* Time)
{
    PENGINE_WAVE Wave = GetEngineWave(SoundDeviceInstance);
    UINT64 Position;

    if (!Wave)
        return WdmAudGetWavePositionByMMixer(SoundDeviceInstance, Time);

    if (FAILED(IAudioClock_GetPosition(Wave->Clock, &Position, NULL)))
        return MMSYSERR_ERROR;
    Time->wType = TIME_BYTES;
    Time->u.cb = (DWORD)Position;
    return MMSYSERR_NOERROR;
}

/* Called from the sound thread */
MMRESULT
WdmAudCommitWaveBufferByEngine(
    IN  PSOUND_DEVICE_INSTANCE SoundDeviceInstance,
    IN  PVOID OffsetPtr,
    IN  DWORD Length,
    IN  PSOUND_OVERLAPPED Overlap,
    IN  LPOVERLAPPED_COMPLETION_ROUTINE CompletionRoutine)
{
    PENGINE_WAVE Wave = GetEngineWave(SoundDeviceInstance);
    PENGINE_BUFFER Buffer;

    if (!Wave)
        return WdmAudCommitWaveBufferByMMixer(SoundDeviceInstance, OffsetPtr, Length, Overlap, CompletionRoutine);

    if (!Wave->SoundThread &&
        !DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                         &Wave->SoundThread, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        Wave->SoundThread = NULL;
        return MMSYSERR_ERROR;
    }

    Buffer = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Buffer));
    if (!Buffer)
        return MMSYSERR_NOMEM;
    Buffer->Overlap = Overlap;
    Buffer->Completion = CompletionRoutine;
    Buffer->Data = OffsetPtr;
    Buffer->Length = Length;

    EnterCriticalSection(&Wave->Lock);
    InsertTailList(&Wave->Buffers, &Buffer->Entry);
    LeaveCriticalSection(&Wave->Lock);
    SetEvent(Wave->Wake);
    return MMSYSERR_NOERROR;
}
