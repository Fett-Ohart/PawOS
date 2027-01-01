/*
 * PROJECT:     ReactOS Task Manager
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Graph Plotting controls.
 * COPYRIGHT:   Copyright 2002 Robert Dickenson <robd@reactos.org>
 *              Copyright 2021 Wu Haotian <rigoligo03@gmail.com>
 *              Copyright 2021 Valerij Zaporogeci <vlrzprgts@gmail.com>
 */

#pragma once

#define NUM_PLOTS    2
#define PLOT_SHIFT   2
#define NO_POINT     0xFF   /* before the Task Manager was started */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _TM_GRAPH_CONTROL
{
    HWND     hWnd;
    PBYTE    PointBuffer;
    UINT32   NumberOfPoints;
    UINT32   CurrIndex;
    BOOL     DrawSecondaryPlot;
}
TM_GRAPH_CONTROL, *PTM_GRAPH_CONTROL;

extern WNDPROC OldGraphCtrlWndProc;
INT_PTR CALLBACK GraphCtrl_WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);

BOOL GraphCtrl_Create(PTM_GRAPH_CONTROL inst, HWND hWnd, BOOL DrawSecondaryPlot);
void GraphCtrl_Dispose(PTM_GRAPH_CONTROL inst);
void GraphCtrl_AddPoint(PTM_GRAPH_CONTROL inst, BYTE val0, BYTE val1);

/* One small graph for every processor, in the place of one big graph */
BOOL ProcessorGraphs_Create(ULONG Count);
void ProcessorGraphs_Dispose(void);
void ProcessorGraphs_AddPoints(void);
void ProcessorGraphs_Draw(HDC hdc, INT cx, INT cy);
BOOL ProcessorGraphs_IsVisible(void);
void ProcessorGraphs_UpdateFrame(HWND hWnd);

#ifdef __cplusplus
}
#endif
