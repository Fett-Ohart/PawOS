/*
 * PROJECT:     PawOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Sound for the full color boot animation
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

/* Starts the sound and returns at once. Without a sound chip it knows, nothing happens. */
VOID SndBegin(_In_opt_ PVOID Data);
