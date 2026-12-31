/*
 * PROJECT:     PawOS Disk Defragmenter
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The command "defrag", with the switches it has in Windows XP
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "engine.h"

#include <stdio.h>
#include <stdlib.h>
#include <wincon.h>
#include <strsafe.h>

static DEFRAG g_Job;

static BOOL WINAPI
OnBreak(DWORD Type)
{
    g_Job.Stop = TRUE; /* finishes the move that is under way, then ends */
    return TRUE;
}

static int
Usage(void)
{
    wprintf(L"Usage: defrag <volume> [-a] [-v]\n"
            L"  volume  drive letter, for example C:\n"
            L"  -a      analyze only\n"
            L"  -v      say more\n\n"
            L"Hard drives: puts files back in one piece. SSDs: only tells the drive which\n"
            L"room is free, never moves a file, and does nothing if there's nothing to do.\n");
    return 1;
}

int
wmain(int argc, WCHAR **argv)
{
    static const PCWSTR Kinds[] = { L"unknown", L"hard drive", L"SSD" };
    BOOL Verbose = FALSE;
    WCHAR Letter = 0, Text[512], Size[32];
    PCWSTR Why;
    ULONG i;
    int a;

    if (!Defrag_Init(&g_Job))
        return 2;
    g_Job.Kind = JOB_DEFRAGMENT;
    for (a = 1; a < argc; a++)
    {
        if (!lstrcmpiW(argv[a], L"-a") || !lstrcmpiW(argv[a], L"/a"))
            g_Job.Kind = JOB_ANALYZE;
        else if (!lstrcmpiW(argv[a], L"-v") || !lstrcmpiW(argv[a], L"/v"))
            Verbose = TRUE;
        else if (!lstrcmpiW(argv[a], L"-f") || !lstrcmpiW(argv[a], L"/f"))
            continue; /* XP: also with little free room. We always look for ourselves. */
        else if (argv[a][0] && argv[a][1] == L':' && !Letter)
            Letter = argv[a][0];
        else
            return Usage();
    }
    if (!Letter)
        return Usage();
    if (!Volume_Query(Letter, &g_Job.Volume))
    {
        wprintf(L"There is no drive %c: that can be looked at.\n", Letter);
        return 2;
    }

    wprintf(L"Drive %c: %s, %s\n", g_Job.Volume.Letter, g_Job.Volume.FsName, Kinds[g_Job.Volume.Kind]);
    Why = Volume_WhyNot(&g_Job.Volume, g_Job.Kind);
    if (Why)
    {
        wprintf(L"%s\n", Why);
        return 3;
    }

    SetConsoleCtrlHandler(OnBreak, TRUE);
    Defrag_Run(&g_Job);
    Defrag_Summary(&g_Job, Text, _countof(Text));
    wprintf(L"%s\n", Text);

    if (Verbose)
    {
        const STATS *Stats = &g_Job.Stats;

        wprintf(L"files %I64u, in pieces %I64u (%I64u pieces), shared %I64u (%I64u in pieces), no room %I64u, skipped %I64u\n",
                Stats->Files, Stats->BrokenFiles, Stats->BrokenPieces, Stats->SharedFiles, Stats->SharedBroken, Stats->NoRoomFiles, Stats->Skipped);
        wprintf(L"joined %I64u, packed %I64u, moved %I64u bytes, cleaned %I64u bytes, largest gap %I64u bytes\n",
                Stats->Joined, Stats->Packed, Stats->MovedBytes, Stats->Cleaned, Stats->LargestFree);
        for (i = 0; i < g_Job.WorstCount; i++)
        {
            Defrag_SizeText(g_Job.Worst[i].Bytes, Size, _countof(Size));
            wprintf(L"%6lu pieces  %s  %s\n", g_Job.Worst[i].Pieces, Size, g_Job.Worst[i].Path);
        }
    }
    return g_Job.Result == RESULT_FAILED ? 2 : 0;
}
