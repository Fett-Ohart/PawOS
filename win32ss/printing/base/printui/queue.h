/*
 * PROJECT:     PawOS driverless printing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The windows behind the Printers folder: print queue, adding a printer, test page
 */

#pragma once

void ShowPrintQueue(HWND hWndParent, LPCWSTR pszPrinter);
void ShowAddPrinter(HWND hWndParent);
BOOL ShowPrinterDefaults(HWND hWndParent, LPCWSTR pszPrinter);
BOOL RemovePrinter(HWND hWndParent, LPCWSTR pszPrinter, BOOL bQuiet);
BOOL PrintTestPage(HWND hWndParent, LPCWSTR pszPrinter);
BOOL MakeDefaultPrinter(HWND hWndParent, LPCWSTR pszPrinter);
