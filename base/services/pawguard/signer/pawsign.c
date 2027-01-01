/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells pawguard.exe whose signature it is
 *
 * Signatures are complicated and made by strangers, so they are read here, in a program without
 * rights, and not in the checker. sign.c does the work.
 */

#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../engines/engine.h"
#include "sign.h"

static
BOOL
Send(unsigned int Verdict, unsigned int Level)
{
    PG_ENGINE_ANSWER Answer;
    DWORD cb;

    memset(&Answer, 0, sizeof(Answer));
    Answer.Verdict = Verdict;
    Answer.Level = Level;
    return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), &Answer, sizeof(Answer), &cb, NULL) && cb == sizeof(Answer);
}

int
main(int argc, char **argv)
{
    const unsigned char *Memory;
    unsigned int Length;
    size_t Size;
    DWORD cb;

    if (argc < 3)
        return 1;
    Size = (size_t)_strtoui64(argv[2], NULL, 10);
    Memory = MapViewOfFile((HANDLE)(ULONG_PTR)_strtoui64(argv[1], NULL, 10), FILE_MAP_READ, 0, 0, Size);
    if (!Memory)
        return 2;
    if (!Send(PG_ENGINE_READY, 0))
        return 4;

    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), &Length, sizeof(Length), &cb, NULL) && cb == sizeof(Length) &&
           Length <= Size)
    {
        const SIGN_ASK *Ask = (const SIGN_ASK*)Memory;
        int Maker = -1;

        if (Length > sizeof(*Ask) && Ask->Magic == SIGN_MAGIC && Ask->Size == Length - sizeof(*Ask))
            Maker = SignFindMaker(Ask, Memory + sizeof(*Ask), _time64(NULL));
        if (!Send(Maker < 0 ? PG_ENGINE_BAD : PG_ENGINE_CLEAN, Maker < 0 ? 0 : Maker))
            return 4;
    }
    return 0;
}
