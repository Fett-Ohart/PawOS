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

/* How it went, under Services\\PawShield\\Now (gone at every restart, so if it's missing the driver never ran):
   Up (1 or 0), Reason (one of these), Report (the same in words, for people). Parameters\\WasUp is 1 once it has ever been up. */
#define SHIELD_UP             0
#define SHIELD_NO_CHIP        10   /* sure: this processor can't do it, or is too old for it */
#define SHIELD_BIOS_OFF       11   /* sure: switched off in the BIOS */
#define SHIELD_TAKEN          12   /* sure: something else already uses it */
#define SHIELD_REFUSED        20   /* sure: the processor turned it down; why is unknown */
#define SHIELD_NO_ROOM        21   /* sure: no memory for it, or a memory map it can't copy */
#define SHIELD_HALF           22   /* sure: it's up, but not everything could be sealed */
#define SHIELD_SAFE_MODE      30   /* sure: Safe Mode leaves it out */
#define SHIELD_MENU           31   /* sure: "Start without the Shield" was chosen at startup */
#define SHIELD_SWITCHED_OFF   32   /* sure: Enabled is 0 */
#define SHIELD_LAST_FAILED    33   /* the last start with it stopped within its first 90 seconds. Probably the Shield, maybe a power cut */
#define SHIELD_FAILED_TWICE   34   /* the same twice: it stays out until shield.dat is deleted */
#define SHIELD_STOOD_STILL    36   /* (only on the serial port) a processor got stuck on its way in, the PC was started again */
#define SHIELD_SETUP          35   /* sure: Setup is still at work, PawOS runs from a disc or stick, or a fresh update gets its one try */
