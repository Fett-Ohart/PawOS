/*
 * PROJECT:     PawOS pretend CD drives
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The drive itself: answers the commands a CD/DVD drive gets.
 *              Written after the public MMC, SPC and SBC standards.
 */

#include "pawdisc.h"

#define NDEBUG
#include <debug.h>

#define CD_SECTORS  (100 * 60 * 75)     /* more than the longest CD holds: then it's a DVD */
#define DVD_SECTORS 4173824             /* more than two layers of a DVD: then it's a Blu-ray */

#define PROFILE_CD  0x0008
#define PROFILE_DVD 0x0010
#define PROFILE_BD  0x0040

/* sense key, additional code, qualifier */
#define S_OK_          0
#define S_BAD_COMMAND  0x052000
#define S_BAD_FIELD    0x052400
#define S_BAD_ADDRESS  0x052100
#define S_WRONG_DISC   0x053002
#define S_LOCKED_IN    0x055302
#define S_READ_ERROR   0x031100
#define S_READ_ONLY    0x072700

static ULONG Get16(const UCHAR *p) { return p[0] << 8 | p[1]; }
static ULONG Get24(const UCHAR *p) { return p[0] << 16 | p[1] << 8 | p[2]; }
static ULONG Get32(const UCHAR *p) { return (ULONG)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void Put16(UCHAR *p, ULONG v) { p[0] = (UCHAR)(v >> 8); p[1] = (UCHAR)v; }
static void Put24(UCHAR *p, ULONG v) { p[0] = (UCHAR)(v >> 16); p[1] = (UCHAR)(v >> 8); p[2] = (UCHAR)v; }
static void Put32(UCHAR *p, ULONG v) { Put16(p, v >> 16); Put16(p + 2, v); }

static ULONG Profile(DISC *d)
{
    return d->Sectors <= CD_SECTORS ? PROFILE_CD : d->Sectors <= DVD_SECTORS ? PROFILE_DVD : PROFILE_BD;
}

/* An address on the disc, as a number or as minute, second, frame */
static void PutAddress(UCHAR *p, ULONG Sector, BOOLEAN Msf)
{
    if (!Msf) { Put32(p, Sector); return; }
    Sector += 150;
    p[0] = 0;
    p[1] = (UCHAR)min(Sector / (60 * 75), 255);
    p[2] = (UCHAR)(Sector / 75 % 60);
    p[3] = (UCHAR)(Sector % 75);
}

void FillInquiry(PINQUIRYDATA i)
{
    RtlZeroMemory(i, INQUIRYDATABUFFERSIZE);
    i->DeviceType = READ_ONLY_DIRECT_ACCESS_DEVICE;
    i->RemovableMedia = 1;
    i->Versions = 5;
    i->ResponseDataFormat = 2;
    i->AdditionalLength = INQUIRYDATABUFFERSIZE - 5;
    RtlCopyMemory(i->VendorId, "PawOS   ", 8);
    RtlCopyMemory(i->ProductId, "Virtual DVD-ROM ", 16);
    RtlCopyMemory(i->ProductRevisionLevel, "1.0 ", 4);
}

static ULONG Inquiry(DISC *d, const UCHAR *c, UCHAR *a)
{
    if (!(c[1] & 1))
    {
        if (c[2]) return 0;
        FillInquiry((PINQUIRYDATA)a);
        return INQUIRYDATABUFFERSIZE;
    }
    a[0] = READ_ONLY_DIRECT_ACCESS_DEVICE;
    a[1] = c[2];
    switch (c[2])
    {
    case 0x00: /* which pages there are */
        a[3] = 3; a[4] = 0x00; a[5] = 0x80; a[6] = 0x83;
        return 7;
    case 0x80: /* serial number */
        a[3] = 8;
        RtlCopyMemory(a + 4, "PAWDISC", 7);
        a[11] = (UCHAR)('0' + d->Slot);
        return 12;
    case 0x83: /* a name of its own: "PawOS   " and the number of the drive */
        a[3] = 4 + 12;
        a[4] = 2; a[5] = 1; a[7] = 12;
        RtlCopyMemory(a + 8, "PawOS   ", 8);
        Put32(a + 16, d->Slot);
        return 20;
    }
    return 0;
}

static ULONG Toc(DISC *d, const UCHAR *c, UCHAR *a, ULONG *Sense)
{
    BOOLEAN Msf = (c[1] & 2) != 0;
    UCHAR Format = c[2] & 15, From = c[6];
    ULONG n = 4;

    if (!Format) Format = c[9] >> 6; /* where old programs put it */
    switch (Format)
    {
    case 0: /* one data track, and the end of the disc */
        if (From > 1 && From != 0xAA) { *Sense = S_BAD_FIELD; return 0; }
        a[2] = a[3] = 1;
        if (From <= 1) { a[n + 1] = 0x14; a[n + 2] = 1; PutAddress(a + n + 4, 0, Msf); n += 8; }
        a[n + 1] = 0x14; a[n + 2] = 0xAA; PutAddress(a + n + 4, d->Sectors, Msf); n += 8;
        break;
    case 1: /* the last session is the first */
        a[2] = a[3] = 1;
        a[5] = 0x14; a[6] = 1; PutAddress(a + 8, 0, Msf);
        n = 12;
        break;
    case 2: /* the same as it stands in the lead-in */
    {
        static const UCHAR Points[] = { 0xA0, 0xA1, 0xA2, 1 };
        ULONG i;
        if (Profile(d) != PROFILE_CD) { *Sense = S_BAD_FIELD; return 0; }
        a[2] = a[3] = 1;
        for (i = 0; i < 4; i++, n += 11)
        {
            a[n] = 1; a[n + 1] = 0x14; a[n + 3] = Points[i];
            if (Points[i] == 0xA0 || Points[i] == 0xA1) a[n + 8] = 1;
            else { UCHAR m[4]; PutAddress(m, Points[i] == 1 ? 0 : d->Sectors, TRUE); a[n + 8] = m[1]; a[n + 9] = m[2]; a[n + 10] = m[3]; }
        }
        break;
    }
    default:
        *Sense = S_BAD_FIELD;
        return 0;
    }
    Put16(a, n - 2);
    return n;
}

static ULONG AddFeature(UCHAR *a, ULONG n, ULONG Code, UCHAR Flags, const UCHAR *Extra, UCHAR Size, const UCHAR *c)
{
    ULONG First = Get16(c + 2), Which = c[1] & 3;

    if (Which == 2 ? Code != First : Code < First) return n;
    if (Which == 1 && !(Flags & 1)) return n; /* only what works with this disc */
    Put16(a + n, Code);
    a[n + 2] = Flags; /* version << 2 | always there << 1 | works now */
    a[n + 3] = Size;
    if (Size) RtlCopyMemory(a + n + 4, Extra, Size);
    return n + 4 + Size;
}

static ULONG Configuration(DISC *d, const UCHAR *c, UCHAR *a)
{
    static const ULONG Known[] = { PROFILE_BD, PROFILE_DVD, PROFILE_CD };
    static const UCHAR Core[8] = { 0, 0, 0, 1 /* SCSI */, 1 }, Morphing[4] = { 2 };
    static const UCHAR Removable[4] = { 0x29 /* a tray that can eject and be locked */ };
    static const UCHAR Readable[8] = { 0, 0, SECTOR >> 8, 0, 0, 16, 0, 0 };
    UCHAR Profiles[12] = { 0 };
    ULONG n = 8, i, p = Profile(d);

    Put16(a + 6, p);
    for (i = 0; i < 3; i++) { Put16(Profiles + i * 4, Known[i]); Profiles[i * 4 + 2] = Known[i] == p; }
    n = AddFeature(a, n, 0x0000, 0x03, Profiles, 12, c);
    n = AddFeature(a, n, 0x0001, 0x0B, Core, 8, c);
    n = AddFeature(a, n, 0x0002, 0x07, Morphing, 4, c);
    n = AddFeature(a, n, 0x0003, 0x0B, Removable, 4, c);
    n = AddFeature(a, n, 0x0010, 0x01, Readable, 8, c);
    n = AddFeature(a, n, 0x001D, 0x01, NULL, 0, c);                          /* several kinds of discs */
    n = AddFeature(a, n, 0x001E, p == PROFILE_CD ? 0x09 : 0x08, (const UCHAR *)"\0\0\0", 4, c);
    n = AddFeature(a, n, 0x001F, p == PROFILE_DVD ? 0x01 : 0x00, NULL, 0, c);
    n = AddFeature(a, n, 0x0100, 0x03, NULL, 0, c);                          /* power */
    n = AddFeature(a, n, 0x0105, 0x03, NULL, 0, c);                          /* time limits */
    Put32(a, n - 4);
    return n;
}

static ULONG ModePages(DISC *d, UCHAR Page, UCHAR *a)
{
    ULONG n = 0;

    if (Page == 0x01 || Page == 0x3F) /* what to do about read errors */
    {
        a[n] = 0x01; a[n + 1] = 10; a[n + 3] = 1;
        n += 12;
    }
    if (Page == 0x0E || Page == 0x3F) /* music: both speakers */
    {
        a[n] = 0x0E; a[n + 1] = 14; a[n + 2] = 4; a[n + 8] = 1; a[n + 9] = 0xFF; a[n + 10] = 2; a[n + 11] = 0xFF;
        n += 16;
    }
    if (Page == 0x1A || Page == 0x3F) /* never goes to sleep */
    {
        a[n] = 0x1A; a[n + 1] = 10;
        n += 12;
    }
    if (Page == 0x2A || Page == 0x3F) /* what the drive can do */
    {
        a[n] = 0x2A; a[n + 1] = 20;
        a[n + 2] = 0x3B;        /* reads CD-R, CD-RW, DVD-ROM, DVD-R */
        a[n + 4] = 0x70;
        a[n + 6] = 0x29 | (d->Locked ? 2 : 0);
        Put16(a + n + 8, 8467);  /* 48 times the speed of a CD */
        Put16(a + n + 12, 512);
        Put16(a + n + 14, 8467);
        n += 22;
    }
    return n;
}

static ULONG DvdStructure(DISC *d, const UCHAR *c, UCHAR *a, ULONG *Sense)
{
    if (Profile(d) != PROFILE_DVD) { *Sense = S_WRONG_DISC; return 0; }
    if (c[6] && c[7] != 1) { *Sense = S_BAD_FIELD; return 0; }
    switch (c[7])
    {
    case 0: /* the disc: one long layer, as far as anybody can tell from an image */
        Put16(a, 2 + 2048);
        a[4] = 0x01;
        a[5] = 0x0F;
        a[6] = 0x01;
        Put24(a + 9, 0x30000);
        Put24(a + 13, 0x30000 + d->Sectors - 1);
        return 4 + 2048;
    case 1: /* not encrypted, plays everywhere */
        Put16(a, 2 + 4);
        return 8;
    }
    *Sense = S_BAD_FIELD;
    return 0;
}

/* Reads from the image. The end of a half sector at the end is zeros */
static ULONG Read(DISC *d, ULONG Sector, ULONG Count, PUCHAR To)
{
    LARGE_INTEGER At;
    ULONG Want = Count * SECTOR, Have;
    IO_STATUS_BLOCK Io;
    NTSTATUS Status;

    At.QuadPart = (ULONGLONG)Sector * SECTOR;
    Have = (ULONG)min((ULONGLONG)Want, d->Size - At.QuadPart);
    Status = ZwReadFile(d->File, NULL, NULL, NULL, &Io, To, Have, &At, NULL);
    if (Status == STATUS_PENDING) /* the file was opened for overlapped reading */
    {
        KeWaitForSingleObject(&d->FileObject->Event, Executive, KernelMode, FALSE, NULL);
        Status = Io.Status;
    }
    if (!NT_SUCCESS(Status) || Io.Information != Have)
    {
        DPRINT1("Can't read the image at %I64x: %lx\n", At.QuadPart, Status);
        return S_READ_ERROR;
    }
    RtlZeroMemory(To + Have, Want - Have);
    return S_OK_;
}

static ULONG ReadSectors(DISC *d, ULONG Sector, ULONG Count, PUCHAR Data, PULONG Room)
{
    if (Sector > d->Sectors || Count > d->Sectors - Sector) return S_BAD_ADDRESS;
    if (Count > *Room / SECTOR) return S_BAD_FIELD;
    *Room = Count * SECTOR;
    return Count ? Read(d, Sector, Count, Data) : S_OK_;
}

/* READ CD: only the 2048 bytes of each sector, an ISO image has nothing else */
static ULONG ReadCd(DISC *d, ULONG Sector, ULONG Count, UCHAR Type, UCHAR Parts, UCHAR Sub, PUCHAR Data, PULONG Room)
{
    if (Profile(d) != PROFILE_CD) return S_WRONG_DISC;
    Type = Type >> 2 & 7;
    if ((Type != 0 && Type != 2) || (Sub & 7)) return S_BAD_FIELD;
    if (!(Parts & 0xF8)) { *Room = 0; return S_OK_; }
    if ((Parts & 0xFE) != 0x10) return S_BAD_FIELD;
    return ReadSectors(d, Sector, Count, Data, Room);
}

static ULONG FromMsf(const UCHAR *p) { return (p[0] * 60 + p[1]) * 75 + p[2] - 150; }

void RunSrb(DISC *d, PSCSI_REQUEST_BLOCK Srb, PUCHAR Data, BOOLEAN *Eject)
{
    const UCHAR *c = Srb->Cdb;
    ULONG Sense = S_OK_, n = 0, Limit = MAXULONG, Room = Data ? Srb->DataTransferLength : 0;
    BOOLEAN Direct = FALSE; /* the answer is in Data already, Room says how much */
    PUCHAR a = NULL;

    /* Short answers are put together here first, because programs ask for parts of them */
    #define SMALL 2560
    switch (c[0])
    {
    case SCSIOP_TEST_UNIT_READY:
    case SCSIOP_REZERO_UNIT:
    case SCSIOP_SEEK6:
    case SCSIOP_SEEK:
    case SCSIOP_VERIFY6:
    case SCSIOP_VERIFY:
    case SCSIOP_SYNCHRONIZE_CACHE:
    case SCSIOP_SET_CD_SPEED:
    case SCSIOP_STOP_PLAY_SCAN:
        break;

    case SCSIOP_MEDIUM_REMOVAL:
        d->Locked = c[4] & 1;
        break;

    case SCSIOP_START_STOP_UNIT:
        if (c[4] >> 4 || (c[4] & 3) != 2) break; /* spinning up and down, closing the tray */
        if (d->Locked) Sense = S_LOCKED_IN;
        else *Eject = TRUE;
        break;

    case SCSIOP_READ6:
        n = c[4] ? c[4] : 256;
        Sense = ReadSectors(d, Get24(c + 1) & 0x1FFFFF, n, Data, &Room);
        Direct = TRUE;
        break;
    case SCSIOP_READ:
        Sense = ReadSectors(d, Get32(c + 2), Get16(c + 7), Data, &Room);
        Direct = TRUE;
        break;
    case SCSIOP_READ12:
        Sense = ReadSectors(d, Get32(c + 2), Get32(c + 6), Data, &Room);
        Direct = TRUE;
        break;
    case SCSIOP_READ16:
        Sense = Get32(c + 2) ? S_BAD_ADDRESS : ReadSectors(d, Get32(c + 6), Get32(c + 10), Data, &Room);
        Direct = TRUE;
        break;
    case SCSIOP_READ_CD:
        Sense = ReadCd(d, Get32(c + 2), Get24(c + 6), c[1], c[9], c[10], Data, &Room);
        Direct = TRUE;
        break;
    case SCSIOP_READ_CD_MSF:
    {
        ULONG From = FromMsf(c + 3), To = FromMsf(c + 6);
        Sense = To < From ? S_BAD_FIELD : ReadCd(d, From, To - From, c[1], c[9], c[10], Data, &Room);
        Direct = TRUE;
        break;
    }

    case SCSIOP_WRITE6:
    case SCSIOP_WRITE:
    case SCSIOP_WRITE12:
    case SCSIOP_WRITE16:
    case SCSIOP_FORMAT_UNIT:
    case 0xA1: /* BLANK */
        Sense = S_READ_ONLY;
        break;

    case SCSIOP_REQUEST_SENSE:
    case SCSIOP_INQUIRY:
    case SCSIOP_MODE_SENSE:
    case SCSIOP_MODE_SENSE10:
    case SCSIOP_READ_CAPACITY:
    case SCSIOP_READ_TOC:
    case SCSIOP_READ_SUB_CHANNEL:
    case SCSIOP_GET_CONFIGURATION:
    case SCSIOP_GET_EVENT_STATUS:
    case SCSIOP_READ_DISK_INFORMATION:
    case SCSIOP_READ_TRACK_INFORMATION:
    case SCSIOP_READ_DVD_STRUCTURE:
    case SCSIOP_MECHANISM_STATUS:
        a = ExAllocatePoolWithTag(PagedPool, SMALL, TAG);
        if (!a) { Srb->SrbStatus = SRB_STATUS_ERROR; Srb->DataTransferLength = 0; return; }
        RtlZeroMemory(a, SMALL);
        break;

    default:
        DPRINT("Command %02x isn't known\n", c[0]);
        Sense = S_BAD_COMMAND;
    }

    if (a) switch (c[0])
    {
    case SCSIOP_REQUEST_SENSE: /* nothing ever waits here, each error goes out with its command */
        a[0] = 0x70; a[7] = 10;
        n = 18; Limit = c[4];
        break;
    case SCSIOP_INQUIRY:
        n = Inquiry(d, c, a); Limit = Get16(c + 3);
        if (!n) Sense = S_BAD_FIELD;
        break;
    case SCSIOP_MODE_SENSE:
        n = ModePages(d, c[2] & 0x3F, a + 4); Limit = c[4];
        if (!n) { Sense = S_BAD_FIELD; break; }
        n += 4;
        a[0] = (UCHAR)(n - 1);
        break;
    case SCSIOP_MODE_SENSE10:
        n = ModePages(d, c[2] & 0x3F, a + 8); Limit = Get16(c + 7);
        if (!n) { Sense = S_BAD_FIELD; break; }
        n += 8;
        Put16(a, n - 2);
        break;
    case SCSIOP_READ_CAPACITY:
        Put32(a, d->Sectors - 1);
        Put32(a + 4, SECTOR);
        n = 8;
        break;
    case SCSIOP_READ_TOC:
        n = Toc(d, c, a, &Sense); Limit = Get16(c + 7);
        break;
    case SCSIOP_READ_SUB_CHANNEL:
        a[1] = 0x15; /* no music playing */
        n = 4; Limit = Get16(c + 7);
        if ((c[2] & 0x40) && c[3] == 1)
        {
            a[3] = 12; a[4] = 1; a[5] = 0x14; a[6] = a[7] = 1;
            PutAddress(a + 8, 0, (c[1] & 2) != 0);
            PutAddress(a + 12, 0, (c[1] & 2) != 0);
            n = 16;
        }
        else if (c[2] & 0x40) { a[3] = 20; a[4] = c[3]; n = 24; } /* no catalog number */
        break;
    case SCSIOP_GET_CONFIGURATION:
        n = Configuration(d, c, a); Limit = Get16(c + 7);
        break;
    case SCSIOP_GET_EVENT_STATUS:
        if (!(c[1] & 1)) { Sense = S_BAD_FIELD; break; } /* only for who doesn't wait */
        Limit = Get16(c + 7);
        a[3] = 0x10;                     /* only news about the disc */
        if (c[4] & 0x10) { a[1] = 6; a[2] = 4; a[5] = 2; n = 8; } /* no news, disc is in */
        else { a[1] = 2; a[2] = 0x80; n = 4; }
        break;
    case SCSIOP_READ_DISK_INFORMATION:
        Put16(a, 32);
        a[2] = 0x0E;                     /* finished, nothing can be added */
        a[3] = a[4] = a[5] = a[6] = 1;
        a[7] = 0x20;
        Put32(a + 16, 0xFFFFFFFF);
        Put32(a + 20, 0xFFFFFFFF);
        n = 34; Limit = Get16(c + 7);
        break;
    case SCSIOP_READ_TRACK_INFORMATION:
        Put16(a, 34);
        a[2] = a[3] = 1;
        a[5] = 4; a[6] = 1;
        Put32(a + 24, d->Sectors);
        n = 36; Limit = Get16(c + 7);
        break;
    case SCSIOP_READ_DVD_STRUCTURE:
        n = DvdStructure(d, c, a, &Sense); Limit = Get16(c + 8);
        break;
    case SCSIOP_MECHANISM_STATUS:
        a[5] = 1;
        n = 8; Limit = Get16(c + 8);
        break;
    }

    if (Sense) Room = 0;
    else if (a)
    {
        n = min(min(n, Limit), Room);
        if (n) RtlCopyMemory(Data, a, n);
        Room = n;
    }
    else if (!Direct) Room = 0;
    if (a) ExFreePoolWithTag(a, TAG);

    if (Sense)
    {
        PSENSE_DATA s = Srb->SenseInfoBuffer;
        Srb->DataTransferLength = 0;
        Srb->ScsiStatus = SCSISTAT_CHECK_CONDITION;
        Srb->SrbStatus = SRB_STATUS_ERROR;
        if (s && !(Srb->SrbFlags & SRB_FLAGS_DISABLE_AUTOSENSE) && Srb->SenseInfoBufferLength >= 14)
        {
            UCHAR b[18] = { 0x70 };
            b[2] = (UCHAR)(Sense >> 16); b[7] = 10; b[12] = (UCHAR)(Sense >> 8); b[13] = (UCHAR)Sense;
            RtlZeroMemory(s, Srb->SenseInfoBufferLength);
            RtlCopyMemory(s, b, min(sizeof(b), Srb->SenseInfoBufferLength));
            Srb->SrbStatus |= SRB_STATUS_AUTOSENSE_VALID;
        }
        return;
    }
    Srb->ScsiStatus = SCSISTAT_GOOD;
    /* less than asked for is a success that is called an overrun */
    Srb->SrbStatus = Room < Srb->DataTransferLength ? SRB_STATUS_DATA_OVERRUN : SRB_STATUS_SUCCESS;
    Srb->DataTransferLength = Room;
}
