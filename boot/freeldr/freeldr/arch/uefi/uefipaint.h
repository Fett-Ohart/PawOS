/*
 * PROJECT:     FreeLoader UEFI Support
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What people see before the boot animation: a paw that fills up, and sharp text
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */

#pragma once

/* Colors are 0xRRGGBB */
VOID UefiPaintStart(VOID);
VOID UefiPaintPaw(_In_ ULONG Percent);
VOID UefiPaintWaiting(VOID);
VOID UefiPaintHint(_In_ PCWSTR Text);
VOID UefiPaintFadeOut(VOID);

/* Places and sizes are for a 1920x1080 screen until they went through these two */
ULONG UefiPaintY(_In_ ULONG Y);
ULONG UefiPaintSize(_In_ ULONG Size);

BOOLEAN UefiPaintOpenFont(VOID);
VOID UefiPaintCloseFont(VOID);
ULONG UefiPaintText(_In_ ULONG X, _In_ ULONG Y, _In_ ULONG Size, _In_ ULONG Color, _In_ PCWSTR Text);
ULONG UefiPaintCentered(_In_ ULONG Y, _In_ ULONG Size, _In_ ULONG Color, _In_ PCWSTR Text);
VOID UefiPaintMark(_In_ ULONG X, _In_ ULONG Y, _In_ ULONG Size, _In_ ULONG Color);
VOID UefiPaintErase(_In_ ULONG Y, _In_ ULONG Height);
