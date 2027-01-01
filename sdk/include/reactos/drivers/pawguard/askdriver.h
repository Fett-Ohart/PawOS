/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     For whoever installs drivers: asks Paw Guard, and through it the user, before a driver goes in
 */

#pragma once

#include <winioctl.h>
#include <drivers/pawguard/pawguard.h>

/*
 * Path is a driver, or the folder a driver package was copied to (with its .inf and .cat). Ask before
 * the driver is registered or started, and hold no locks: this can take as long as a person does.
 *
 * ERROR_SUCCESS          go ahead: all its drivers are known or were just allowed, or there is no guard
 * ERROR_DRIVER_BLOCKED   the user said no, or nobody answered in time. The card stays on the screen; if
 *                        somebody allows the driver later, the next try goes through.
 * ERROR_VIRUS_INFECTED   the scanner found something
 *
 * Only administrators and the system can ask. Nobody else can install drivers anyway.
 */
static
inline
DWORD
PawGuardAskAboutDriver(
    _In_ PCWSTR Path,
    _In_ DWORD dwMilliseconds)
{
    DWORD cb, dwError, dwStart = GetTickCount();
    PPAWGUARD_REPLY Reply;
    PPAWGUARD_CALL Call;
    SIZE_T cch = 0;

    while (Path[cch])
        cch++;
    if (cch >= PAWGUARD_MAX_PATH)
        return ERROR_FILENAME_EXCED_RANGE;
    Call = (PPAWGUARD_CALL)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Call) + sizeof(*Reply));
    if (!Call)
        return ERROR_NOT_ENOUGH_MEMORY;
    Reply = (PPAWGUARD_REPLY)(Call + 1);
    Call->Command = PawGuardAskDriver;
    CopyMemory(Call->Path, Path, cch * sizeof(WCHAR));

    for (;;)
    {
        if (!CallNamedPipeW(PAWGUARD_PIPE_NAME, Call, sizeof(*Call), Reply, sizeof(*Reply), &cb, 5000))
        {
            dwError = GetLastError();
            if (dwError == ERROR_FILE_NOT_FOUND)
            {
                dwError = ERROR_SUCCESS;        /* no guard, nobody to ask */
                break;
            }
            /* It talks to one caller at a time */
            if (dwError != ERROR_PIPE_BUSY && dwError != ERROR_SEM_TIMEOUT)
                break;
        }
        else if (cb != sizeof(*Reply))
        {
            dwError = ERROR_INVALID_DATA;
            break;
        }
        else if (Reply->Error == ERROR_NOT_FOUND && Call->Command == PawGuardDriverAnswer)
        {
            /* Many others asked since then, and ours was forgotten */
            Call->Command = PawGuardAskDriver;
        }
        else if (Reply->Error != ERROR_SUCCESS)
        {
            dwError = Reply->Error;
            break;
        }
        else if (Call->Command == PawGuardAskDriver)
        {
            Call->Command = PawGuardDriverAnswer;
            Call->Id = Reply->Item.Id;
            continue;
        }
        else if (Reply->Value != PAWGUARD_ASK_WAIT)
        {
            dwError = Reply->Value == PAWGUARD_ASK_YES ? ERROR_SUCCESS :
                      Reply->Value == PAWGUARD_ASK_BAD ? ERROR_VIRUS_INFECTED : ERROR_DRIVER_BLOCKED;
            break;
        }

        if (GetTickCount() - dwStart >= dwMilliseconds)
        {
            dwError = ERROR_DRIVER_BLOCKED;
            break;
        }
        Sleep(300);
    }
    HeapFree(GetProcessHeap(), 0, Call);
    return dwError;
}
