#pragma once

#define NtGdiGetGlyphIndicesW(A, B, C, D, E) GetGlyphIndicesW(A, B, C, D, E)
#define NtGdiGetFontData(A, B, C, D, E) GetFontData(A, B, C, D, E)
#define NtUserGetSysColor(A) GetSysColor(A)
#define NtGdiGetTextCharsetInfo(A, B, C) GetTextCharsetInfo(A, B, C)

/* The one that doesn't come back to this DLL by way of LPK */
BOOL WINAPI GetTextExtentExPointWPri(HDC hdc, LPCWSTR str, INT count, INT max_extent, LPINT fit, LPINT dx, LPSIZE size);
