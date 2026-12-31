/*
 * PROJECT:     PawOS USB sound driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A USB headset, sound box or webcam microphone (USB Audio Class 1)
 * COPYRIGHT:   Copyright 2026 Rune Paw Games
 */

#pragma once

/* The volume part (topology.cpp) and its interface are shared with the HD Audio driver */
#include "../hdaudio/driver.h"

extern "C" {
#include <usb.h>
#include <usbioctl.h>
#include <usbdlib.h>
#include <usbbusif.h>
}

#define USBA_TAG            'dSsU'
#define USBA_MAX_CHANNELS   8
#define USBA_MAX_ALTS       32

/* One setting of a streaming interface: a format the device can play or record in */
typedef struct _USBA_FORMAT
{
    UCHAR Interface;
    UCHAR Alternate;
    UCHAR Terminal;         /* where the sound comes from or goes to inside the device */
    UCHAR Endpoint;
    UCHAR SyncEndpoint;     /* tells how fast the device really plays, or 0 */
    BOOLEAN CanSetRate;
    USHORT MaxPacket;
    USHORT SyncMaxPacket;
    UCHAR Interval;
    UCHAR SyncInterval;
    UCHAR Channels;
    UCHAR SampleBytes;
    ULONG RateCount;        /* 0: anything from Rates[0] to Rates[1] */
    ULONG Rates[16];
} USBA_FORMAT, *PUSBA_FORMAT;

typedef struct _USBA_VOLUME
{
    UCHAR Unit;             /* 0: none */
    BOOLEAN HasMute;
    UCHAR MuteUnit;
    ULONG ChannelCount;     /* 0: no volume, 1: one for all */
    UCHAR Channel[2];
    LONG Minimum, Maximum, Step;    /* 16.16 dB */
    LONG Level[2];
    BOOL Muted;
} USBA_VOLUME, *PUSBA_VOLUME;

class CUsbSound : public IHDACodec,
                  public CUnknown
{
public:
    DECLARE_STD_UNKNOWN();
    DEFINE_STD_CONSTRUCTOR(CUsbSound);
    ~CUsbSound();

    /* IHDACodec, as far as it makes sense here */
    STDMETHODIMP_(NTSTATUS) Init(IN PDEVICE_OBJECT DeviceObject);
    STDMETHODIMP_(PHDAUDIO_BUS_INTERFACE) GetBusInterface(void) { return NULL; }
    STDMETHODIMP_(UCHAR) GetCodecAddress(void) { return 0; }
    STDMETHODIMP_(NTSTATUS) SetRenderStream(IN UCHAR, IN USHORT) { return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP_(BOOLEAN) HasCapture(void) { return m_HasFormat[1]; }
    STDMETHODIMP_(NTSTATUS) SetCaptureStream(IN UCHAR, IN USHORT) { return STATUS_NOT_SUPPORTED; }
    STDMETHODIMP_(BOOLEAN) HasVolumeControl(IN BOOLEAN Capture);
    STDMETHODIMP_(void) GetVolumeRange(IN BOOLEAN Capture, OUT PLONG Minimum, OUT PLONG Maximum, OUT PLONG Step);
    STDMETHODIMP_(NTSTATUS) SetVolume(IN BOOLEAN Capture, IN ULONG Channel, IN LONG Level);
    STDMETHODIMP_(LONG) GetVolume(IN BOOLEAN Capture, IN ULONG Channel);
    STDMETHODIMP_(void) SetMute(IN BOOLEAN Capture, IN BOOL Mute);
    STDMETHODIMP_(BOOL) GetMute(IN BOOLEAN Capture);
    STDMETHODIMP_(BOOLEAN) GetOutputJack(IN ULONG Index, OUT PKSJACK_DESCRIPTION Jack);

    /* for the streams */
    BOOLEAN HasRender(void) { return m_HasFormat[0]; }
    const USBA_FORMAT *GetFormat(BOOLEAN Capture) { return &m_Format[Capture]; }
    ULONG PickRate(BOOLEAN Capture, ULONG Rate);
    NTSTATUS OpenPipes(BOOLEAN Capture, ULONG Rate, USBD_PIPE_HANDLE *Pipe, USBD_PIPE_HANDLE *SyncPipe);
    void ClosePipes(BOOLEAN Capture);
    void AbortPipe(USBD_PIPE_HANDLE Pipe);
    PDEVICE_OBJECT LowerDevice(void) { return m_LowerDevice; }
    BOOLEAN IsHighSpeed(void) { return m_HighSpeed; }

private:
    NTSTATUS SubmitUrb(PURB Urb);
    NTSTATUS GetDescriptor(UCHAR Type, PVOID Buffer, ULONG Length);
    NTSTATUS ClassRequest(USHORT Function, BOOLEAN In, UCHAR Request, USHORT Value, USHORT Index,
                          PVOID Buffer, ULONG Length);
    NTSTATUS SelectConfiguration(void);
    void AskSpeed(void);

    PUCHAR Next(PUCHAR Descriptor);
    void ParseFormats(void);
    void ParseVolumes(void);
    PUCHAR FindUnit(UCHAR Id);
    BOOLEAN FindVolume(UCHAR Id, UCHAR Terminal, PUSBA_VOLUME Volume, ULONG Depth);
    void ReadVolume(PUSBA_VOLUME Volume, BOOLEAN Capture);

    PDEVICE_OBJECT m_LowerDevice;
    PUSB_CONFIGURATION_DESCRIPTOR m_Config;
    USBD_CONFIGURATION_HANDLE m_ConfigHandle;
    BOOLEAN m_HighSpeed;
    BOOLEAN m_IsSpeaker;
    UCHAR m_ControlInterface;

    /* playing, recording */
    BOOLEAN m_HasFormat[2];
    USBA_FORMAT m_Format[2];
    USBA_VOLUME m_Volume[2];
};

NTSTATUS NewUsbSound(OUT PUNKNOWN *Unknown, IN PUNKNOWN UnknownOuter OPTIONAL, IN POOL_TYPE PoolType);
NTSTATUS CreateMiniportWaveUsb(OUT PUNKNOWN *Unknown, IN REFCLSID ClassId,
                               IN PUNKNOWN UnknownOuter OPTIONAL, IN POOL_TYPE PoolType);

#define WAVE_PIN_RENDER_SINK    0
#define WAVE_PIN_RENDER_BRIDGE  1
#define WAVE_PIN_CAPTURE_SINK   2
#define WAVE_PIN_CAPTURE_BRIDGE 3
