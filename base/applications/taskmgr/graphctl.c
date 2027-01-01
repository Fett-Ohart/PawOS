/*
 * PROJECT:     ReactOS Task Manager
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Graph Plotting controls.
 * COPYRIGHT:   Copyright 2002 Robert Dickenson <robd@reactos.org>
 *              Copyright 2021 Wu Haotian <rigoligo03@gmail.com>
 *              Copyright 2021 Valerij Zaporogeci <vlrzprgts@gmail.com>
 */

#include "precomp.h"

WNDPROC OldGraphCtrlWndProc;

extern TM_GRAPH_CONTROL PerformancePageCpuUsageHistoryGraph;
extern TM_GRAPH_CONTROL PerformancePageMemUsageHistoryGraph;

BOOL
GraphCtrl_Create(PTM_GRAPH_CONTROL inst, HWND hWnd, BOOL DrawSecondaryPlot)
{
    inst->hWnd = hWnd;
    inst->DrawSecondaryPlot = DrawSecondaryPlot;
    inst->CurrIndex = 0;
    inst->NumberOfPoints = GetSystemMetrics(SM_CXVIRTUALSCREEN) / PLOT_SHIFT;
    inst->PointBuffer = HeapAlloc(GetProcessHeap(), 0, inst->NumberOfPoints * NUM_PLOTS);
    if (!inst->PointBuffer)
        return FALSE;
    FillMemory(inst->PointBuffer, inst->NumberOfPoints * NUM_PLOTS, NO_POINT);
    return TRUE;
}

void
GraphCtrl_Dispose(PTM_GRAPH_CONTROL inst)
{
    PBYTE Points = inst->PointBuffer;

    inst->PointBuffer = NULL;
    if (Points)
        HeapFree(GetProcessHeap(), 0, Points);
}

void
GraphCtrl_AddPoint(PTM_GRAPH_CONTROL inst, BYTE val0, BYTE val1)
{
    UINT Next = (inst->CurrIndex + 1) % inst->NumberOfPoints;

    if (!inst->PointBuffer)
        return;
    inst->PointBuffer[Next] = val0;
    inst->PointBuffer[Next + inst->NumberOfPoints] = val1;
    inst->CurrIndex = Next;
}

static void
GraphCtrl_Draw(PTM_GRAPH_CONTROL inst, HDC hdc, const RECT *Rect)
{
    PAWPLOT Plots[NUM_PLOTS] =
    {
        { inst->PointBuffer, inst->NumberOfPoints, inst->CurrIndex, PawColorCpu, TRUE },
        { inst->PointBuffer + inst->NumberOfPoints, inst->NumberOfPoints, inst->CurrIndex, PawColorKernel, FALSE },
    };

    if (inst == &PerformancePageMemUsageHistoryGraph)
        Plots[0].Color = PawColorMem;
    PawGraph_Draw(hdc, Rect, Plots, inst->DrawSecondaryPlot ? 2 : 1, NULL);
}

/*
 * One small graph for every processor
 */
static struct
{
    ULONG     Count;           /* Number of processors */
    UINT      NumberOfPoints;  /* Points we remember for each */
    UINT      CurrIndex;       /* Newest point */
    PBYTE     Points;          /* For each processor: total, then kernel */
} ProcGraphs;

#define PROC_POINTS(i, Plot) \
    (ProcGraphs.Points + ((i) * NUM_PLOTS + (Plot)) * ProcGraphs.NumberOfPoints)

BOOL
ProcessorGraphs_Create(ULONG Count)
{
    ProcGraphs.NumberOfPoints = GetSystemMetrics(SM_CXVIRTUALSCREEN) / PLOT_SHIFT;
    ProcGraphs.CurrIndex = 0;
    ProcGraphs.Count = 0;
    ProcGraphs.Points = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                  Count * NUM_PLOTS * ProcGraphs.NumberOfPoints);
    if (!ProcGraphs.Points)
        return FALSE;

    FillMemory(ProcGraphs.Points, Count * NUM_PLOTS * ProcGraphs.NumberOfPoints, NO_POINT);
    ProcGraphs.Count = Count;
    return TRUE;
}

void
ProcessorGraphs_Dispose(void)
{
    ProcGraphs.Count = 0;
    if (ProcGraphs.Points)
        HeapFree(GetProcessHeap(), 0, ProcGraphs.Points);
    ProcGraphs.Points = NULL;
}

BOOL
ProcessorGraphs_IsVisible(void)
{
    return TaskManagerSettings.CPUHistory_OneGraphPerCPU && (ProcGraphs.Count > 1);
}

void
ProcessorGraphs_AddPoints(void)
{
    ULONG i;
    UINT Next;

    if (!ProcGraphs.Count)
        return;

    Next = (ProcGraphs.CurrIndex + 1) % ProcGraphs.NumberOfPoints;
    for (i = 0; i < ProcGraphs.Count; i++)
    {
        PerfDataGetProcessorUsageOf(i, PROC_POINTS(i, 0) + Next, PROC_POINTS(i, 1) + Next);
    }
    ProcGraphs.CurrIndex = Next;
}

/* With a graph for every processor, each has a frame of its own instead of one around all */
void
ProcessorGraphs_UpdateFrame(HWND hWnd)
{
    LONG_PTR ExStyle = GetWindowLongPtrW(hWnd, GWL_EXSTYLE) & ~WS_EX_CLIENTEDGE;

    if (!ProcessorGraphs_IsVisible())
        ExStyle |= WS_EX_CLIENTEDGE;
    SetWindowLongPtrW(hWnd, GWL_EXSTYLE, ExStyle);
    SetWindowPos(hWnd, NULL, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RedrawWindow(hWnd, NULL, NULL, RDW_INVALIDATE | RDW_FRAME);
}

/* The number of rows that makes the graphs about one and a half times as wide as they are high */
static INT
ProcessorGraphs_Rows(INT cx, INT cy)
{
    INT Rows, Best = 1, Cols, Wide, High, Off, BestOff = MAXLONG;

    for (Rows = 1; Rows <= (INT)ProcGraphs.Count; Rows++)
    {
        Cols = (ProcGraphs.Count + Rows - 1) / Rows;
        /* No holes, except when a prime number of processors leaves no choice */
        if (ProcGraphs.Count % Rows && ProcGraphs.Count <= 16)
            continue;
        Wide = 2 * cx * Rows;
        High = 3 * cy * Cols;
        Off = MulDiv(max(Wide, High), 100, max(1, min(Wide, High)));
        if (Off < BestOff)
        {
            BestOff = Off;
            Best = Rows;
        }
    }
    return Best;
}

void
ProcessorGraphs_Draw(HDC hdc, INT cx, INT cy)
{
    INT Space = PawUi_Scale(&PawUi, 6), Line = max(1, PawUi_Scale(&PawUi, 1));
    INT Rows = ProcessorGraphs_Rows(cx, cy), Cols = (ProcGraphs.Count + Rows - 1) / Rows;
    HBRUSH FrameBrush = CreateSolidBrush(PawUi.Line);
    WCHAR Name[16];
    RECT Cell, Gap;
    ULONG i;

    for (i = 0; i < (ULONG)(Cols * Rows); i++)
    {
        PAWPLOT Plots[NUM_PLOTS] = {{ 0 }};

        Cell.left = (i % Cols) * (cx + Space) / Cols;
        Cell.right = (i % Cols + 1) * (cx + Space) / Cols - Space;
        Cell.top = (i / Cols) * (cy + Space) / Rows;
        Cell.bottom = (i / Cols + 1) * (cy + Space) / Rows - Space;

        SetRect(&Gap, Cell.right, Cell.top, min(Cell.right + Space, cx), Cell.bottom);
        FillRect(hdc, &Gap, PawUi.FaceBrush);
        SetRect(&Gap, Cell.left, Cell.bottom, min(Cell.right + Space, cx), min(Cell.bottom + Space, cy));
        FillRect(hdc, &Gap, PawUi.FaceBrush);

        if (i >= ProcGraphs.Count)
        {
            FillRect(hdc, &Cell, PawUi.FaceBrush);
            continue;
        }

        if (FrameBrush)
        {
            SetRect(&Gap, Cell.left, Cell.top, Cell.right, Cell.top + Line);
            FillRect(hdc, &Gap, FrameBrush);
            SetRect(&Gap, Cell.left, Cell.bottom - Line, Cell.right, Cell.bottom);
            FillRect(hdc, &Gap, FrameBrush);
            SetRect(&Gap, Cell.left, Cell.top, Cell.left + Line, Cell.bottom);
            FillRect(hdc, &Gap, FrameBrush);
            SetRect(&Gap, Cell.right - Line, Cell.top, Cell.right, Cell.bottom);
            FillRect(hdc, &Gap, FrameBrush);
            InflateRect(&Cell, -Line, -Line);
        }

        Plots[0].Points = PROC_POINTS(i, 0);
        Plots[1].Points = PROC_POINTS(i, 1);
        Plots[0].Count = Plots[1].Count = ProcGraphs.NumberOfPoints;
        Plots[0].Newest = Plots[1].Newest = ProcGraphs.CurrIndex;
        Plots[0].Color = PawColorCpu;
        Plots[1].Color = PawColorKernel;
        Plots[0].Fill = TRUE;

        /* Numbers as in the menu for the affinity: the first one is 0. Only where there is room. */
        wsprintfW(Name, L"%lu", i);
        PawGraph_Draw(hdc, &Cell, Plots, TaskManagerSettings.ShowKernelTimes ? 2 : 1,
                      (Cell.bottom - Cell.top >= PawUi_Scale(&PawUi, 48) &&
                       Cell.right - Cell.left >= PawUi_Scale(&PawUi, 40)) ? Name : NULL);
    }
    if (FrameBrush)
        DeleteObject(FrameBrush);
}

extern HWND hPerformancePageCpuUsageHistoryGraph;
extern HWND hPerformancePageMemUsageHistoryGraph;

INT_PTR CALLBACK
GraphCtrl_WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    PTM_GRAPH_CONTROL graph;

    switch (message)
    {
        case WM_ERASEBKGND:
            return TRUE;
        /*
         *  Filter out mouse  & keyboard messages
         */
        // case WM_APPCOMMAND:
        case WM_CAPTURECHANGED:
        case WM_LBUTTONDBLCLK:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_MBUTTONDBLCLK:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_MOUSEACTIVATE:
        case WM_MOUSEHOVER:
        case WM_MOUSELEAVE:
        case WM_MOUSEMOVE:
        // case WM_MOUSEWHEEL:
        case WM_NCHITTEST:
        case WM_NCLBUTTONDBLCLK:
        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONUP:
        case WM_NCMBUTTONDBLCLK:
        case WM_NCMBUTTONDOWN:
        case WM_NCMBUTTONUP:
        // case WM_NCMOUSEHOVER:
        // case WM_NCMOUSELEAVE:
        case WM_NCMOUSEMOVE:
        case WM_NCRBUTTONDBLCLK:
        case WM_NCRBUTTONDOWN:
        case WM_NCRBUTTONUP:
        // case WM_NCXBUTTONDBLCLK:
        // case WM_NCXBUTTONDOWN:
        // case WM_NCXBUTTONUP:
        case WM_RBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        // case WM_XBUTTONDBLCLK:
        // case WM_XBUTTONDOWN:
        // case WM_XBUTTONUP:
        case WM_ACTIVATE:
        case WM_CHAR:
        case WM_DEADCHAR:
        case WM_GETHOTKEY:
        case WM_HOTKEY:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_KILLFOCUS:
        case WM_SETFOCUS:
        case WM_SETHOTKEY:
        case WM_SYSCHAR:
        case WM_SYSDEADCHAR:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
            return 0;

        case WM_SIZE:
        {
            InvalidateRect(hWnd, NULL, FALSE);

            return 0;
        }

        case WM_PAINT:
        {
            RECT        rcClient;
            HDC         hdc;
            PAINTSTRUCT ps;

            if (hWnd == hPerformancePageCpuUsageHistoryGraph)
                graph = &PerformancePageCpuUsageHistoryGraph;
            else if (hWnd == hPerformancePageMemUsageHistoryGraph)
                graph = &PerformancePageMemUsageHistoryGraph;
            else
                return 0;

            hdc = BeginPaint(hWnd, &ps);
            GetClientRect(hWnd, &rcClient);
            if ((graph == &PerformancePageCpuUsageHistoryGraph) && ProcessorGraphs_IsVisible())
            {
                ProcessorGraphs_Draw(hdc, rcClient.right, rcClient.bottom);
                EndPaint(hWnd, &ps);
                return 0;
            }
            GraphCtrl_Draw(graph, hdc, &rcClient);
            EndPaint(hWnd, &ps);
            return 0;
        }
    }

    /*
     *  We pass on all non-handled messages
     */
    return CallWindowProcW(OldGraphCtrlWndProc, hWnd, message, wParam, lParam);
}
