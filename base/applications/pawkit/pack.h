#pragma once

#define MAX_PACKNAME 60

void Pack_Window();                             /* the list of packs */
void Pack_Open(LPCWSTR name);
BOOL Pack_Get(DWORD index, LPWSTR name, DWORD *count);  /* name has MAX_PACKNAME letters */
