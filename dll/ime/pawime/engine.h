/*
 * PROJECT:     PawOS typing helper (IME)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     From sounds to characters: Japanese, Chinese, Korean. Knows nothing about windows.
 *
 * It works on a dictionary file that is only mapped, never copied, so all programs share it.
 * The file (made by make_dicts.py), numbers are little endian:
 *
 *   0  "PAWD", version, kind, keys, blocks
 *  20  offset of the block index: where each block of 16 keys starts, 4 bytes each
 *  24  offset and count of the class pairs (left, right), 2 + 2 bytes each (Japanese)
 *  32  offset and size of the extra part: the syllables (Pinyin), the kinds of classes (Japanese)
 *  40  offset and width of the matrix: how well does class A stand before class B, one byte each
 *  48  offset and size of the blocks, size of the file
 *
 *   A key in a block: characters shared with the key before, number of new ones, the new ones,
 *   number of words. A word: class pair (2), cost (1), length (1), text (2 each).
 *   Length 0xFF: the key itself in Hiragana, 0xFE: in Katakana.
 */
#pragma once

#ifdef _WIN32
#include <windef.h>
#include <winbase.h>
#else
#include <stdint.h>
typedef uint16_t WCHAR;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD;
typedef int BOOL;
#define TRUE 1
#define FALSE 0
#endif
#include <stddef.h>

#define ENGINE_JAPANESE 1
#define ENGINE_PINYIN   2
#define ENGINE_ZHUYIN   3
#define ENGINE_HANJA    4

#define ENGINE_MAX_INPUT 100 /* characters that wait to be converted */
#define ENGINE_MAX_TEXT  64  /* one clause or candidate */
#define ENGINE_MAX_KEY   40

typedef struct _ENGINE_USERWORD
{
    BYTE cbKey;
    BYTE Key[ENGINE_MAX_KEY];
    WCHAR Text[24];
} ENGINE_USERWORD;

typedef struct _ENGINE
{
    const BYTE *Base;
    DWORD Size, Kind, Blocks, Index, Pairs, cPairs, Extra, cbExtra, Matrix, nMatrix, Data, cbData;
    /* What the user picked before, the newest last. The caller loads and keeps it. */
    ENGINE_USERWORD *User;
    int cUser, cMaxUser;
} ENGINE;

/* A clause: Input[Start .. Start+Length) became Text */
typedef struct _ENGINE_CLAUSE
{
    WORD Start, Length;
    WCHAR Text[ENGINE_MAX_TEXT];
} ENGINE_CLAUSE;

typedef struct _ENGINE_CANDIDATE
{
    WORD Length; /* how much of the input it stands for */
    WCHAR Text[ENGINE_MAX_TEXT];
} ENGINE_CANDIDATE;

BOOL Engine_Open(ENGINE *Engine, const void *File, size_t Size);

/*
 * The best conversion of Input. The first cFixed clauses keep the Start and Length that they have
 * in Clauses. Returns the number of clauses.
 */
int Engine_Convert(ENGINE *Engine, const WCHAR *Input, int cch,
                   ENGINE_CLAUSE *Clauses, int cFixed, int cMax);

/* What else could Input[Start .. Start+Length) be? Pinyin: also shorter words from Start on. */
int Engine_Candidates(ENGINE *Engine, const WCHAR *Input, int cch, int Start, int Length,
                      ENGINE_CANDIDATE *List, int cMax);

/* The user picked Text for Input. Returns TRUE if that was news. */
BOOL Engine_Learn(ENGINE *Engine, const WCHAR *Input, int cch, const WCHAR *Text);

/*
 * Pinyin only: put a space between the syllables, for showing. Returns the length.
 */
int Engine_SpacePinyin(ENGINE *Engine, const WCHAR *Input, int cch, WCHAR *Out, int cchOut);

/* One zhuyin syllable <-> one character for the input of the engine */
WCHAR Engine_ZhuyinCode(int Initial, int Medial, int Final, int Tone);
int Engine_ZhuyinText(WCHAR Code, WCHAR *Out); /* up to 4 characters, returns the length */
