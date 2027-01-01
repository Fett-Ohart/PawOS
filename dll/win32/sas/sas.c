/*
 * PROJECT:     PawOS sas.dll
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Lets remote control programs ask for Ctrl+Alt+Del
 *
 * Windows ignores the request unless an administrator has allowed it by policy.
 * PawOS always ignores it: only the keyboard brings up the security window.
 */

#include <windef.h>
#include <winbase.h>

VOID WINAPI SendSAS(BOOL AsUser)
{
    OutputDebugStringA("SendSAS: programs may not press Ctrl+Alt+Del\n");
}
