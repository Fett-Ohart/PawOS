/* PawOS Shield, experiment 1. Written from AMD's public manual (APM volume 2, chapter 15). GPL 2 or later. */
#pragma once
#include <ntddk.h>
#define CALL_HELLO 0x50415701ULL   /* who's there? returns SHIELD_MAGIC */
#define CALL_SEAL  0x50415702ULL   /* rdx = physical page, r8 = pages: read only from now on, for good */
#define CALL_HIDE  0x50415703ULL   /* rdx = physical page: inside reads as zeros, only the shield sees it */
#define CALL_PEEK  0x50415704ULL   /* test only: first 8 bytes of hidden page rdx as the shield sees them, xor'ed */
#define CALL_COUNT 0x50415705ULL   /* how many forbidden writes were stopped */
#define CALL_WHERE 0x50415706ULL   /* test only: physical address of the shield's own memory */
#define CALL_LOCK  0x50415707ULL   /* hide the shield's own memory */
#define SHIELD_MAGIC 0x444C454948535750ULL /* "PWSHIELD" */
ULONG64 ShieldCall(ULONG64 op, ULONG64 a, ULONG64 b);
