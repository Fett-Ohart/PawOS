/*
 * PROJECT:     PawOS Updates
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Start
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * pawupdate            the window
 * pawupdate /quiet     looks, and only shows the window if there is something new. The kit starts this once a week, if the
 *                      user has switched that on
 * pawupdate /from D:\update
 *                      takes the update in that folder, without a window and without questions, and gets it ready for the
 *                      next shutdown. For test PCs. Ends with 0 if it is ready, 9 if this PawOS is as new, else a PE_ERROR
 * pawupdate /lists     gets the newest signed lists for Paw Guard, see Lists_Run()
 * pawupdate /service   the service
 * pawupdate /step      while the PC shuts down, from winlogon
 */

#include "pawupdate.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR line, int show)
{
    if (wcsstr(line, L"/service"))
        return Service_Run();
    if (wcsstr(line, L"/step"))
        return Step_Run();
    if (LPCWSTR from = wcsstr(line, L"/from "))
        return From_Run(from + 6);
    if (wcsstr(line, L"/lists"))
        return Lists_Run();
    return Window_Run(hInstance, show, wcsstr(line, L"/quiet") != NULL);
}
