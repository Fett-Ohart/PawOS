#pragma once

extern ULONG gulSystemDpi;

/* Pixels on this screen for a size that was planned for 96 dpi */
INT FASTCALL UserScale(INT Pixels);
BOOL FASTCALL UserUpdateSystemDpi(VOID);
BOOL FASTCALL UserApplyScale(VOID);
INT FASTCALL UserGetScaleOverride(VOID);
BOOL FASTCALL UserSetScaleOverride(_In_ INT Steps);
