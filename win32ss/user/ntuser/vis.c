/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Visibility computations
 * FILE:             win32ss/user/ntuser/vis.c
 * PROGRAMMER:       Ge van Geldorp (ge@gse.nl)
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserWinpos);

/* What a window covers. A maximized window is a little bigger than its display,
 * so that its frame can't be seen. That must not show on the display beside it. */
static
VOID
VIS_GetWindowArea(
   PWND Wnd,
   RECTL *prc)
{
   PMONITOR pMonitor;

   *prc = Wnd->rcWindow;
   if ((Wnd->style & (WS_MAXIMIZE | WS_CHILD)) != WS_MAXIMIZE || UserGetSystemMetrics(SM_CMONITORS) < 2)
      return;

   pMonitor = UserMonitorFromRect(prc, MONITOR_DEFAULTTONULL);
   if (pMonitor &&
       pMonitor->rcMonitor.left - prc->left <= UserGetSystemMetrics(SM_CXFRAME) * 2 &&
       pMonitor->rcMonitor.top - prc->top <= UserGetSystemMetrics(SM_CYFRAME) * 2 &&
       prc->right - pMonitor->rcMonitor.right <= UserGetSystemMetrics(SM_CXFRAME) * 2 &&
       prc->bottom - pMonitor->rcMonitor.bottom <= UserGetSystemMetrics(SM_CYFRAME) * 2)
   {
      RECTL_bIntersectRect(prc, prc, &pMonitor->rcMonitor);
   }
}

PREGION FASTCALL
VIS_ComputeVisibleRegion(
   PWND Wnd,
   BOOLEAN ClientArea,
   BOOLEAN ClipChildren,
   BOOLEAN ClipSiblings)
{
   PREGION VisRgn, ClipRgn;
   RECTL rcArea, rcFrame;
   PWND PreviousWindow, CurrentWindow, CurrentSibling;

   if (!Wnd || !(Wnd->style & WS_VISIBLE))
   {
      return NULL;
   }

   VisRgn = NULL;

   if (ClientArea)
   {
      VisRgn = IntSysCreateRectpRgnIndirect(UserGetChildArea(Wnd));
   }
   else
   {
      VIS_GetWindowArea(Wnd, &rcArea);
      VisRgn = IntSysCreateRectpRgnIndirect(&rcArea);
   }

   /*
    * Walk through all parent windows and for each clip the visble region
    * to the parent's client area and exclude all siblings that are over
    * our window.
    */

   PreviousWindow = Wnd;
   CurrentWindow = Wnd->spwndParent;
   while (CurrentWindow)
   {
      if (!VerifyWnd(CurrentWindow))
      {
         ERR("ATM the Current Window or Parent is dead! %p\n",CurrentWindow);
         if (VisRgn)
             REGION_Delete(VisRgn);
         return NULL;
      }

      if (!(CurrentWindow->style & WS_VISIBLE))
      {
         if (VisRgn)
             REGION_Delete(VisRgn);
         return NULL;
      }

      rcArea = *UserGetChildArea(CurrentWindow);
      if (CurrentWindow->style & WS_MAXIMIZE)
      {
         /* What its frame does not show, its children do not show either */
         VIS_GetWindowArea(CurrentWindow, &rcFrame);
         RECTL_bIntersectRect(&rcArea, &rcArea, &rcFrame);
      }
      ClipRgn = IntSysCreateRectpRgnIndirect(&rcArea);
      IntGdiCombineRgn(VisRgn, VisRgn, ClipRgn, RGN_AND);
      REGION_Delete(ClipRgn);

      if ((PreviousWindow->style & WS_CLIPSIBLINGS) ||
          (PreviousWindow == Wnd && ClipSiblings))
      {
         CurrentSibling = CurrentWindow->spwndChild;
         while ( CurrentSibling != NULL &&
                 CurrentSibling != PreviousWindow )
         {
            if ((CurrentSibling->style & WS_VISIBLE) &&
                !(CurrentSibling->ExStyle & WS_EX_TRANSPARENT) &&
                !IntIsLayeredWindow(CurrentSibling))
            {
               VIS_GetWindowArea(CurrentSibling, &rcArea);
               ClipRgn = IntSysCreateRectpRgnIndirect(&rcArea);
               /* Combine it with the window region if available */
               if (CurrentSibling->hrgnClip && !(CurrentSibling->style & WS_MINIMIZE))
               {
                  PREGION SiblingClipRgn = REGION_LockRgn(CurrentSibling->hrgnClip);
                  if (SiblingClipRgn)
                  {
                      REGION_bOffsetRgn(ClipRgn, -CurrentSibling->rcWindow.left, -CurrentSibling->rcWindow.top);
                      IntGdiCombineRgn(ClipRgn, ClipRgn, SiblingClipRgn, RGN_AND);
                      REGION_bOffsetRgn(ClipRgn, CurrentSibling->rcWindow.left, CurrentSibling->rcWindow.top);
                      REGION_UnlockRgn(SiblingClipRgn);
                  }
               }
               if (CurrentSibling->state2 & WNDS2_PAWDESKTOP)
                  IntLiveClip(CurrentSibling, ClipRgn);
               IntGdiCombineRgn(VisRgn, VisRgn, ClipRgn, RGN_DIFF);
               REGION_Delete(ClipRgn);
            }
            CurrentSibling = CurrentSibling->spwndNext;
         }
      }

      /* PawOS: where the desktop icons' window has nothing to show, what lies behind it is seen */
      if (PreviousWindow->state2 & WNDS2_PAWDESKTOP)
         IntLiveClip(PreviousWindow, VisRgn);

      PreviousWindow = CurrentWindow;
      CurrentWindow = CurrentWindow->spwndParent;
   }

   if (ClipChildren)
   {
      CurrentWindow = Wnd->spwndChild;
      while (CurrentWindow)
      {
         if ((CurrentWindow->style & WS_VISIBLE) &&
             !(CurrentWindow->ExStyle & WS_EX_TRANSPARENT) &&
             !IntIsLayeredWindow(CurrentWindow))
         {
            VIS_GetWindowArea(CurrentWindow, &rcArea);
            ClipRgn = IntSysCreateRectpRgnIndirect(&rcArea);
            /* Combine it with the window region if available */
            if (CurrentWindow->hrgnClip && !(CurrentWindow->style & WS_MINIMIZE))
            {
               PREGION CurrentRgnClip = REGION_LockRgn(CurrentWindow->hrgnClip);
               if (CurrentRgnClip)
               {
                   REGION_bOffsetRgn(ClipRgn, -CurrentWindow->rcWindow.left, -CurrentWindow->rcWindow.top);
                   IntGdiCombineRgn(ClipRgn, ClipRgn, CurrentRgnClip, RGN_AND);
                   REGION_bOffsetRgn(ClipRgn, CurrentWindow->rcWindow.left, CurrentWindow->rcWindow.top);
                   REGION_UnlockRgn(CurrentRgnClip);
               }
            }
            if (CurrentWindow->state2 & WNDS2_PAWDESKTOP)
               IntLiveClip(CurrentWindow, ClipRgn);
            IntGdiCombineRgn(VisRgn, VisRgn, ClipRgn, RGN_DIFF);
            REGION_Delete(ClipRgn);
         }
         CurrentWindow = CurrentWindow->spwndNext;
      }
   }

   if (Wnd->hrgnClip && !(Wnd->style & WS_MINIMIZE))
   {
      PREGION WndRgnClip = REGION_LockRgn(Wnd->hrgnClip);
      if (WndRgnClip)
      {
          REGION_bOffsetRgn(VisRgn, -Wnd->rcWindow.left, -Wnd->rcWindow.top);
          IntGdiCombineRgn(VisRgn, VisRgn, WndRgnClip, RGN_AND);
          REGION_bOffsetRgn(VisRgn, Wnd->rcWindow.left, Wnd->rcWindow.top);
          REGION_UnlockRgn(WndRgnClip);
      }
   }

   return VisRgn;
}

VOID FASTCALL
co_VIS_WindowLayoutChanged(
   PWND Wnd,
   PREGION NewlyExposed)
{
   PWND Parent;
   USER_REFERENCE_ENTRY Ref;

   ASSERT_REFS_CO(Wnd);

   Parent = Wnd->spwndParent;
   if(Parent)
   {
       PREGION TempRgn = IntSysCreateRectpRgn(0, 0, 0, 0);

       if (!TempRgn)
           return;

       IntGdiCombineRgn(TempRgn, NewlyExposed, NULL, RGN_COPY);
       REGION_bOffsetRgn(TempRgn,
                         Wnd->rcWindow.left - Parent->rcClient.left,
                         Wnd->rcWindow.top - Parent->rcClient.top);

       UserRefObjectCo(Parent, &Ref);
       co_UserRedrawWindow(Parent, NULL, TempRgn,
                           RDW_FRAME | RDW_ERASE | RDW_INVALIDATE |
                           RDW_ALLCHILDREN);
       UserDerefObjectCo(Parent);

       REGION_Delete(TempRgn);
   }
}

/* EOF */
