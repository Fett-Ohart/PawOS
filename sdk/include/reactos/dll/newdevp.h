/*
 * newdevp.h
 *
 * Private header for newdev.dll
 *
 */

#ifndef __NEWDEVP__H
#define __NEWDEVP__H

#ifdef __cplusplus
extern "C" {
#endif

BOOL
WINAPI
DevInstallW(
    IN HWND hWndParent,
    IN HINSTANCE hInstance,
    IN LPCWSTR InstanceId,
    IN INT Show);

BOOL
WINAPI
InstallDevInst(
    IN HWND hWndParent,
    IN LPCWSTR InstanceId,
    IN BOOL bUpdate,
    OUT LPDWORD lpReboot);

BOOL
WINAPI
InstallDevInstEx(
    IN HWND hWndParent,
    IN LPCWSTR InstanceId,
    IN BOOL bUpdate,
    OUT LPDWORD lpReboot,
    IN DWORD Unknown);

/* PawOS: whose driver a device uses, see pawdriver.h */
DWORD
WINAPI
PawDriverState(
    IN LPCWSTR InstanceId);

BOOL
WINAPI
PawUseDriver(
    IN LPCWSTR InstanceId,
    IN BOOL Ours,
    OUT PBOOL NeedReboot);

/* PawOS: looks for new devices, and installs what there is for each one without a driver */
BOOL WINAPI
PawInstallMissingDrivers(
    IN HWND hwndParent OPTIONAL,
    OUT PDWORD Found,
    OUT PDWORD Missing,
    OUT PBOOL NeedReboot);

#ifdef __cplusplus
}
#endif

#endif /* __NEWDEVP__H */
