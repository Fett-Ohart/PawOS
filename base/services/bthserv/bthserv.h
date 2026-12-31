/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What its parts share. The Bluetooth itself is Linux's, in the driver (drivers/graft); this service does
 *              what bluetoothd does there: it remembers gadgets, answers questions about pairing and makes a keyboard a keyboard
 */
#pragma once

#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <pawbt.h>
#include <pawhid.h>

/* ---- link.c: the door to the driver. Results are counts or Linux's error numbers, negative ---- */

#define GONE (-1000)    /* the driver itself is gone, or the handle is closed */
#define MEDIUM 2        /* security: encrypted, with a key from pairing */
typedef struct { BYTE Type; BYTE Address[6]; } WHO; /* type 0: classic, 1: Low Energy, 2: Low Energy with a made-up address */

HANDLE BtNew(int Kind, int Protocol);
int BtBind(HANDLE h, const void *Name, int Size);
int BtConnect(HANDLE h, const WHO *w, WORD Psm, WORD Cid, int Ms);
int BtListen(HANDLE h, int n);
HANDLE BtAccept(HANDLE Listener, int Kind, int Protocol, WHO *From);
int BtSend(HANDLE h, const void *Data, int Size);
int BtReceive(HANDLE h, void *Data, int Room, int Ms);
int BtSet(HANDLE h, int Level, int Option, const void *Data, int Size);
int BtGet(HANDLE h, int Level, int Option, void *Data, int Room);
int BtSecurity(HANDLE h, int Level);
HANDLE BtL2cap(const WHO *w, WORD Psm, WORD Cid, int Level, int Ms, int *Error); /* a finished connection */
HANDLE BtRfcomm(const WHO *w, BYTE Channel, int Level, int Ms, int *Error);
HANDLE BtVoice(const WHO *w, BOOL Wide, int Ms, int *Error); /* a call. Wide: packed by us, else plain 8 kHz samples */
void BtShut(HANDLE h);  /* whoever waits on it wakes up */
BOOL HidDo(HANDLE h, DWORD Code, const void *In, DWORD Size, void *Out, DWORD Room, DWORD *Got);

/* ---- The gadgets we know, main.c ---- */

enum { KEY_LINK = 1, KEY_LTK = 2, KEY_IRK = 4 };
enum { IS_HID = 1, IS_SINK = 2 };   /* what it can do */

typedef struct GADGET GADGET;
struct GADGET
{
    GADGET *Next;
    WHO Who;
    char Name[249];             /* UTF-8 */
    DWORD Class;                /* classic: class of device */
    WORD Look;                  /* Low Energy: appearance */
    DWORD Can;                  /* IS_ */
    signed char Rssi;
    int Battery;                /* percent, -1: unknown */
    DWORD Seen;                 /* tick when it was last heard */
    BOOL Paired, Connected, Ready;
    BOOL Busy;                  /* being paired or connected */
    BOOL Quiet;                 /* the user disconnected it: leave it alone until it or the user calls */
    char Trouble[80];           /* what went wrong last */
    DWORD Keys;
    BYTE LinkKey[25], Ltk[2][36], Irk[23];
    struct HID *Hid;            /* hid.c */
    void *Sound;                /* sound.c */
    void *Buttons;              /* buttons.c */
    void *Hands;                /* hands.c */
    BOOL NoMicrophone;          /* the user doesn't want it used */
    LONG Running;               /* threads that hold it */
    BOOL Forgotten;
};

extern CRITICAL_SECTION Lock;   /* for everything below. Never held while waiting for the driver */
extern GADGET *Gadgets;
extern HANDLE Stop;
extern BOOL Talk;               /* console: say what happens */

void Log(const char *Format, ...);
const char *Text(const WHO *w); /* "AA:BB:CC:DD:EE:FF" */
GADGET *Find(const WHO *w, BOOL Make);
void Changed(void);             /* the window has something new to show */
BOOL Run(LPTHREAD_START_ROUTINE f, void *p);
void Arrange(GADGET *g);        /* paired and connected: set up whatever it is */

/* ---- store.c ---- */
void Remember(GADGET *g);
void Forget(GADGET *g);
void LoadAll(void);
int LoadBytes(GADGET *g, const char *Name, void *Data, int Room);
void SaveBytes(GADGET *g, const char *Name, const void *Data, int Size);

/* ---- mgmt.c ---- */
typedef struct
{
    BOOL Wide;                  /* it can carry the better kind of calls */
    BOOL There, Power, Scanning, Open; /* Open: others may find and pair with us, only while the window is up */
    WORD Index;
    BYTE Address[6];
    DWORD Settings;
    char Name[249];
} ADAPTER;
extern ADAPTER Us;

enum { ASK_NOTHING, ASK_YESNO, ASK_CONFIRM, ASK_TYPE, ASK_SHOW }; /* yes or no; is this number the same; type the gadget's number; type this number on the gadget */
typedef struct { int What; WHO Who; char Value[17]; BOOL Pin; } QUESTION;
extern QUESTION Question;

DWORD WINAPI MgmtThread(void *Nothing);
int Mgmt(WORD Code, const void *Data, int Size, void *Reply, int Room, int Ms); /* 0 or a status above 0; -1: no answer */
int Scan(BOOL On);
int Power(BOOL On);
int OpenHouse(BOOL On);
int PairWith(const WHO *w);
int Answer(BOOL Yes, const char *Code);
int Unpair(const WHO *w);
int CutOff(const WHO *w);
int Rename(const char *Name);

/* ---- sdp.c ---- */
typedef struct { const BYTE *p; int n; } PART;
BOOL SdpNext(PART *From, int *Type, PART *Out);     /* the next element. Types are SDP's: 1 number, 3 uuid, 4 text, 5 boolean, 6 sequence */
DWORD SdpNumber(PART p);
int SdpAskLong(const WHO *w, const BYTE Uuid[16], BYTE *Out, int Room); /* the same for a long one, as it is sent */
int SdpAsk(const WHO *w, WORD Uuid, BYTE *Out, int Room); /* every attribute of every record with this service; size or negative */
BOOL SdpAttribute(PART Record, WORD Id, int *Type, PART *Out);
typedef struct OFFER OFFER;
OFFER *SdpOffer(const BYTE *d, int n);  /* something a program of this PC offers to others */
DWORD SdpWithdraw(OFFER *o);
DWORD SdpHandle(const OFFER *o);
DWORD WINAPI SdpServer(void *Nothing);

/* ---- gatt.c ---- */
typedef struct GATT GATT;
typedef void (*GATT_NEWS)(void *Context, WORD Handle, const BYTE *Data, int Size);
GATT *GattOpen(const WHO *w, GATT_NEWS News, void *Context);
void GattClose(GATT *g);
BOOL GattAlive(GATT *g);
int GattService(GATT *g, WORD Uuid, WORD Range[2]);
typedef struct { WORD Handle, End, Uuid; BYTE Can; } CHARACTERISTIC;
int GattCharacteristics(GATT *g, const WORD Range[2], CHARACTERISTIC *c, int Room);
WORD GattDescriptor(GATT *g, const CHARACTERISTIC *c, WORD Uuid);
int GattRead(GATT *g, WORD Handle, BYTE *Out, int Room);
int GattWrite(GATT *g, WORD Handle, const BYTE *Data, int Size, BOOL Answer);

/* ---- hid.c ---- */
void HidStart(GADGET *g);   /* paired and reachable: make it a keyboard, mouse or pad */
void HidStop(GADGET *g);    /* without Lock */
DWORD WINAPI HidListen(void *Psm);
HANDLE PadPlug(GADGET *g, WORD Vendor, WORD Product, WORD Version, const void *Descriptor, int Size, volatile BOOL *End); /* closing it unplugs */

/* ---- sound.c ---- */
void SoundStart(GADGET *g); /* the same for headphones and speakers */
void SoundStop(GADGET *g);
DWORD WINAPI SoundListen(void *Nothing);
BOOL SoundPlays(GADGET *g); /* right now */
void SoundHold(GADGET *g, BOOL On); /* the music connection rests, sound goes to HandsPlay */
struct _AE_REQUEST;
struct _AE_REPLY;
HANDLE EngineDial(volatile BOOL *End); /* a line to the audio engine */
BOOL EngineAsk(HANDLE Pipe, struct _AE_REQUEST *q, struct _AE_REPLY *r);

/* ---- buttons.c ---- */
void ButtonsStart(GADGET *g);
void ButtonsStop(GADGET *g);
DWORD WINAPI ButtonsListen(void *Nothing);

/* ---- hands.c ---- */
#define HANDS_CHANNEL 29    /* where headsets call us */
void HandsStart(GADGET *g);
void HandsStop(GADGET *g);
int HandsState(GADGET *g);
void HandsAllow(GADGET *g, BOOL Yes);
BOOL HandsPlay(GADGET *g, const float *Data, int n);
DWORD WINAPI HandsListen(void *Nothing);

/* ---- pipe.c ---- */
DWORD WINAPI PipeThread(void *Nothing);
