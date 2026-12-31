/*
 * PROJECT:     PawOS typing helper (IME)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the parts of the program share
 */
#pragma once

#include <stdarg.h>
#include <stdlib.h>
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winnls.h>
#include <winreg.h>
#include <imm.h>
#include <immdev.h>
#include <strsafe.h>

#include "engine.h"
#include "resource.h"

#define UI_CLASS L"PawImeUI"
#define STATE_MAGIC 0x31454D49 /* a new layout of STATE gets a new number */

#define MAX_CLAUSES 50
#define MAX_CANDIDATES 200
#define PAGE_SIZE 9

/* The part of an input context that belongs to us */
typedef struct _STATE
{
    DWORD Magic;
    WORD Language;          /* primary language */

    /* What was typed: Kana, Pinyin letters or zhuyin syllables (Engine_ZhuyinCode) */
    WCHAR Input[ENGINE_MAX_INPUT + 1];
    int cch, Caret;
    WCHAR Typed[ENGINE_MAX_INPUT * 2 + 1]; /* Japanese: the keys themselves, for F9 and F10 */
    int cTyped;

    /* Pinyin: the beginning that was picked already, and the letters that it stood for */
    WCHAR Fixed[ENGINE_MAX_INPUT + 1];
    WCHAR FixedInput[ENGINE_MAX_INPUT + 1];
    /* Zhuyin: a syllable that isn't finished */
    BYTE Initial, Medial, Final;
    /* Korean: the letters of the syllable, numbers from 1, 0: none */
    BYTE Lead, Vowel, Tail;

    BOOL Converted;
    int cClauses, iClause;
    ENGINE_CLAUSE Clauses[MAX_CLAUSES];
    BYTE Picked[MAX_CLAUSES]; /* the user chose this text */

    BOOL Listing;           /* the list of candidates is open */
    int cCandidates, iCandidate;
    WORD CandidateLength[MAX_CANDIDATES]; /* how much of the input each one stands for */

    BOOL Composing;         /* the program heard of a composition */
    BOOL ShiftAlone;        /* Shift is down and nothing else was pressed */
    BOOL OpenDouble, OpenSingle; /* Chinese: which half of the quotation marks is next */
} STATE;

/* pawime.c */
extern HINSTANCE g_hInst;
LANGID CurrentLanguage(void);

/* dict.c */
/* The engine's calls for one language. They return 0 when its dictionary is missing */
int Dict_Convert(LANGID Language, const WCHAR *Input, int cch, ENGINE_CLAUSE *Clauses, int cFixed, int cMax);
int Dict_Candidates(LANGID Language, const WCHAR *Input, int cch, int Start, int Length,
                    ENGINE_CANDIDATE *List, int cMax);
int Dict_SpacePinyin(LANGID Language, const WCHAR *Input, int cch, WCHAR *Out, int cchOut);
void Dict_Learn(LANGID Language, const WCHAR *Input, int cch, const WCHAR *Text);
void Dict_Refresh(LANGID Language); /* before a new composition */
void Dict_Forget(void);
void Dict_Init(void);
void Dict_Free(void);

/* letters.c */
void Kana_Update(STATE *State, BOOL Finish);
WCHAR Kana_Mark(WCHAR ch);
WCHAR Chinese_Mark(STATE *State, WCHAR ch, BOOL Traditional, WCHAR *Second);
WCHAR Wide(WCHAR ch);
int ToHalfKatakana(const WCHAR *Text, WCHAR *Out, int cchOut);
BOOL Zhuyin_Key(STATE *State, WCHAR ch, WCHAR *Syllable);
BOOL Zhuyin_IsKey(WCHAR ch);
int Zhuyin_Partial(const STATE *State, WCHAR *Out);
BOOL Hangul_Key(STATE *State, WCHAR ch, WCHAR *Done);
BOOL Hangul_Back(STATE *State);
WCHAR Hangul_Text(const STATE *State);

/* ui.c */
BOOL UI_Register(void);
void UI_Unregister(void);
