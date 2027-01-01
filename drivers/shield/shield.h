/*
 * PROJECT:     PawOS Shield
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What PawOS can ask the Shield
 * COPYRIGHT:   Copyright 2027 Rune Paw
 */
#pragma once

/* Asked with VMMCALL (AMD) or VMCALL (Intel), from the kernel only. rcx = question, rdx and r8 = details, answer in rax */
#define CALL_HELLO 0x50415701ULL   /* who's there? answers SHIELD_MAGIC */
#define CALL_SEAL  0x50415702ULL   /* rdx = physical page, r8 = how many: read only from now on, for good */
#define CALL_COUNT 0x50415705ULL   /* how many forbidden writes were stopped */
#define CALL_LOCK  0x50415707ULL   /* hide the Shield's own memory */
#define CALL_FLUSH 0x50415708ULL   /* this processor forgets old page entries */
#ifdef SHIELD_TEST
#define CALL_WHERE 0x50415706ULL   /* physical address of the Shield's own memory */
#endif
#define SHIELD_MAGIC 0x444C454948535750ULL /* "PWSHIELD" */

/* Anybody may see that the Shield is there: CPUID leaf 0x40000000 says "PawOS Shield" in ebx, ecx, edx */
#define SHIELD_NAME_B 0x4F776150
#define SHIELD_NAME_C 0x68532053
#define SHIELD_NAME_D 0x646C6569
