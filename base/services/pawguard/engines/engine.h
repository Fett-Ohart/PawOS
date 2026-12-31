/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the checker and its scanner engines say to each other
 *
 * An engine is a separate program with almost no rights. It never opens the file it looks at:
 * the checker copies the bytes into memory that both can see.
 *
 *   engine.exe <handle of the shared memory> <its size> <folder with rules> [light]
 *
 * "light" means: leave rules out to use less memory. Only an engine that can do that is asked to.
 *
 * The engine says READY on its standard output when its rules are loaded. From then on, each
 * request on its standard input is the number of bytes to look at (32 bits), and each answer is
 * a PG_ENGINE_ANSWER. The engine ends when its input is closed.
 */

#pragma once

/* Bigger files are only looked at up to here */
#define PG_ENGINE_MEMORY    (64u * 1024 * 1024)

#define PG_ENGINE_CLEAN     0
#define PG_ENGINE_BAD       1
#define PG_ENGINE_FAILED    2
#define PG_ENGINE_READY     3

typedef struct _PG_ENGINE_ANSWER
{
    unsigned int Verdict;
    unsigned int Level;     /* how bad, or how many rules when READY */
    char Name[64];
} PG_ENGINE_ANSWER, *PPG_ENGINE_ANSWER;
