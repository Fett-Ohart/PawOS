/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tries the TPM through tbs.dll. It stores nothing in the TPM and changes none of its settings.
 *              With a file name behind it, it writes its results there too.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <tbs.h>

static FILE *Log;
static int Bad;

static void Say(const char *What, BOOL Good, ULONG Code)
{
    char Line[200];

    _snprintf(Line, sizeof(Line), "%s %s (0x%lx)\n", Good ? "ok  " : "BAD ", What, Code);
    printf("%s", Line);
    if (Log) { fputs(Line, Log); fflush(Log); }
    Bad += !Good;
}

static BYTE Command[4096], Answer[4096];
static UINT32 Size, AnswerSize;

static void P8(UINT32 v)  { Command[Size++] = (BYTE)v; }
static void P16(UINT32 v) { P8(v >> 8); P8(v); }
static void P32(UINT32 v) { P16(v >> 16); P16(v); }
static void PB(const void *p, UINT32 n) { memcpy(Command + Size, p, n); Size += n; }
static UINT32 G16(UINT32 o) { return (Answer[o] << 8) | Answer[o + 1]; }
static UINT32 G32(UINT32 o) { return (G16(o) << 16) | G16(o + 2); }

static void New(UINT32 Tag, UINT32 Code) { Size = 0; P16(Tag); P32(0); P32(Code); }
static void EmptyPassword(void) { P32(9); P32(0x40000009); P16(0); P8(0); P16(0); }

/* The TPM's own answer, or what tbs.dll says */
static UINT32 Send(TBS_HCONTEXT Tbs)
{
    UINT32 Length = Size, Result;

    Size = 2; P32(Length);
    AnswerSize = sizeof(Answer);
    Result = Tbsip_Submit_Command(Tbs, TBS_COMMAND_LOCALITY_ZERO, TBS_COMMAND_PRIORITY_NORMAL, Command, Length, Answer, &AnswerSize);
    return Result ? Result : G32(6);
}

static UINT32 Primary(TBS_HCONTEXT Tbs, UINT32 *Key, UINT32 Kind)
{
    UINT32 Result;

    New(0x8002, 0x131);
    P32(0x40000001);                    /* owner */
    EmptyPassword();
    P16(4); P16(0); P16(0);             /* no password for the key, no data */
    if (Kind == 0)                      /* elliptic curve storage key */
    {
        P16(26); P16(0x23); P16(0xB); P32(0x30072); P16(0);
        P16(6); P16(128); P16(0x43); P16(0x10); P16(3); P16(0x10); P16(0); P16(0);
    }
    else                                /* RSA, that one takes long */
    {
        P16(26); P16(1); P16(0xB); P32(0x30072); P16(0);
        P16(6); P16(128); P16(0x43); P16(0x10); P16(2048); P32(0); P16(0);
    }
    P16(0); P32(0);
    Result = Send(Tbs);
    *Key = Result ? 0 : G32(10);
    return Result;
}

static UINT32 Flush(TBS_HCONTEXT Tbs, UINT32 Handle)
{
    New(0x8001, 0x165); P32(Handle);
    return Send(Tbs);
}

static UINT32 ReadPublic(TBS_HCONTEXT Tbs, UINT32 Handle)
{
    New(0x8001, 0x173); P32(Handle);
    return Send(Tbs);
}

static UINT32 KeysInside(TBS_HCONTEXT Tbs)
{
    New(0x8001, 0x17A); P32(1); P32(0x80000000); P32(50);
    return Send(Tbs) ? 999 : G32(15);
}

static UINT32 Session(TBS_HCONTEXT Tbs, UINT32 *Handle)
{
    BYTE Nonce[16] = { 1, 2, 3 };
    UINT32 Result;

    New(0x8001, 0x176);
    P32(0x40000007); P32(0x40000007); P16(16); PB(Nonce, 16); P16(0); P8(1); P16(0x10); P16(0xB);
    Result = Send(Tbs);
    *Handle = Result ? 0 : G32(10);
    return Result;
}

static DWORD WINAPI Busy(void *Arg)
{
    TBS_HCONTEXT Tbs = Arg;
    BYTE Get[12 ] = { 0x80, 1, 0, 0, 0, 12, 0, 0, 1, 0x7B, 0, 16 }, Out[64];
    UINT32 Try, Length;

    for (Try = 0; Try < 50; Try++)
    {
        Length = sizeof(Out);
        if (Tbsip_Submit_Command(Tbs, 0, 200, Get, 12, Out, &Length) || Out[6] || Out[7] || Out[8] || Out[9])
            return 1;
    }
    return 0;
}

static HANDLE Started;
static DWORD WINAPI LongOne(void *Arg)
{
    BYTE Copy[200], Out[2000];
    UINT32 Length = sizeof(Out), Result;

    memcpy(Copy, Command, 200);
    SetEvent(Started);
    Result = Tbsip_Submit_Command(Arg, 0, 200, Copy, (Copy[4] << 8) | Copy[5], Out, &Length);
    return Result ? Result : (Out[8] << 8) | Out[9];
}

int main(int argc, char **argv)
{
    static const char Secret[] = "the paw knows";
    TBS_CONTEXT_PARAMS2 Params;
    TBS_HCONTEXT One = NULL, Two = NULL;
    TPM_DEVICE_INFO Info;
    BYTE Private[512], Public[512], First[16];
    UINT32 PrivateSize, PublicSize, Key[4], Other, Sealed, Ses, Result, Index, Time;
    HANDLE Thread;
    DWORD Code;

    if (argc > 1) Log = fopen(argv[1], "w");
    Params.version = TBS_CONTEXT_VERSION_TWO;
    Params.asUINT32 = 0;
    Params.includeTpm20 = 1;

    Result = Tbsi_GetDeviceInfo(sizeof(Info), &Info);
    if (Result == (UINT32)TBS_E_TPM_NOT_FOUND)
    {
        Say("this PC has no TPM, and tbs.dll says so", Tbsi_Context_Create((void *)&Params, &One) == (UINT32)TBS_E_TPM_NOT_FOUND, Result);
        goto Done;
    }
    Say("device info", !Result && Info.tpmVersion == TPM_VERSION_20, Result);
    Result = Tbsi_Context_Create((void *)&Params, &One);
    Say("open", !Result, Result);
    Result = Tbsi_Context_Create((void *)&Params, &Two);
    Say("open a second time", !Result, Result);
    if (!One || !Two) goto Done;

    New(0x8001, 0x17B); P16(16);
    Result = Send(One); memcpy(First, Answer + 12, 16);
    New(0x8001, 0x17B); P16(16);
    Result |= Send(One);
    Say("random numbers", !Result && AnswerSize == 28 && memcmp(First, Answer + 12, 16), Result);

    Result = Primary(One, &Key[0], 0);
    Say("make a key", !Result, Result);

    New(0x8002, 0x153);
    P32(Key[0]); EmptyPassword();
    P16(4 + sizeof(Secret)); P16(0); P16(sizeof(Secret)); PB(Secret, sizeof(Secret));
    P16(14); P16(8); P16(0xB); P32(0x452); P16(0); P16(0x10); P16(0);
    P16(0); P32(0);
    Result = Send(One);
    Say("lock a secret with it", !Result, Result);
    if (!Result)
    {
        PrivateSize = 2 + G16(14); memcpy(Private, Answer + 14, PrivateSize);
        PublicSize = 2 + G16(14 + PrivateSize); memcpy(Public, Answer + 14 + PrivateSize, PublicSize);
        New(0x8002, 0x157); P32(Key[0]); EmptyPassword(); PB(Private, PrivateSize); PB(Public, PublicSize);
        Result = Send(One); Sealed = G32(10);
        Say("load it", !Result, Result);
        New(0x8002, 0x15E); P32(Sealed); EmptyPassword();
        Result = Send(One);
        Say("unlock it", !Result && G16(14) == sizeof(Secret) && !memcmp(Answer + 16, Secret, sizeof(Secret)), Result);
        Private[40] ^= 1;
        New(0x8002, 0x157); P32(Key[0]); EmptyPassword(); PB(Private, PrivateSize); PB(Public, PublicSize);
        Result = Send(One);
        Say("a changed one is refused", Result != 0 && !(Result & 0x80000000), Result);
        Result = Flush(One, Sealed);
        Say("put it away", !Result, Result);
    }

    /* Two programs, more keys than a TPM has room for */
    Result = Primary(One, &Key[1], 0) | Primary(One, &Key[2], 0);
    Say("three keys", !Result, Result);
    Result = Primary(One, &Key[3], 0);
    Say("a fourth is one too many", Result == 0x902, Result);
    Result = KeysInside(Two);
    Say("the other program sees none of them", Result == 0, Result);
    Result = ReadPublic(Two, Key[0]);
    Say("and can't use them", Result != 0, Result);
    Result = Primary(Two, &Other, 0);
    Say("but has room for its own", !Result, Result);
    Result = KeysInside(One);
    Say("the first still has three", Result == 3, Result);
    for (Index = Result = 0; Index < 3; Index++) Result |= ReadPublic(One, Key[Index]);
    Say("and can use them all", !Result, Result);

    Result = Session(One, &Ses);
    Say("a session", !Result, Result);
    Result = Flush(Two, Ses);
    Say("the other program can't end it", Result != 0, Result);
    New(0x8001, 0x16B); P32(Ses);
    Result = Send(One);
    Say("the first can use it", !Result, Result);
    Result = Flush(One, Ses);
    Say("and end it", !Result, Result);

    New(0x8001, 0x145); P16(0);
    Result = Send(One);
    Say("nobody may switch the TPM off", Result == (UINT32)TPM_E_COMMAND_BLOCKED, Result);
    New(0x8001, 0x17B); P16(16);
    Command[5] = 99;
    AnswerSize = sizeof(Answer);
    Result = Tbsip_Submit_Command(One, 0, 200, Command, Size, Answer, &AnswerSize);
    Say("a command with a wrong length is refused", Result == (UINT32)TBS_E_BAD_PARAMETER, Result);
    AnswerSize = 12; New(0x8001, 0x17B); P16(16); Command[5] = 12;
    Result = Tbsip_Submit_Command(One, 0, 200, Command, Size, Answer, &AnswerSize);
    Say("too little room for the answer is noticed", Result == (UINT32)TBS_E_INSUFFICIENT_BUFFER, Result);

    Thread = CreateThread(NULL, 0, Busy, Two, 0, NULL);
    Result = Busy(One);
    WaitForSingleObject(Thread, INFINITE);
    GetExitCodeThread(Thread, &Code);
    CloseHandle(Thread);
    Say("both at once, 100 questions", !Result && !Code, Result | Code);

    /* Leave without tidying up: a new program must find an empty TPM */
    Tbsip_Context_Close(One);
    Tbsip_Context_Close(Two);
    Tbsi_Context_Create((void *)&Params, &One);
    for (Index = Result = 0; Index < 6; Index++)
    {
        Result |= Session(One, &Ses);
        Tbsip_Context_Close(One);
        Tbsi_Context_Create((void *)&Params, &One);
    }
    Result |= Primary(One, &Key[0], 0) | Primary(One, &Key[1], 0) | Primary(One, &Key[2], 0);
    Say("nothing stays behind when a program ends", !Result, Result);
    Flush(One, Key[2]);

    /* Cancel while the TPM looks for the large prime numbers of an RSA key */
    Started = CreateEventW(NULL, TRUE, FALSE, NULL);
    Time = GetTickCount();
    Result = Primary(One, &Key[2], 1);
    Time = GetTickCount() - Time;
    Say("an RSA key", !Result, Time);
    Flush(One, Key[2]);
    New(0x8002, 0x131); P32(0x40000001); EmptyPassword(); P16(4); P16(0); P16(0);
    P16(26); P16(1); P16(0xB); P32(0x30072); P16(0); P16(6); P16(128); P16(0x43); P16(0x10); P16(2048); P32(0); P16(0);
    P16(0); P32(0);
    Index = Size; Size = 2; P32(Index);
    Thread = CreateThread(NULL, 0, LongOne, One, 0, NULL);
    WaitForSingleObject(Started, INFINITE);
    Sleep(20);
    Result = Tbsip_Cancel_Commands(One);
    WaitForSingleObject(Thread, INFINITE);
    GetExitCodeThread(Thread, &Code);
    Say("cancel (0: was faster, 0x909: cancelled)", !Result && (Code == 0 || Code == 0x909), Code);
    New(0x8001, 0x17B); P16(16);
    Result = Send(One);
    Say("the TPM is fine afterwards", !Result, Result);
    Say("close", !Tbsip_Context_Close(One), 0);

Done:
    Say(Bad ? "SOMETHING FAILED" : "ALL GOOD", !Bad, Bad);
    return Bad;
}
