; dxgkrnl.sys exports: what a display driver can link against, nothing else.
; Makers' drivers don't link to this file at all, they reach it through
; \Device\DxgKrnl (the WDK's displib does that for them).
@ stdcall DxgkInitialize(ptr ptr ptr)
@ stdcall DxgkInitializeEx(ptr ptr long ptr)
@ stdcall DxgkInitializeDisplayOnlyDriver(ptr ptr ptr)
