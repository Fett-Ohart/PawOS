#pragma once

void Clip_Init(HWND hwnd);
void Clip_Changed();        /* something was copied */
BOOL Clip_IsOn();
void Clip_Toggle();
void Shot_Init();
void Shot_Start();
void Toast(LPCWSTR title, LPCWSTR line, LPCWSTR path);
BOOL Snap_Run(LPCWSTR params);
