/*
 * PROJECT:     PawOS Setup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What stands behind the Setup window when there is no desktop
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Every call may come from any thread, and does nothing when the stage isn't there.
 */

#pragma once

/* The steps, on the left from top to bottom */
#define STAGE_READY     0
#define STAGE_WHERE     1
#define STAGE_COPY      2
#define STAGE_YOURS     3
#define STAGE_DONE      4   /* all of them have their tick */

/* Fills the screen. FALSE if that can't be done; Setup works without it. */
BOOL StageCreate(HINSTANCE hInstance);
void StageDestroy(void);

/* Once, when the wizard's window is there: moves it beside the steps, and below the pictures while there are any */
void StagePlaceWindow(HWND hwndWizard);

void StageSetStep(INT Step);

/* While files are copied. The first call brings the pictures, 100 or StageSetStep() takes them away. */
void StageSetProgress(INT Percent);
