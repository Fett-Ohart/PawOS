/*
 * PROJECT:     PawOS audio engine
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What programs (mmdevapi) and the audio engine (audiosrv) say to each other
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * Every stream has a pipe connection of its own. The engine ends the stream
 * when that connection closes, so a program that crashes leaves nothing
 * behind. The sound itself goes through a ring buffer in shared memory.
 * It always holds float samples at the rate of the engine: stereo, or eight
 * channels (7.1: front left and right, centre, bass, back left and right,
 * side left and right) when a program that plays has more than two.
 */

#pragma once

#define AE_PIPE_NAME        L"\\\\.\\pipe\\PawAudioEngine"
#define AE_VERSION          2

/* For waveOutMessage(WAVE_MAPPER): let winmm load its drivers again. Only while nothing is open. */
#define AE_WINMM_LOOK_AGAIN 0x50E0
#define AE_CHANNELS         2
#define AE_SURROUND         8
#define AE_NAME_LENGTH      64

/* What a program can ask for */
enum
{
    AeHello = 1,        /* Is there a device for Flow, and what's its name and format? */
    AeOpenStream,       /* Turns this connection into a stream */
    AeStart,
    AeStop,
    AeGetSession,       /* The session (Pid, Session, Flow), made when it doesn't exist */
    AeSetSession,       /* Changes what Fields names */
    AeEnumSession,      /* The session with number Index */
    AeGetPeak,          /* Only Peak: everything together that plays or is recorded (Flow) */
    AeSetSurround,      /* Virtual surround sound for headphones: on (Index 1) or off (0) */
    AeTakeOver,         /* Only for the system, on a loopback stream: what it hears is played somewhere else, by a device
                           called Session.Name, Index milliseconds later. The card stays quiet until this connection ends. */
    AeBringMicrophone,  /* Only for the system, on a stream that plays: what it writes is what programs record from now on,
                           from a microphone called Session.Name. Ring->Wanted says whether anybody listens, and AeStart's
                           event is set when that changes. The PC's own microphone rests until this connection ends. */

    /* Made-up devices and where sound goes. The numbers leave room for others above. */
    AeUseDevice = 32,   /* Before AeOpenStream: the stream is for the device Session.Guid */
    AeGetDevice,        /* The device Device.Id */
    AeEnumDevice,       /* The device with number Index. Section grows whenever this list changes. */
    AeSetDevice,        /* Changes what Fields names, makes the device when it doesn't exist */
    AeDeleteDevice,     /* Device.Id, with all its routes */
    AeSetDefault,       /* Device.Id is where programs without a choice of their own play (Index 0) or record (1) */
    AeEnumRoute,        /* The route with number Index */
    AeSetRoute,         /* Sends the sound of Route.From to Route.To as well, or changes how */
    AeDeleteRoute,
    AeEnumPlayer,       /* The session with number Index and the device it uses */
    AeSetPlayer,        /* Sends the session (Player.Pid, Session, Flow) to Player.Wanted, or lets it go (zero) */
};

#define AE_FIELD_VOLUME     0x1
#define AE_FIELD_MUTE       0x2
#define AE_FIELD_CHANNELS   0x4
#define AE_FIELD_NAME       0x8

#define AE_FIELD_KIND       0x10    /* AE_DEVICE_INFO.Kind, only when the device is made */

/* What a device looks like to programs */
#define AE_DEVICE_PLAYS     0x1     /* In the list of outputs */
#define AE_DEVICE_RECORDS   0x2     /* In the list of microphones: they hear what was sent to it */
#define AE_DEVICE_REAL      0x4     /* The real output or microphone, whichever is in use now */
#define AE_DEVICE_DEFAULT_PLAY      0x8     /* These two only in replies, see AeSetDefault */
#define AE_DEVICE_DEFAULT_RECORD    0x10

/*
 * The two devices that are always there. They stand for the real output and the
 * real microphone, whichever the engine uses now. mmdevapi shows them under these ids.
 */
#define AE_SPEAKERS_ID      {0x9d7b3a41,0x5c1e,0x4f6a,{0x8f,0x21,0x50,0x61,0x77,0x4f,0x53,0x01}}
#define AE_MICROPHONE_ID    {0x9d7b3a41,0x5c1e,0x4f6a,{0x8f,0x21,0x50,0x61,0x77,0x4f,0x53,0x02}}

#define AE_FLOW_RENDER      0
#define AE_FLOW_CAPTURE     1

typedef struct _AE_SESSION_INFO
{
    GUID Guid;
    ULONG Pid;          /* 0 in a request: the program that asks */
    ULONG Flow;
    ULONG Active;
    ULONG Mute;
    float Volume;
    float Channels[AE_CHANNELS];
    float Peak[AE_CHANNELS];    /* How loud it is now */
    WCHAR Name[AE_NAME_LENGTH];
} AE_SESSION_INFO, *PAE_SESSION_INFO;

typedef struct _AE_DEVICE_INFO
{
    GUID Id;
    ULONG Kind;                 /* AE_DEVICE_xxx */
    ULONG Mute;
    float Volume;
    float Peak[AE_CHANNELS];
    WCHAR Name[AE_NAME_LENGTH];
} AE_DEVICE_INFO, *PAE_DEVICE_INFO;

typedef struct _AE_ROUTE_INFO
{
    GUID From;
    GUID To;
    ULONG Mute;
    float Volume;
} AE_ROUTE_INFO, *PAE_ROUTE_INFO;

typedef struct _AE_PLAYER_INFO
{
    GUID Guid;                  /* Of the session */
    ULONG Pid;
    ULONG Flow;
    ULONG Active;
    ULONG Mute;
    float Volume;
    float Peak[AE_CHANNELS];
    GUID Device;                /* Where it plays or records now */
    GUID Wanted;                /* Where the user sent it, or zero */
} AE_PLAYER_INFO, *PAE_PLAYER_INFO;

C_ASSERT(sizeof(AE_DEVICE_INFO) <= sizeof(AE_SESSION_INFO));
C_ASSERT(sizeof(AE_ROUTE_INFO) <= sizeof(AE_SESSION_INFO));
C_ASSERT(sizeof(AE_PLAYER_INFO) <= sizeof(AE_SESSION_INFO));

typedef struct _AE_REQUEST
{
    ULONG Version;
    ULONG Op;
    ULONG Fields;
    ULONG Index;
    ULONG Loopback;     /* AeOpenStream: record what the PC plays */
    ULONG Frames;       /* AeOpenStream: size of the ring buffer */
    ULONG Channels;     /* AeOpenStream: AE_CHANNELS or AE_SURROUND */
    ULONG Reserved;
    ULONG64 Event;      /* AeStart: event of the program to set each period, or 0 */
    union
    {
        AE_SESSION_INFO Session;
        AE_DEVICE_INFO Device;
        AE_ROUTE_INFO Route;
        AE_PLAYER_INFO Player;
    };
} AE_REQUEST, *PAE_REQUEST;

typedef struct _AE_REPLY
{
    LONG Status;        /* HRESULT */
    ULONG Rate;
    ULONG PeriodFrames;
    ULONG Surround;     /* The switch: 1 when programs should be offered AE_SURROUND channels */
    ULONG64 Section;    /* AeOpenStream: handle in the program that asked */
    union
    {
        AE_SESSION_INFO Session;
        AE_DEVICE_INFO Device;
        AE_ROUTE_INFO Route;
        AE_PLAYER_INFO Player;
    };
} AE_REPLY, *PAE_REPLY;

/*
 * The shared memory of a stream. Counters only grow. The engine keeps its own
 * copies and checks everything it reads from here.
 */
typedef struct _AE_RING
{
    volatile LONG64 Write;      /* Frames put in, by whoever produces */
    volatile LONG64 Read;       /* Frames taken out, by whoever consumes */
    volatile LONG64 Flush;      /* Playing: frames before this are dropped (Reset) */
    volatile LONG Sequence;     /* Odd while the two below change */
    volatile LONG Lost;         /* Recording: grows when the program was too slow */
    volatile LONG64 Played;     /* Frames that left the speakers... */
    volatile LONG64 PlayedTime; /* ...at this performance counter value */
    volatile LONG64 Wanted;     /* AeBringMicrophone: 1 while a program records */
    LONG64 Reserved;
    float Data[1];              /* Frames * channels */
} AE_RING, *PAE_RING;

#define AE_RING_SIZE(Frames, Channels) \
    (FIELD_OFFSET(AE_RING, Data) + (SIZE_T)(Frames) * (Channels) * sizeof(float))
