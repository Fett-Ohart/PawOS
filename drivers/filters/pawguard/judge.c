/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells documents from scrambled data
 */

#ifdef JUDGE_ALONE
#include JUDGE_ALONE
#else
#include <ntifs.h>
#endif
#include "judge.h"

/* Good encryption gives about 255 here, whatever the length, and hardly ever more than 350.
   The rest is for programs that put a short mark in front. Text gives thousands. */
#define MAX_UNEVEN  420

typedef struct _MARK
{
    UCHAR Offset, Length;
    const char *Bytes;
} MARK;

/* How files of well-known types begin. Packed ones would look scrambled without this. */
static const MARK Marks[] =
{
    { 0, 3, "\xFF\xD8\xFF" },               /* jpg */
    { 0, 4, "\x89PNG" },
    { 0, 4, "GIF8" },
    { 0, 2, "BM" },
    { 0, 4, "II*\0" }, { 0, 4, "MM\0*" },   /* tif and most raw photos */
    { 0, 4, "II+\0" }, { 0, 4, "MM\0+" },
    { 0, 4, "IIRO" }, { 0, 4, "IIU\0" },    /* Olympus, Panasonic */
    { 0, 8, "FUJIFILM" }, { 0, 4, "FOVb" },
    { 0, 4, "RIFF" }, { 0, 4, "RIFX" },     /* wav, avi, webp */
    { 0, 4, "8BPS" },                       /* psd */
    { 0, 4, "%PDF" }, { 0, 4, "%!PS" },
    { 0, 4, "PK\3\4" }, { 0, 4, "PK\5\6" }, /* zip, docx, xlsx, odt, epub */
    { 0, 4, "\xD0\xCF\x11\xE0" },           /* doc, xls, ppt, msg, msi */
    { 0, 5, "{\\rtf" },
    { 0, 4, "Rar!" }, { 0, 6, "7z\xBC\xAF\x27\x1C" },
    { 0, 3, "\x1F\x8B\x08" }, { 0, 3, "BZh" }, { 0, 6, "\xFD" "7zXZ\0" }, { 0, 4, "\x28\xB5\x2F\xFD" },
    { 0, 3, "ID3" }, { 0, 4, "fLaC" }, { 0, 4, "OggS" }, { 0, 4, "MThd" },
    { 4, 4, "ftyp" }, { 4, 4, "moov" }, { 4, 4, "mdat" }, { 4, 4, "wide" }, { 4, 4, "free" }, { 4, 4, "skip" },
    { 0, 4, "\x1A\x45\xDF\xA3" },           /* mkv, webm */
    { 0, 4, "\x30\x26\xB2\x75" },           /* wmv, wma */
    { 0, 4, "\0\0\1\xBA" }, { 0, 4, "\0\0\1\xB3" }, { 0, 3, "FLV" }, { 0, 4, ".RMF" },
    { 0, 4, "!BDN" },                       /* pst, ost */
    { 4, 8, "Standard" },                   /* mdb, accdb */
    { 0, 6, "SQLite" },
    { 0, 4, "\x03\xD9\xA2\x9A" },           /* KeePass */
    { 0, 4, "\0\0\xFE\xFF" }, { 0, 3, "\xEF\xBB\xBF" },
    { 0, 2, "MZ" }, { 0, 4, "\x7F" "ELF" }, { 0, 4, "MSCF" },
    { 0, 4, "AC10" }, { 0, 5, "<?xml" }, { 0, 5, "<html" }, { 0, 4, "<svg" }, { 0, 2, "<!" },
    { 0, 4, "\xC5\xD0\xD3\xC6" },           /* eps */
    { 0, 2, "\xFF\x0A" }, { 0, 8, "\0\0\0\x0CJXL " }, { 0, 4, "MAC " }, { 0, 4, "wvpk" }, { 0, 4, "TTA1" }, { 0, 3, "MP+" },
    { 0, 4, "MPCK" }, { 0, 4, "\x04\x22\x4D\x18" }, { 0, 4, "LZIP" }, { 0, 4, "\x30\x37\x30\x37" },
    { 0, 4, "wOFF" }, { 0, 4, "wOF2" }, { 0, 4, "CWS\x0A" }, { 0, 4, "DDS " },
    { 0, 4, "gimp" }, { 0, 8, "\x89HDF\r\n\x1A\n" }, { 0, 7, "BLENDER" },
    /* More pictures */
    { 4, 4, "jP  " }, { 0, 4, "\xFF\x4F\xFF\x51" }, { 0, 4, "II\xBC\x01" }, { 0, 4, "\x76\x2F\x31\x01" }, { 0, 4, "qoif" },
    { 0, 4, "BPG\xFB" }, { 0, 4, "FLIF" }, { 0, 8, "AT&TFORM" }, { 0, 8, "\x97JB2\r\n\x1A\n" }, { 0, 2, "#?" },
    { 0, 4, "\0\0\1\0" }, { 0, 4, "\0\0\2\0" }, { 0, 4, "icns" }, { 0, 4, "\0MRM" }, { 0, 4, "SIMP" }, { 128, 4, "DICM" },
    { 0, 3, "P4\n" }, { 0, 3, "P5\n" }, { 0, 3, "P6\n" }, { 0, 3, "P7\n" }, { 0, 2, "Pf" }, { 0, 2, "PF" },
    { 0, 3, "\x0A\5\1" }, { 0, 4, "\xB1\x68\xDE\x3A" }, { 0, 4, "\x59\xA6\x6A\x95" }, { 0, 2, "\1\xDA" }, { 0, 2, "\xDA\1" },
    { 0, 8, "\x06\x06\xED\xF5\xD8\x1D\x46\xE5" },   /* InDesign */
    /* More sound and film */
    { 0, 4, "FORM" }, { 0, 4, "caff" }, { 0, 4, ".snd" }, { 0, 5, "#!AMR" }, { 0, 4, "DSD " }, { 0, 4, "FRM8" }, { 0, 4, "OFR " },
    { 0, 4, "RF64" }, { 0, 4, "riff" }, { 0, 2, "\xFF\xF1" }, { 0, 2, "\xFF\xF9" }, { 0, 2, "\x0B\x77" },
    { 0, 4, "\0\0\0\1" }, { 0, 3, "\0\0\1" }, { 0, 3, "\x12\0\x0A" }, { 4, 4, "styp" }, { 4, 4, "moof" }, { 4, 4, "sidx" },
    { 0, 4, "\x64\xA3\1\0" }, { 0, 8, "Creative" }, { 0, 4, ".SoX" }, { 0, 4, "\0\x0ASM" },
    { 0, 4, "\x7F\xFE\x80\1" }, { 0, 4, "ADIF" }, { 0, 4, "IMPM" }, { 0, 8, "Extended" }, { 0, 4, "DKIF" }, { 0, 4, "YUV4" },
    { 0, 4, "\6\x0E\x2B\x34" }, { 0, 4, "nut/" }, { 0, 2, "\x56\xE0" },
    /* More archives, pictures of drives, what programs keep */
    { 0, 2, "\x1F\x9D" }, { 0, 3, "]\0\0" }, { 2, 3, "-lh" }, { 0, 2, "\x60\xEA" }, { 0, 4, "ISc(" }, { 0, 4, "xar!" },
    { 0, 2, "\x78\x9C" }, { 0, 2, "\x78\xDA" }, { 0, 2, "\x78\1" }, { 0, 2, "\x78\x5E" }, { 0, 4, "hsqs" }, { 0, 5, "MSWIM" },
    { 0, 4, "KDMV" }, { 0, 8, "conectix" }, { 0, 8, "vhdxfile" }, { 0, 4, "QFI\xFB" }, { 0, 4, "EVF\x09" }, { 0, 4, "Cr24" },
    { 0, 4, "mozL" }, { 0, 4, "PACK" }, { 0, 4, "\xFFtOc" }, { 0, 6, "\x93NUMPY" }, { 0, 4, "PAR1" }, { 0, 4, "Obj\1" },
    { 0, 6, "ARROW1" }, { 0, 4, "GGUF" }, { 60, 8, "BOOKMOBI" }, { 60, 8, "TEXtREAd" }, { 0, 3, "TPZ" }, { 0, 4, "ITSF" },
    { 0, 4, "ITOL" }, { 0, 4, "\xE4\x52\x5C\x7B" },                                     /* OneNote */
    { 0, 4, "OTTO" }, { 0, 4, "\0\1\0\0" }, { 0, 4, "ttcf" }, { 0, 4, "FWS\x0A" }, { 0, 4, "glTF" }, { 0, 7, "Kaydara" },
    { 0, 8, "3DMetaph" }, { 0, 4, "ply\n" }, { 0, 7, "UnityFS" }, { 0, 4, "\x34\x12\xAA\x55" }, { 0, 4, "BSA\0" }, { 0, 4, "BTDX" },
    { 0, 4, "TES3" }, { 0, 4, "TES4" },
};

static const struct
{
    WCHAR Name[6];
    UCHAR Kind;
} Extensions[] =
{
    { L"txt", KindText }, { L"csv", KindText }, { L"rtf", KindText }, { L"md", KindText }, { L"ics", KindText },
    { L"vcf", KindText }, { L"srt", KindText },
    { L"doc", KindDocument }, { L"docx", KindDocument }, { L"docm", KindDocument }, { L"dot", KindDocument },
    { L"dotx", KindDocument }, { L"xls", KindDocument }, { L"xlsx", KindDocument }, { L"xlsm", KindDocument },
    { L"ppt", KindDocument }, { L"pptx", KindDocument }, { L"pps", KindDocument }, { L"ppsx", KindDocument },
    { L"odt", KindDocument }, { L"ods", KindDocument }, { L"odp", KindDocument }, { L"odg", KindDocument },
    { L"pdf", KindDocument }, { L"epub", KindDocument }, { L"one", KindDocument }, { L"vsd", KindDocument },
    { L"vsdx", KindDocument }, { L"pub", KindDocument },
    { L"jpg", KindDocument }, { L"jpeg", KindDocument }, { L"png", KindDocument }, { L"gif", KindDocument },
    { L"bmp", KindDocument }, { L"tif", KindDocument }, { L"tiff", KindDocument }, { L"webp", KindDocument },
    { L"heic", KindDocument }, { L"cr2", KindDocument }, { L"cr3", KindDocument }, { L"nef", KindDocument },
    { L"arw", KindDocument }, { L"dng", KindDocument }, { L"orf", KindDocument }, { L"rw2", KindDocument },
    { L"raf", KindDocument }, { L"psd", KindDocument }, { L"ai", KindDocument }, { L"xcf", KindDocument },
    { L"svg", KindDocument }, { L"dwg", KindDocument }, { L"blend", KindDocument },
    { L"mp3", KindDocument }, { L"flac", KindDocument }, { L"wav", KindDocument }, { L"ogg", KindDocument },
    { L"m4a", KindDocument }, { L"wma", KindDocument }, { L"mid", KindDocument },
    { L"mp4", KindDocument }, { L"mov", KindDocument }, { L"avi", KindDocument }, { L"mkv", KindDocument },
    { L"wmv", KindDocument }, { L"mpg", KindDocument }, { L"mpeg", KindDocument }, { L"webm", KindDocument },
    { L"m4v", KindDocument }, { L"3gp", KindDocument },
    { L"zip", KindDocument }, { L"7z", KindDocument }, { L"rar", KindDocument },
    { L"eml", KindDocument }, { L"msg", KindDocument }, { L"pst", KindDocument }, { L"ost", KindDocument },
    { L"mdb", KindDocument }, { L"accdb", KindDocument }, { L"kdbx", KindDocument },
};

ULONG
JudgeExtension(const WCHAR *Name, ULONG Length, ULONG *Start)
{
    ULONG i;

    /* Longer ones are names with a dot in them */
    for (i = Length; i > 0 && Length - i < 32 && Name[i - 1] != L'\\'; i--)
    {
        if (Name[i - 1] == L'.')
        {
            *Start = i;
            return Length - i;
        }
    }
    *Start = Length;
    return 0;
}

JUDGE_KIND
JudgeName(const WCHAR *Name, ULONG Length)
{
    ULONG Start, cch = JudgeExtension(Name, Length, &Start), i, n;

    if (cch < 2 || cch > 5)
        return KindOther;
    for (i = 0; i < sizeof(Extensions) / sizeof(Extensions[0]); i++)
    {
        for (n = 0; n < cch; n++)
        {
            WCHAR c = Name[Start + n];
            if (c >= L'A' && c <= L'Z')
                c += L'a' - L'A';
            if (c != Extensions[i].Name[n])
                break;
        }
        if (n == cch && Extensions[i].Name[n] == 0)
            return Extensions[i].Kind;
    }
    return KindOther;
}

static
BOOLEAN
IsMarked(const UCHAR *Data, ULONG Length)
{
    ULONG i, n;

    for (i = 0; i < sizeof(Marks) / sizeof(Marks[0]); i++)
    {
        if (Length < (ULONG)Marks[i].Offset + Marks[i].Length)
            continue;
        for (n = 0; n < Marks[i].Length && Data[Marks[i].Offset + n] == (UCHAR)Marks[i].Bytes[n]; n++);
        if (n == Marks[i].Length)
            return TRUE;
    }
    /* Television: a G every 188 bytes, with a clock in front of each packet on camera cards */
    if (Length > 384 && ((Data[0] == 0x47 && Data[188] == 0x47 && Data[376] == 0x47) ||
                         (Data[4] == 0x47 && Data[196] == 0x47)))
    {
        return TRUE;
    }
    /* Sound without a title in front: eleven bits that are always set, then a version and a layer that exist */
    return Length >= 4 && Data[0] == 0xFF && (Data[1] & 0xE0) == 0xE0 && (Data[1] & 0x18) != 0x08 &&
           (Data[1] & 0x06) != 0 && (Data[2] & 0xF0) != 0xF0 && (Data[2] & 0x0C) != 0x0C;
}

JUDGE_LOOKS
JudgeData(const UCHAR *Data, ULONG Length, BOOLEAN bStart)
{
    USHORT Count[256];
    ULONG i, Sum = 0;

    if (bStart && IsMarked(Data, Length))
        return LooksKnown;

    if (Length > JUDGE_LOOK)
        Length = JUDGE_LOOK;
    for (i = 0; i < Length && Data[i] == 0; i++);
    if (i == Length)
        return LooksEmpty;
    if (Length < JUDGE_ENOUGH)
        return LooksUnknown;

    for (i = 0; i < 256; i++)
        Count[i] = 0;
    for (i = 0; i < Length; i++)
        Count[Data[i]]++;

    /* The chi-squared test against "all the same". 4096 bytes of one value stay below 2^32. */
    for (i = 0; i < 256; i++)
        Sum += (ULONG)Count[i] * Count[i];
    return Sum / Length * 256 + Sum % Length * 256 / Length - Length <= MAX_UNEVEN ? LooksScrambled : LooksUnknown;
}

JUDGE_LOOKS
JudgeHead(const UCHAR *Data, ULONG Length)
{
    JUDGE_LOOKS Looks = JudgeData(Data, Length, TRUE);

    if (Looks == LooksUnknown && Length >= JUDGE_LOOK + JUDGE_ENOUGH &&
        JudgeData(Data + JUDGE_LOOK, Length - JUDGE_LOOK, FALSE) == LooksScrambled)
    {
        return LooksScrambled;
    }
    return Looks;
}

BOOLEAN
JudgeReadable(const UCHAR *Data, ULONG Length)
{
    ULONG i;

    if (Length > 64)
        Length = 64;
    for (i = 0; i < Length; i++)
    {
        if (Data[i] >= 0x7F || (Data[i] < 32 && Data[i] != '\t' && Data[i] != '\r' && Data[i] != '\n'))
            return FALSE;
    }
    return TRUE;
}
