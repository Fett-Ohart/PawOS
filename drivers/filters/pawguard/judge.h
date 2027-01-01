/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells documents from scrambled data. Knows nothing of the kernel, so it can be tried anywhere.
 */

#pragma once

#define JUDGE_ENOUGH    128     /* bytes, with less nobody can tell */
#define JUDGE_LOOK      4096    /* more than this isn't looked at */
#define JUDGE_HEAD      8192    /* how much of a file's beginning JudgeHead wants */

typedef enum _JUDGE_KIND
{
    KindOther,          /* not a file that people would miss */
    KindDocument,       /* begins with something that gives it away */
    KindText,           /* readable from start to end */
} JUDGE_KIND;

typedef enum _JUDGE_LOOKS
{
    LooksUnknown,       /* too short, or nothing special */
    LooksKnown,         /* begins like a file of a known type */
    LooksEmpty,         /* only zeros, e.g. room that is kept for a download */
    LooksScrambled,     /* every byte is as likely as any other: encrypted */
} JUDGE_LOOKS;

/* Finds the extension of a name. Returns its length without the dot, 0 if there is none */
ULONG JudgeExtension(const WCHAR *Name, ULONG Length, ULONG *Start);
/* What people call the file, by its extension. Length in characters. */
JUDGE_KIND JudgeName(const WCHAR *Name, ULONG Length);
/* By what is in it. bStart: Data is the beginning of the file */
JUDGE_LOOKS JudgeData(const UCHAR *Data, ULONG Length, BOOLEAN bStart);
/* The beginning of a whole file. Also sees through a short note that is put in front of scrambled data. */
JUDGE_LOOKS JudgeHead(const UCHAR *Data, ULONG Length);
/* Plain text or program code, by its first bytes */
BOOLEAN JudgeReadable(const UCHAR *Data, ULONG Length);
