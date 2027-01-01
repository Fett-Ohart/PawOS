/*
 * PROJECT:     PawOS driverless printing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The windows behind the Printers folder: print queue, adding a printer, test page
 */

#pragma once

void ShowPrintQueue(HWND hWndParent, LPCWSTR pszPrinter);
void ShowAddPrinter(HWND hWndParent);
BOOL InstallMakerDriver(HWND hWnd, LPCWSTR pszInf, LPCWSTR pszModel, LPCWSTR pszPort, LPCWSTR pszName, BOOL bQuiet);
BOOL ShowPrinterDefaults(HWND hWndParent, LPCWSTR pszPrinter);
BOOL RemovePrinter(HWND hWndParent, LPCWSTR pszPrinter, BOOL bQuiet);
BOOL PrintTestPage(HWND hWndParent, LPCWSTR pszPrinter);
BOOL MakeDefaultPrinter(HWND hWndParent, LPCWSTR pszPrinter);

/* Windows from a DLL look old, whatever the user picked, unless they ask for the new controls */
BOOL BeginModernLook(ULONG_PTR *pCookie);
void EndModernLook(BOOL bBegun, ULONG_PTR Cookie);
