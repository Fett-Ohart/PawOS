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
 * With "lanes" before that, the memory is PG_LANES times as big, and the engine looks at one file in
 * each part of it at the same time. The top bits of a request and of an answer's Verdict say which part.
 * Without the word there is one file at a time, and the engine has to answer within 8 seconds.
 *
 * The engine says READY on its standard output when its rules are loaded. From then on, each
 * request on its standard input is the number of bytes to look at (32 bits), and each answer is
 * a PG_ENGINE_ANSWER. The engine ends when its input is closed.
 */

#pragma once

/* Bigger files are only looked at up to here */
#define PG_ENGINE_MEMORY    (64u * 1024 * 1024)

/* Requests: the size in the low bits, 0 if it is only about how to go on with the last one */
#define PG_LANES                    2
#define PG_REQUEST(Lane, Size)      (((Lane) << 28) | (Size))
#define PG_REQUEST_QUIET            0x80000000u     /* nobody is waiting, so leave the processor to others */
#define PG_REQUEST_LANE(Request)    (((Request) >> 28) & 7)
#define PG_REQUEST_SIZE(Request)    ((Request) & 0x0FFFFFFFu)

/* The lane is in the next bits of the Verdict. With READY it is the last one that there is. */
#define PG_ANSWER(Lane, Verdict)    (((Lane) << 8) | (Verdict))
#define PG_ANSWER_LANE(Verdict)     (((Verdict) >> 8) & 0xFF)
#define PG_ANSWER_VERDICT(Verdict)  ((Verdict) & 0xFF)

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
