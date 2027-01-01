/*
 * PROJECT:     PawOS typing helper (IME)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Typing Japanese, Chinese and Korean: keys, compositions, candidates
 *
 * One file for all four keyboards (E0010411, E0010804, E0010404, E0010412). Which one it is
 * depends on the keyboard that the thread has right now.
 */

#include "pawime.h"

HINSTANCE g_hInst;

#define MAX_EVENTS 16

/* One call of a program, or one key */
typedef struct _TYPING
{
    HIMC hIMC;
    INPUTCONTEXT *pIC;
    STATE *State;
    LANGID Language;
    TRANSMSG Events[MAX_EVENTS];
    UINT cEvents;
    WCHAR Result[ENGINE_MAX_INPUT * 4];
} TYPING;

/* ---- Basics -------------------------------------------------------------------------------- */

LANGID CurrentLanguage(void)
{
    return LOWORD((DWORD_PTR)GetKeyboardLayout(0));
}

static void State_Reset(STATE *State)
{
    BOOL Composing = State->Composing, Double = State->OpenDouble, Single = State->OpenSingle;

    ZeroMemory(State, sizeof(*State));
    State->Magic = STATE_MAGIC;
    State->Language = PRIMARYLANGID(CurrentLanguage());
    State->Composing = Composing;
    State->OpenDouble = Double;
    State->OpenSingle = Single;
}

static BOOL Context_Open(TYPING *Context, HIMC hIMC)
{
    ZeroMemory(Context, sizeof(*Context));
    Context->hIMC = hIMC;
    Context->Language = CurrentLanguage();
    if (!hIMC || !(Context->pIC = ImmLockIMC(hIMC)))
        return FALSE;
    if (ImmGetIMCCSize(Context->pIC->hPrivate) < sizeof(STATE))
    {
        HIMCC hNew = Context->pIC->hPrivate ? ImmReSizeIMCC(Context->pIC->hPrivate, sizeof(STATE))
                                            : ImmCreateIMCC(sizeof(STATE));
        if (hNew)
            Context->pIC->hPrivate = hNew;
    }
    if (ImmGetIMCCSize(Context->pIC->hPrivate) >= sizeof(STATE))
        Context->State = ImmLockIMCC(Context->pIC->hPrivate);
    if (!Context->State)
    {
        ImmUnlockIMC(hIMC);
        return FALSE;
    }
    if (Context->State->Magic != STATE_MAGIC || Context->State->Language != PRIMARYLANGID(Context->Language))
    {
        ZeroMemory(Context->State, sizeof(STATE));
        State_Reset(Context->State);
    }
    return TRUE;
}

static void Context_Close(TYPING *Context)
{
    ImmUnlockIMCC(Context->pIC->hPrivate);
    ImmUnlockIMC(Context->hIMC);
}

static void Emit(TYPING *Context, UINT Message, WPARAM wParam, LPARAM lParam)
{
    TRANSMSG *Event;

    if (Context->cEvents == MAX_EVENTS)
        return;
    Event = &Context->Events[Context->cEvents++];
    Event->message = Message;
    Event->wParam = wParam;
    Event->lParam = lParam;
}

/* Send what happened outside of a key */
static void Context_Send(TYPING *Context)
{
    INPUTCONTEXT *pIC = Context->pIC;
    DWORD cb = Context->cEvents * sizeof(TRANSMSG);
    HIMCC hNew;
    void *p;

    if (!cb)
        return;
    if (ImmGetIMCCSize(pIC->hMsgBuf) < cb)
    {
        hNew = pIC->hMsgBuf ? ImmReSizeIMCC(pIC->hMsgBuf, cb) : ImmCreateIMCC(cb);
        if (!hNew)
            return;
        pIC->hMsgBuf = hNew;
    }
    p = ImmLockIMCC(pIC->hMsgBuf);
    if (!p)
        return;
    CopyMemory(p, Context->Events, cb);
    ImmUnlockIMCC(pIC->hMsgBuf);
    pIC->dwNumMsgBuf = Context->cEvents;
    Context->cEvents = 0;
    ImmGenerateMessage(Context->hIMC);
}

static BOOL IsOn(const TYPING *Context)
{
    if (!Context->pIC->fOpen)
        return FALSE;
    return Context->State->Language == LANG_JAPANESE || (Context->pIC->fdwConversion & IME_CMODE_NATIVE);
}

static BOOL IsTraditional(LANGID Language)
{
    return PRIMARYLANGID(Language) == LANG_CHINESE &&
           SUBLANGID(Language) != SUBLANG_CHINESE_SIMPLIFIED && SUBLANGID(Language) != SUBLANG_CHINESE_SINGAPORE;
}

static BOOL HasInput(const STATE *State)
{
    return State->cch || State->Fixed[0] || State->Initial || State->Medial || State->Final ||
           State->Lead || State->Vowel;
}

/* ---- The composition, as programs see it --------------------------------------------------- */

typedef struct _COMPOSITION
{
    WCHAR Text[ENGINE_MAX_INPUT * 4];
    BYTE Attr[ENGINE_MAX_INPUT * 4];
    DWORD Clauses[MAX_CLAUSES + 2];
    int cch, cClauses, Caret;
} COMPOSITION;

static void AddPart(COMPOSITION *Out, const WCHAR *Text, int cch, BYTE Attr)
{
    int i;

    if (cch > (int)_countof(Out->Text) - 1 - Out->cch)
        cch = (int)_countof(Out->Text) - 1 - Out->cch;
    if (cch < 1 || Out->cClauses >= MAX_CLAUSES)
        return;
    Out->Clauses[Out->cClauses++] = Out->cch;
    for (i = 0; i < cch; i++)
    {
        Out->Text[Out->cch] = Text[i];
        Out->Attr[Out->cch++] = Attr;
    }
    Out->Clauses[Out->cClauses] = Out->cch;
}

static void DescribeComposition(const TYPING *Context, COMPOSITION *Out)
{
    const STATE *State = Context->State;
    WCHAR Text[ENGINE_MAX_INPUT * 2 + 1];
    int i, n;

    ZeroMemory(Out, sizeof(*Out));
    if (State->Language == LANG_KOREAN)
    {
        Text[0] = Hangul_Text(State);
        AddPart(Out, Text, Text[0] != 0, ATTR_INPUT);
        Out->Caret = Out->cch;
    }
    else if (State->Language == LANG_JAPANESE && !State->Converted)
    {
        AddPart(Out, State->Input, State->cch, ATTR_INPUT);
        Out->Caret = State->Caret;
    }
    else if (State->Language == LANG_CHINESE && !IsTraditional(Context->Language))
    {
        AddPart(Out, State->Fixed, lstrlenW(State->Fixed), ATTR_CONVERTED);
        n = Dict_SpacePinyin(Context->Language, State->Input, State->cch, Text, _countof(Text));
        if (n > 0)
            AddPart(Out, Text, n, ATTR_INPUT);
        else
            AddPart(Out, State->Input, State->cch, ATTR_INPUT);
        Out->Caret = Out->cch;
    }
    else
    {
        BOOL Zhuyin = State->Language == LANG_CHINESE;
        for (i = 0; i < State->cClauses; i++)
        {
            BOOL Target = i == State->iClause && (!Zhuyin || State->Listing);
            if (Target && !Zhuyin)
                Out->Caret = Out->cch;
            AddPart(Out, State->Clauses[i].Text, lstrlenW(State->Clauses[i].Text),
                    Target ? ATTR_TARGET_CONVERTED : Zhuyin ? ATTR_INPUT : ATTR_CONVERTED);
            if (Zhuyin && i == State->iClause)
                Out->Caret = Out->cch;
        }
        n = Zhuyin ? Zhuyin_Partial(State, Text) : 0;
        if (n)
        {
            AddPart(Out, Text, n, ATTR_INPUT);
            Out->Caret = Out->cch;
        }
    }
}

static DWORD Align(DWORD n)
{
    return (n + 3) & ~3;
}

/* Keep the strings in the input context, and tell the program what changed */
static void Update(TYPING *Context)
{
    INPUTCONTEXT *pIC = Context->pIC;
    STATE *State = Context->State;
    COMPOSITION *New;
    COMPOSITIONSTRING *Store;
    DWORD cb, Offset, cchResult = lstrlenW(Context->Result);
    LPARAM Flags = 0;
    HIMCC hNew;
    BYTE *Base;

    if (!State->Composing && !HasInput(State) && !cchResult)
        return;
    New = HeapAlloc(GetProcessHeap(), 0, sizeof(*New));
    if (!New)
        return;
    DescribeComposition(Context, New);

    /* Two strings (what is composed, what is done), their clauses, the attributes. The reading is
       the same as the string: nobody seems to need more */
    cb = sizeof(COMPOSITIONSTRING) + Align((New->cch + 1) * sizeof(WCHAR)) + Align(New->cch + 1) +
         (New->cClauses + 1) * sizeof(DWORD) + Align((cchResult + 1) * sizeof(WCHAR)) + 2 * sizeof(DWORD);
    if (ImmGetIMCCSize(pIC->hCompStr) < cb)
    {
        hNew = pIC->hCompStr ? ImmReSizeIMCC(pIC->hCompStr, cb) : ImmCreateIMCC(cb);
        if (hNew)
            pIC->hCompStr = hNew;
    }
    Base = ImmGetIMCCSize(pIC->hCompStr) >= cb ? ImmLockIMCC(pIC->hCompStr) : NULL;
    if (!Base)
    {
        HeapFree(GetProcessHeap(), 0, New);
        return;
    }

    ZeroMemory(Base, cb);
    Store = (COMPOSITIONSTRING *)Base;
    Store->dwSize = ImmGetIMCCSize(pIC->hCompStr);
    Offset = sizeof(*Store);

    Store->dwCompStrOffset = Store->dwCompReadStrOffset = Offset;
    Store->dwCompStrLen = Store->dwCompReadStrLen = New->cch;
    CopyMemory(Base + Offset, New->Text, New->cch * sizeof(WCHAR));
    Offset += Align((New->cch + 1) * sizeof(WCHAR));

    Store->dwCompAttrOffset = Store->dwCompReadAttrOffset = Offset;
    Store->dwCompAttrLen = Store->dwCompReadAttrLen = New->cch;
    CopyMemory(Base + Offset, New->Attr, New->cch);
    Offset += Align(New->cch + 1);

    Store->dwCompClauseOffset = Store->dwCompReadClauseOffset = Offset;
    Store->dwCompClauseLen = Store->dwCompReadClauseLen =
        New->cClauses ? (New->cClauses + 1) * sizeof(DWORD) : 0;
    CopyMemory(Base + Offset, New->Clauses, (New->cClauses + 1) * sizeof(DWORD));
    Offset += (New->cClauses + 1) * sizeof(DWORD);
    Store->dwCursorPos = New->Caret;

    Store->dwResultStrOffset = Store->dwResultReadStrOffset = Offset;
    Store->dwResultStrLen = Store->dwResultReadStrLen = cchResult;
    CopyMemory(Base + Offset, Context->Result, cchResult * sizeof(WCHAR));
    Offset += Align((cchResult + 1) * sizeof(WCHAR));

    Store->dwResultClauseOffset = Store->dwResultReadClauseOffset = Offset;
    if (cchResult)
    {
        Store->dwResultClauseLen = Store->dwResultReadClauseLen = 2 * sizeof(DWORD);
        ((DWORD *)(Base + Offset))[1] = cchResult;
    }
    ImmUnlockIMCC(pIC->hCompStr);

    if (!State->Composing)
        Emit(Context, WM_IME_STARTCOMPOSITION, 0, 0);
    if (cchResult)
        Flags |= GCS_RESULTREADSTR | GCS_RESULTREADCLAUSE | GCS_RESULTSTR | GCS_RESULTCLAUSE;
    if (New->cch || !cchResult)
        Flags |= GCS_COMPREADSTR | GCS_COMPREADATTR | GCS_COMPREADCLAUSE |
                 GCS_COMPSTR | GCS_COMPATTR | GCS_COMPCLAUSE | GCS_CURSORPOS | GCS_DELTASTART;
    if (!New->cch && !cchResult)
        Flags = 0; /* it was called off */
    Emit(Context, WM_IME_COMPOSITION,
         New->cch ? New->Text[New->cch - 1] : cchResult ? Context->Result[cchResult - 1] : 0, Flags);
    State->Composing = New->cch != 0;
    if (!State->Composing)
        Emit(Context, WM_IME_ENDCOMPOSITION, 0, 0);
    Context->Result[0] = 0;
    HeapFree(GetProcessHeap(), 0, New);
}

/* ---- The list of candidates ---------------------------------------------------------------- */

/*
 * The texts as a CANDIDATELIST. Behind each text and its zero is its explanation (Hanja), or
 * just another zero: our own window shows it. Returns the size it needs.
 */
static DWORD FillCandidateList(const ENGINE_CANDIDATE *Items, int c, CANDIDATELIST *List, DWORD cbList)
{
    DWORD cb = FIELD_OFFSET(CANDIDATELIST, dwOffset) + max(c, 1) * sizeof(DWORD), Offset = cb;
    const WCHAR *Text;
    WCHAR *Out;
    int i, n;

    for (i = 0; i < c; i++)
        cb += (lstrlenW(Items[i].Text) + 2) * sizeof(WCHAR);
    cb = Align(cb);
    if (!List)
        return cb;
    if (cbList < cb)
        return 0;
    ZeroMemory(List, cb);
    List->dwSize = cb;
    List->dwStyle = IME_CAND_READ;
    List->dwCount = c;
    List->dwPageSize = PAGE_SIZE;
    for (i = 0; i < c; i++)
    {
        List->dwOffset[i] = Offset;
        Out = (WCHAR *)((BYTE *)List + Offset);
        Text = Items[i].Text;
        n = lstrlenW(Text);
        CopyMemory(Out, Text, n * sizeof(WCHAR));
        for (; *Text; Text++)
        {
            if (*Text == '\t')
                Out[Text - Items[i].Text] = 0;
        }
        Offset += (n + 2) * sizeof(WCHAR);
    }
    return cb;
}

static CANDIDATELIST *Candidates_Lock(TYPING *Context)
{
    CANDIDATEINFO *Info;
    DWORD cb = ImmGetIMCCSize(Context->pIC->hCandInfo);

    if (cb < sizeof(CANDIDATEINFO) + sizeof(CANDIDATELIST) || !(Info = ImmLockIMCC(Context->pIC->hCandInfo)))
        return NULL;
    if (!Info->dwCount || Info->dwOffset[0] != sizeof(CANDIDATEINFO))
    {
        ImmUnlockIMCC(Context->pIC->hCandInfo);
        return NULL;
    }
    return (CANDIDATELIST *)(Info + 1);
}

static void Candidates_Select(TYPING *Context, int i)
{
    STATE *State = Context->State;
    CANDIDATELIST *List;

    if (!State->cCandidates)
        return;
    State->iCandidate = min(max(i, 0), State->cCandidates - 1);
    List = Candidates_Lock(Context);
    if (List)
    {
        List->dwSelection = State->iCandidate;
        List->dwPageStart = State->iCandidate / PAGE_SIZE * PAGE_SIZE;
        ImmUnlockIMCC(Context->pIC->hCandInfo);
    }
}

static BOOL Candidates_Text(TYPING *Context, int i, WCHAR *Text)
{
    CANDIDATELIST *List = Candidates_Lock(Context);
    BOOL Ok = FALSE;

    if (!List)
        return FALSE;
    if (i >= 0 && i < (int)List->dwCount)
        Ok = SUCCEEDED(StringCchCopyW(Text, ENGINE_MAX_TEXT, (WCHAR *)((BYTE *)List + List->dwOffset[i])));
    ImmUnlockIMCC(Context->pIC->hCandInfo);
    return Ok;
}

static void Candidates_Close(TYPING *Context)
{
    CANDIDATEINFO *Info;

    if (!Context->State->Listing)
        return;
    Context->State->Listing = FALSE;
    Context->State->cCandidates = 0;
    if (ImmGetIMCCSize(Context->pIC->hCandInfo) >= sizeof(CANDIDATEINFO) &&
        (Info = ImmLockIMCC(Context->pIC->hCandInfo)) != NULL)
    {
        Info->dwCount = 0;
        ImmUnlockIMCC(Context->pIC->hCandInfo);
    }
    Emit(Context, WM_IME_NOTIFY, IMN_CLOSECANDIDATE, 1);
}

/* Look up Input[Start...]. Current: the text to point at, may be NULL */
static BOOL Candidates_Open(TYPING *Context, const WCHAR *Input, int cch, int Start, int Length, const WCHAR *Current)
{
    INPUTCONTEXT *pIC = Context->pIC;
    STATE *State = Context->State;
    ENGINE_CANDIDATE *Items;
    CANDIDATEINFO *Info;
    HIMCC hNew;
    DWORD cb;
    int i, c;

    Items = HeapAlloc(GetProcessHeap(), 0, MAX_CANDIDATES * sizeof(*Items));
    if (!Items)
        return FALSE;
    c = Dict_Candidates(Context->Language, Input, cch, Start, Length, Items, MAX_CANDIDATES);
    if (!c)
    {
        HeapFree(GetProcessHeap(), 0, Items);
        Candidates_Close(Context);
        return FALSE;
    }

    cb = sizeof(CANDIDATEINFO) + FillCandidateList(Items, c, NULL, 0);
    if (ImmGetIMCCSize(pIC->hCandInfo) < cb)
    {
        hNew = pIC->hCandInfo ? ImmReSizeIMCC(pIC->hCandInfo, cb) : ImmCreateIMCC(cb);
        if (hNew)
            pIC->hCandInfo = hNew;
    }
    Info = ImmGetIMCCSize(pIC->hCandInfo) >= cb ? ImmLockIMCC(pIC->hCandInfo) : NULL;
    if (!Info)
    {
        HeapFree(GetProcessHeap(), 0, Items);
        Candidates_Close(Context);
        return FALSE;
    }
    ZeroMemory(Info, sizeof(*Info));
    Info->dwSize = cb;
    Info->dwCount = 1;
    Info->dwOffset[0] = sizeof(*Info);
    FillCandidateList(Items, c, (CANDIDATELIST *)(Info + 1), cb - sizeof(*Info));
    ImmUnlockIMCC(pIC->hCandInfo);

    State->cCandidates = c;
    State->iCandidate = 0;
    for (i = 0; i < c; i++)
    {
        State->CandidateLength[i] = Items[i].Length;
        if (Current && !lstrcmpW(Items[i].Text, Current))
            State->iCandidate = i;
    }
    HeapFree(GetProcessHeap(), 0, Items);
    Candidates_Select(Context, State->iCandidate);
    Emit(Context, WM_IME_NOTIFY, State->Listing ? IMN_CHANGECANDIDATE : IMN_OPENCANDIDATE, 1);
    State->Listing = TRUE;
    return TRUE;
}

/* Up, down, pages. TRUE: that's what the key was */
static BOOL Candidates_Key(TYPING *Context, UINT vk)
{
    STATE *State = Context->State;
    int i = State->iCandidate, c = State->cCandidates;

    switch (vk)
    {
        case VK_DOWN:  i = i + 1 < c ? i + 1 : 0; break;
        case VK_UP:    i = i ? i - 1 : c - 1; break;
        case VK_NEXT:  i = min(i + PAGE_SIZE, c - 1); break;
        case VK_PRIOR: i = max(i - PAGE_SIZE, 0); break;
        case VK_HOME:  i = 0; break;
        case VK_END:   i = c - 1; break;
        default:       return FALSE;
    }
    Candidates_Select(Context, i);
    Emit(Context, WM_IME_NOTIFY, IMN_CHANGECANDIDATE, 1);
    return TRUE;
}

/* ---- Conversion, one language after the other ---------------------------------------------- */

static void AddResult(TYPING *Context, const WCHAR *Text)
{
    StringCchCatW(Context->Result, _countof(Context->Result), Text);
}

/* Convert the input again. The first cFixed clauses keep their borders, and their text if Keep */
static void Reconvert(TYPING *Context, int cFixed, BOOL Keep)
{
    STATE *State = Context->State;
    ENGINE_CLAUSE *Old = NULL;
    int i, cOld = min(cFixed, State->cClauses);

    if (Keep && cOld > 0)
    {
        Old = HeapAlloc(GetProcessHeap(), 0, cOld * sizeof(*Old));
        if (Old)
            CopyMemory(Old, State->Clauses, cOld * sizeof(*Old));
    }
    i = Dict_Convert(Context->Language, State->Input, State->cch, State->Clauses, cFixed, MAX_CLAUSES);
    State->cClauses = i;
    if (!i && State->cch)
    {
        /* No dictionary, or nothing that fits: it stays as it was typed */
        State->cClauses = 1;
        State->Clauses[0].Start = 0;
        State->Clauses[0].Length = (WORD)State->cch;
        StringCchCopyNW(State->Clauses[0].Text, ENGINE_MAX_TEXT, State->Input, State->cch);
    }
    for (i = Old ? cOld : cFixed; i < MAX_CLAUSES; i++)
        State->Picked[i] = FALSE;
    if (Old)
    {
        for (i = 0; i < cOld && i < State->cClauses; i++)
        {
            if (Old[i].Start == State->Clauses[i].Start && Old[i].Length == State->Clauses[i].Length)
                State->Clauses[i] = Old[i];
        }
        HeapFree(GetProcessHeap(), 0, Old);
    }
    if (State->iClause >= State->cClauses)
        State->iClause = max(State->cClauses - 1, 0);
}

/* Everything that is there becomes text */
static void Commit(TYPING *Context)
{
    STATE *State = Context->State;
    WCHAR Text[4];
    int i, n;

    Candidates_Close(Context);
    if (State->Language == LANG_KOREAN)
    {
        Text[0] = Hangul_Text(State);
        Text[1] = 0;
        AddResult(Context, Text);
    }
    else if (State->Language == LANG_CHINESE && !IsTraditional(Context->Language))
    {
        AddResult(Context, State->Fixed);
        AddResult(Context, State->Input);
    }
    else if (State->Language == LANG_JAPANESE && !State->Converted)
    {
        Kana_Update(State, TRUE);
        AddResult(Context, State->Input);
    }
    else
    {
        for (i = 0; i < State->cClauses; i++)
        {
            AddResult(Context, State->Clauses[i].Text);
            if (State->Picked[i])
            {
                Dict_Learn(Context->Language, State->Input + State->Clauses[i].Start,
                           State->Clauses[i].Length, State->Clauses[i].Text);
            }
        }
        if (State->Language == LANG_CHINESE && (n = Zhuyin_Partial(State, Text)) > 0)
        {
            WCHAR Partial[5];
            StringCchCopyNW(Partial, _countof(Partial), Text, n);
            AddResult(Context, Partial);
        }
    }
    State_Reset(State);
}

static void Cancel(TYPING *Context)
{
    Candidates_Close(Context);
    State_Reset(Context->State);
}

static void Insert(STATE *State, WCHAR ch)
{
    if (State->cch >= ENGINE_MAX_INPUT)
        return;
    MoveMemory(State->Input + State->Caret + 1, State->Input + State->Caret,
               (State->cch - State->Caret + 1) * sizeof(WCHAR));
    State->Input[State->Caret++] = ch;
    State->cch++;
}

static void Remove(STATE *State, int Pos)
{
    if (Pos < 0 || Pos >= State->cch)
        return;
    MoveMemory(State->Input + Pos, State->Input + Pos + 1, (State->cch - Pos) * sizeof(WCHAR));
    State->cch--;
    if (State->Caret > Pos)
        State->Caret--;
    State->cTyped = -1; /* the keys don't match the Kana anymore */
}

static BOOL IsPrintable(WCHAR ch)
{
    return ch > ' ' && ch < 0x7F;
}

static BOOL IsLatin(WCHAR ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

/* Use the candidate for the current clause (Japanese, zhuyin) */
static void TakeCandidate(TYPING *Context, int i)
{
    STATE *State = Context->State;

    if (State->iClause < State->cClauses && Candidates_Text(Context, i, State->Clauses[State->iClause].Text))
        State->Picked[State->iClause] = TRUE;
}

static void OpenClause(TYPING *Context)
{
    STATE *State = Context->State;
    ENGINE_CLAUSE *Clause = &State->Clauses[State->iClause];

    if (State->iClause < State->cClauses)
        Candidates_Open(Context, State->Input, State->cch, Clause->Start, Clause->Length, Clause->Text);
}

/* F6 to F10: the whole thing in another alphabet */
static void Japanese_As(TYPING *Context, UINT vk)
{
    STATE *State = Context->State;
    WCHAR Text[ENGINE_MAX_TEXT] = L"";
    int i, n;

    Candidates_Close(Context);
    Kana_Update(State, TRUE);
    if (vk == VK_F9 || vk == VK_F10)
    {
        if (State->cTyped < 1)
            return;
        n = min(State->cTyped, ENGINE_MAX_TEXT - 1);
        for (i = 0; i < n; i++)
            Text[i] = vk == VK_F9 ? Wide(State->Typed[i]) : State->Typed[i];
        Text[n] = 0;
    }
    else
    {
        n = min(State->cch, ENGINE_MAX_TEXT - 1);
        for (i = 0; i < n; i++)
        {
            Text[i] = State->Input[i];
            if (vk != VK_F6 && Text[i] >= 0x3041 && Text[i] <= 0x3096)
                Text[i] += 0x60;
        }
        Text[n] = 0;
        if (vk == VK_F8)
        {
            WCHAR Half[ENGINE_MAX_TEXT];
            if (ToHalfKatakana(Text, Half, _countof(Half)))
                CopyMemory(Text, Half, sizeof(Half));
        }
    }
    State->Converted = TRUE;
    State->iClause = 0;
    State->cClauses = 1;
    ZeroMemory(State->Picked, sizeof(State->Picked));
    State->Clauses[0].Start = 0;
    State->Clauses[0].Length = (WORD)State->cch;
    CopyMemory(State->Clauses[0].Text, Text, sizeof(Text));
}

static void Japanese_Key(TYPING *Context, UINT vk, WCHAR ch, BOOL Shift)
{
    STATE *State = Context->State;

    if (vk >= VK_F6 && vk <= VK_F10)
    {
        Japanese_As(Context, vk);
        return;
    }
    if (State->Converted)
    {
        ENGINE_CLAUSE *Clause = &State->Clauses[State->iClause];

        if (State->Listing && !Shift && vk >= '1' && vk <= '9')
        {
            int i = State->iCandidate / PAGE_SIZE * PAGE_SIZE + vk - '1';
            if (i < State->cCandidates)
            {
                TakeCandidate(Context, i);
                Candidates_Close(Context);
                if (State->iClause + 1 < State->cClauses)
                    State->iClause++;
            }
            return;
        }
        switch (vk)
        {
            case VK_SPACE:
            case VK_CONVERT:
            case VK_DOWN:
            case VK_UP:
            case VK_NEXT:
            case VK_PRIOR:
                if (!State->Listing)
                    OpenClause(Context);
                if (State->Listing)
                {
                    if (vk == VK_SPACE || vk == VK_CONVERT)
                        vk = Shift ? VK_UP : VK_DOWN;
                    Candidates_Key(Context, vk);
                    TakeCandidate(Context, State->iCandidate);
                }
                return;
            case VK_LEFT:
            case VK_RIGHT:
                Candidates_Close(Context);
                if (Shift)
                {
                    int Length = Clause->Length + (vk == VK_RIGHT ? 1 : -1);
                    if (Length < 1 || Clause->Start + Length > State->cch || Length >= ENGINE_MAX_TEXT)
                        return;
                    Clause->Length = (WORD)Length;
                    Reconvert(Context, State->iClause + 1, FALSE);
                }
                else if (vk == VK_LEFT)
                    State->iClause = State->iClause ? State->iClause - 1 : State->cClauses - 1;
                else
                    State->iClause = State->iClause + 1 < State->cClauses ? State->iClause + 1 : 0;
                return;
            case VK_HOME:
            case VK_END:
                Candidates_Close(Context);
                State->iClause = vk == VK_HOME ? 0 : State->cClauses - 1;
                return;
            case VK_RETURN:
                Commit(Context);
                return;
            case VK_ESCAPE:
                if (State->Listing)
                {
                    Candidates_Close(Context);
                    return;
                }
                /* fall through */
            case VK_BACK:
            case VK_DELETE:
            case VK_NONCONVERT:
                Candidates_Close(Context);
                State->Converted = FALSE;
                State->cClauses = 0;
                State->Caret = State->cch;
                return;
        }
        if (!IsPrintable(ch))
            return;
        Commit(Context); /* and this key begins something new */
    }

    switch (vk)
    {
        case VK_SPACE:
        case VK_CONVERT:
        case VK_DOWN:
            if (!State->cch)
            {
                if (vk == VK_SPACE)
                    AddResult(Context, L"\x3000");
                return;
            }
            Kana_Update(State, TRUE);
            State->Converted = TRUE;
            State->iClause = 0;
            State->cClauses = 0;
            Reconvert(Context, 0, FALSE);
            return;
        case VK_RETURN:
            Commit(Context);
            return;
        case VK_ESCAPE:
            Cancel(Context);
            return;
        case VK_BACK:
            Remove(State, State->Caret - 1);
            return;
        case VK_DELETE:
            Remove(State, State->Caret);
            return;
        case VK_LEFT:
            State->Caret = max(State->Caret - 1, 0);
            return;
        case VK_RIGHT:
            State->Caret = min(State->Caret + 1, State->cch);
            return;
        case VK_HOME:
            State->Caret = 0;
            return;
        case VK_END:
            State->Caret = State->cch;
            return;
    }
    if (!IsPrintable(ch))
        return;
    if (!State->cch)
        Dict_Refresh(Context->Language);
    if (State->cTyped >= 0 && State->cTyped < (int)_countof(State->Typed) - 1)
        State->Typed[State->cTyped++] = ch;
    if (IsLatin(ch) || (ch == '\'' && State->Caret && (State->Input[State->Caret - 1] | 32) == 'n'))
    {
        Insert(State, ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        Kana_Update(State, FALSE);
    }
    else
    {
        if (State->Caret == State->cch)
            Kana_Update(State, TRUE);
        Insert(State, Kana_Mark(ch));
    }
}

/* The candidates always show what can be made from the letters */
static void Pinyin_Look(TYPING *Context)
{
    STATE *State = Context->State;

    if (State->cch)
        Candidates_Open(Context, State->Input, State->cch, 0, State->cch, NULL);
    else
        Candidates_Close(Context);
}

static void Pinyin_Take(TYPING *Context, int i)
{
    STATE *State = Context->State;
    WCHAR Text[ENGINE_MAX_TEXT];
    WCHAR Letters[ENGINE_MAX_INPUT + 1];
    int n;
    BOOL News;

    if (i >= State->cCandidates || !Candidates_Text(Context, i, Text))
        return;
    n = min((int)State->CandidateLength[i], State->cch);
    News = i > 0;
    StringCchCopyNW(Letters, _countof(Letters), State->Input, n);
    StringCchCatW(State->Fixed, _countof(State->Fixed), Text);
    StringCchCatW(State->FixedInput, _countof(State->FixedInput), Letters);
    MoveMemory(State->Input, State->Input + n, (State->cch - n + 1) * sizeof(WCHAR));
    State->cch -= n;
    State->Caret = State->cch;
    if (News)
        Dict_Learn(Context->Language, Letters, n, Text);
    if (State->cch)
    {
        Pinyin_Look(Context);
        return;
    }
    /* Made from parts: next time it is one word */
    if (lstrcmpW(State->FixedInput, Letters))
        Dict_Learn(Context->Language, State->FixedInput, lstrlenW(State->FixedInput), State->Fixed);
    Commit(Context);
}

static void AddMark(TYPING *Context, WCHAR ch)
{
    WCHAR Text[3] = { 0 };

    Text[0] = Chinese_Mark(Context->State, ch, IsTraditional(Context->Language), &Text[1]);
    if (!Text[0])
        Text[0] = ch;
    AddResult(Context, Text);
}

static void Pinyin_Key(TYPING *Context, UINT vk, WCHAR ch, BOOL Shift)
{
    STATE *State = Context->State;

    if (!HasInput(State))
    {
        if (ch >= 'a' && ch <= 'z')
        {
            Dict_Refresh(Context->Language);
            Insert(State, ch);
            Pinyin_Look(Context);
        }
        else if (IsPrintable(ch))
            AddMark(Context, ch);
        return;
    }

    if (State->Listing && !Shift && vk >= '1' && vk <= '9')
    {
        Pinyin_Take(Context, State->iCandidate / PAGE_SIZE * PAGE_SIZE + vk - '1');
        return;
    }
    if (State->Listing && (ch == '-' || ch == '='))
        vk = ch == '-' ? VK_PRIOR : VK_NEXT;
    switch (vk)
    {
        case VK_SPACE:
            if (State->Listing)
                Pinyin_Take(Context, State->iCandidate);
            else
                Commit(Context);
            return;
        case VK_RETURN:
            Commit(Context);
            return;
        case VK_ESCAPE:
            Cancel(Context);
            return;
        case VK_BACK:
            if (State->Fixed[0])
            {
                /* take the picks back first */
                WCHAR All[ENGINE_MAX_INPUT * 2 + 2];
                StringCchCopyW(All, _countof(All), State->FixedInput);
                StringCchCatW(All, _countof(All), State->Input);
                StringCchCopyW(State->Input, _countof(State->Input), All);
                State->cch = State->Caret = lstrlenW(State->Input);
                State->Fixed[0] = State->FixedInput[0] = 0;
            }
            else
                Remove(State, State->cch - 1);
            Pinyin_Look(Context);
            return;
        case VK_LEFT:
            vk = VK_UP;
            break;
        case VK_RIGHT:
            vk = VK_DOWN;
            break;
    }
    if (State->Listing && Candidates_Key(Context, vk))
        return;
    if (IsLatin(ch) || ch == '\'')
    {
        if (lstrlenW(State->FixedInput) + State->cch >= ENGINE_MAX_INPUT)
            return;
        Insert(State, ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        Pinyin_Look(Context);
    }
    else if (IsPrintable(ch))
    {
        /* What is there now, and the mark behind it */
        while (State->Listing && State->cch)
            Pinyin_Take(Context, State->iCandidate);
        if (HasInput(State))
            Commit(Context);
        AddMark(Context, ch);
    }
}

static void Zhuyin_Typed(TYPING *Context, UINT vk, WCHAR ch, BOOL Shift)
{
    STATE *State = Context->State;
    BOOL Partial = State->Initial || State->Medial || State->Final;
    WCHAR Syllable;
    int i, cFixed;

    if (State->Listing)
    {
        if (!Shift && vk >= '1' && vk <= '9')
        {
            i = State->iCandidate / PAGE_SIZE * PAGE_SIZE + vk - '1';
            if (i >= State->cCandidates)
                return;
            State->iCandidate = i;
            vk = VK_RETURN;
        }
        if (vk == VK_RETURN || vk == VK_SPACE)
        {
            TakeCandidate(Context, State->iCandidate);
            Candidates_Close(Context);
            if (State->iClause + 1 < State->cClauses)
                State->iClause++;
            return;
        }
        if (vk == VK_ESCAPE)
        {
            Candidates_Close(Context);
            return;
        }
        if (Candidates_Key(Context, vk))
            return;
        Candidates_Close(Context);
    }

    switch (vk)
    {
        case VK_BACK:
            if (State->Final)
                State->Final = 0;
            else if (State->Medial)
                State->Medial = 0;
            else if (State->Initial)
                State->Initial = 0;
            else
            {
                Remove(State, State->cch - 1);
                State->Caret = State->cch;
                Reconvert(Context, 0, FALSE);
                State->iClause = max(State->cClauses - 1, 0);
            }
            return;
        case VK_ESCAPE:
            if (Partial)
                State->Initial = State->Medial = State->Final = 0;
            else
                Cancel(Context);
            return;
        case VK_RETURN:
            Commit(Context);
            return;
        case VK_LEFT:
            State->iClause = max(State->iClause - 1, 0);
            return;
        case VK_RIGHT:
            State->iClause = min(State->iClause + 1, max(State->cClauses - 1, 0));
            return;
        case VK_HOME:
            State->iClause = 0;
            return;
        case VK_END:
            State->iClause = max(State->cClauses - 1, 0);
            return;
        case VK_SPACE:
            if (Partial)
                break;
            /* fall through */
        case VK_DOWN:
            if (!Partial)
                OpenClause(Context);
            return;
    }

    if (ch == ' ' || (!Shift && Zhuyin_IsKey(ch)))
    {
        if (!HasInput(State))
            Dict_Refresh(Context->Language);
        if (!Zhuyin_Key(State, ch, &Syllable) || State->cch >= ENGINE_MAX_INPUT)
            return;
        State->Caret = State->cch;
        Insert(State, Syllable);
        /* What the user picked stays, up to the last one of these */
        for (cFixed = 0, i = 0; i < State->cClauses; i++)
        {
            if (State->Picked[i])
                cFixed = i + 1;
        }
        Reconvert(Context, cFixed, TRUE);
        State->iClause = max(State->cClauses - 1, 0);
    }
    else if (IsPrintable(ch))
    {
        if (HasInput(State))
            Commit(Context);
        AddMark(Context, ch);
    }
}

static void Hangul_Typed(TYPING *Context, UINT vk, WCHAR ch, BOOL Shift)
{
    STATE *State = Context->State;
    WCHAR Text[ENGINE_MAX_TEXT];

    if (State->Listing)
    {
        if (!Shift && vk >= '1' && vk <= '9')
        {
            int i = State->iCandidate / PAGE_SIZE * PAGE_SIZE + vk - '1';
            if (i >= State->cCandidates)
                return;
            State->iCandidate = i;
            vk = VK_RETURN;
        }
        if (vk == VK_RETURN || vk == VK_SPACE)
        {
            if (Candidates_Text(Context, State->iCandidate, Text))
            {
                WCHAR Syllable = Hangul_Text(State);
                if (State->iCandidate)
                    Dict_Learn(Context->Language, &Syllable, 1, Text);
                AddResult(Context, Text);
                Cancel(Context);
            }
            return;
        }
        if (vk == VK_ESCAPE || vk == VK_HANJA || vk == VK_CONTROL)
        {
            Candidates_Close(Context);
            return;
        }
        if (Candidates_Key(Context, vk))
            return;
        Candidates_Close(Context);
    }

    if (vk == VK_HANJA || vk == VK_CONTROL)
    {
        Text[0] = Hangul_Text(State);
        if (Text[0])
            Candidates_Open(Context, Text, 1, 0, 1, NULL);
        return;
    }
    if (vk == VK_BACK)
    {
        Hangul_Back(State);
        return;
    }
    if (Hangul_Key(State, ch, &Text[0]) && Text[0])
    {
        Text[1] = 0;
        AddResult(Context, Text);
    }
}

/* ---- Which keys are ours ------------------------------------------------------------------- */

static BOOL IsPasswordBox(HWND hWnd)
{
    WCHAR Class[16];

    if (!(GetWindowLongPtrW(hWnd, GWL_STYLE) & ES_PASSWORD) || !GetClassNameW(hWnd, Class, _countof(Class)))
        return FALSE;
    return !lstrcmpiW(Class, L"Edit") || !_wcsnicmp(Class, L"RichEdit", 8);
}

static BOOL IsNavigation(UINT vk)
{
    return vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_HOME || vk == VK_END ||
           vk == VK_PRIOR || vk == VK_NEXT;
}

/* With a composition almost every key is ours: the program must not move the caret under it */
static BOOL WantKey(TYPING *Context, UINT vk, WCHAR ch, BOOL Caps)
{
    STATE *State = Context->State;
    BOOL Has = HasInput(State);

    if (vk == VK_SHIFT || vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL || vk == VK_LWIN ||
        vk == VK_RWIN || vk == VK_SNAPSHOT || (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2))
        return FALSE;

    switch (State->Language)
    {
        case LANG_KOREAN:
            if (vk == VK_HANJA)
                return Has;
            if (State->Listing)
                return TRUE;
            return IsLatin(ch) || (Has && vk == VK_BACK);
        case LANG_JAPANESE:
            if (Has)
                return vk != VK_CONTROL && vk != VK_MENU;
            /* The number pad gives plain digits */
            return (IsPrintable(ch) && !(vk >= VK_NUMPAD0 && vk <= VK_DIVIDE)) || ch == ' ';
        case LANG_CHINESE:
            if (Has)
                return vk != VK_CONTROL && vk != VK_MENU;
            if (Caps || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) || !IsPrintable(ch))
                return FALSE;
            if (IsTraditional(Context->Language) && Zhuyin_IsKey(ch))
                return TRUE;
            if (!IsTraditional(Context->Language) && ch >= 'a' && ch <= 'z')
                return TRUE;
            else
            {
                BOOL Double = State->OpenDouble, Single = State->OpenSingle;
                WCHAR Second, Mark = Chinese_Mark(State, ch, IsTraditional(Context->Language), &Second);
                State->OpenDouble = Double;
                State->OpenSingle = Single;
                return Mark != 0;
            }
    }
    return FALSE;
}

static WCHAR KeyToChar(UINT vk, UINT Scan, const BYTE *Keys)
{
    WCHAR Text[4] = { 0 };

    if (vk == VK_PACKET)
        return 0;
    return ToUnicode(vk, Scan & 0xFF, Keys, Text, _countof(Text), 0) == 1 ? Text[0] : 0;
}

/* Commit now and tell the program right away, before it gets the key itself */
static void CommitNow(TYPING *Context)
{
    if (!HasInput(Context->State))
        return;
    Commit(Context);
    Update(Context);
    Context_Send(Context);
}

static void Toggle(TYPING *Context)
{
    INPUTCONTEXT *pIC = Context->pIC;

    CommitNow(Context);
    if (Context->State->Language == LANG_JAPANESE)
        ImmSetOpenStatus(Context->hIMC, !pIC->fOpen);
    else if (!pIC->fOpen)
        ImmSetOpenStatus(Context->hIMC, TRUE);
    else
        ImmSetConversionStatus(Context->hIMC, pIC->fdwConversion ^ IME_CMODE_NATIVE, pIC->fdwSentence);
}

BOOL WINAPI ImeProcessKey(HIMC hIMC, UINT vk, LPARAM lParam, CONST LPBYTE Keys)
{
    TYPING Context;
    BOOL Up = (HIWORD(lParam) & KF_UP) != 0, Again = (HIWORD(lParam) & KF_REPEAT) != 0;
    BOOL Extended = (HIWORD(lParam) & KF_EXTENDED) != 0, Mine = FALSE;
    BOOL Ctrl = (Keys[VK_CONTROL] & 0x80) != 0, Alt = (Keys[VK_MENU] & 0x80) != 0;
    static DWORD s_ShiftTime;
    WORD Language;

    vk = LOWORD(vk);
    if (vk == VK_PROCESSKEY || vk == VK_PACKET || !Context_Open(&Context, hIMC))
        return FALSE;
    if (IsPasswordBox(Context.pIC->hWnd))
        goto Done;
    Language = Context.State->Language;

    /* The keys that switch. 0xF3 and 0xF4 are the half-width/full-width key of Japanese keyboards */
    if (Language == LANG_CHINESE && vk == VK_SHIFT)
    {
        if (!Up && !Again)
        {
            Context.State->ShiftAlone = !Ctrl && !Alt;
            s_ShiftTime = GetTickCount();
        }
        else if (Up && Context.State->ShiftAlone && GetTickCount() - s_ShiftTime < 500)
        {
            Context.State->ShiftAlone = FALSE;
            Toggle(&Context);
        }
        goto Done;
    }
    if (Up)
        goto Done;
    Context.State->ShiftAlone = FALSE;
    if (Language == LANG_KOREAN && !Again &&
        (vk == VK_HANGUL || (vk == VK_MENU && Extended) ||
         (vk == VK_SPACE && (Keys[VK_SHIFT] & 0x80) && !Ctrl && !Alt)))
    {
        Toggle(&Context);
        Mine = TRUE;
        goto Done;
    }
    /* Not VK_KANJI (Alt and that key): it's a hotkey, so imm32 switches by itself after this */
    if (Language == LANG_JAPANESE && !Again && (vk == 0xF3 || vk == 0xF4 || (vk == VK_OEM_3 && Alt && !Ctrl)))
    {
        Toggle(&Context);
        Mine = TRUE;
        goto Done;
    }

    if (!IsOn(&Context))
        goto Done;
    if (Language == LANG_KOREAN && vk == VK_CONTROL)
    {
        Mine = Extended && !Again && HasInput(Context.State);
        goto Done;
    }
    if (vk == VK_CONTROL || vk == VK_MENU)
        goto Done;
    if (Ctrl || Alt)
    {
        CommitNow(&Context);
        goto Done;
    }
    Mine = WantKey(&Context, vk, KeyToChar(vk, HIWORD(lParam), Keys), Keys[VK_CAPITAL] & 1);
    if (!Mine && Language == LANG_KOREAN && vk != VK_SHIFT && vk != VK_CAPITAL)
        CommitNow(&Context);

Done:
    Context_Close(&Context);
    return Mine;
}

UINT WINAPI ImeToAsciiEx(UINT vk, UINT Scan, CONST LPBYTE Keys, LPTRANSMSGLIST List, UINT fuState, HIMC hIMC)
{
    TYPING Context;
    BOOL Shift = (Keys[VK_SHIFT] & 0x80) != 0;
    WCHAR ch;
    UINT i, c;

    vk = LOWORD(vk);
    if ((Scan & KF_UP) || !Context_Open(&Context, hIMC))
        return 0;
    if (!IsOn(&Context) || vk == VK_HANGUL || vk == VK_MENU ||
        (Context.State->Language == LANG_JAPANESE &&
         (vk == VK_KANJI || vk == 0xF3 || vk == 0xF4 || (vk == VK_OEM_3 && (Keys[VK_MENU] & 0x80)))))
    {
        Context_Close(&Context);
        return 0;
    }
    ch = KeyToChar(vk, Scan, Keys);
    if (vk == VK_HANJA || IsNavigation(vk))
        ch = 0;

    switch (Context.State->Language)
    {
        case LANG_JAPANESE:
            Japanese_Key(&Context, vk, ch, Shift);
            break;
        case LANG_CHINESE:
            if (IsTraditional(Context.Language))
                Zhuyin_Typed(&Context, vk, ch, Shift);
            else
                Pinyin_Key(&Context, vk, ch, Shift);
            break;
        case LANG_KOREAN:
            Hangul_Typed(&Context, vk, ch, Shift);
            break;
    }
    Update(&Context);

    c = min(Context.cEvents, List->uMsgCount);
    for (i = 0; i < c; i++)
        List->TransMsg[i] = Context.Events[i];
    Context_Close(&Context);
    return c;
}

/* ---- What programs ask for ----------------------------------------------------------------- */

BOOL WINAPI NotifyIME(HIMC hIMC, DWORD Action, DWORD Index, DWORD_PTR Value)
{
    TYPING Context;
    STATE *State;
    BOOL Ok = TRUE;

    if (!Context_Open(&Context, hIMC))
        return FALSE;
    State = Context.State;
    switch (Action)
    {
        case NI_COMPOSITIONSTR:
            switch (Index)
            {
                case CPS_COMPLETE:
                    if (HasInput(State))
                        Commit(&Context);
                    break;
                case CPS_CANCEL:
                    Cancel(&Context);
                    break;
                case CPS_CONVERT:
                    if (State->Language == LANG_JAPANESE && HasInput(State) && !State->Converted)
                        Japanese_Key(&Context, VK_CONVERT, 0, FALSE);
                    break;
                case CPS_REVERT:
                    if (State->Language == LANG_JAPANESE && State->Converted)
                        Japanese_Key(&Context, VK_NONCONVERT, 0, FALSE);
                    break;
                default:
                    Ok = FALSE;
            }
            break;

        case NI_CONTEXTUPDATED:
            if ((Value == IMC_SETOPENSTATUS || Value == IMC_SETCONVERSIONMODE) && !IsOn(&Context) && HasInput(State))
                Commit(&Context);
            break;

        case NI_OPENCANDIDATE:
            Ok = !Index;
            if (Ok && !State->Listing && State->cClauses)
                OpenClause(&Context);
            break;
        case NI_CLOSECANDIDATE:
            Candidates_Close(&Context);
            break;
        case NI_SELECTCANDIDATESTR:
            Ok = !Index && State->Listing && Value < (DWORD_PTR)State->cCandidates;
            if (!Ok)
                break;
            Candidates_Select(&Context, (int)Value);
            /* As with the number keys */
            if (State->Language == LANG_JAPANESE)
            {
                TakeCandidate(&Context, (int)Value);
                Candidates_Close(&Context);
            }
            else if (State->Language == LANG_KOREAN)
                Hangul_Typed(&Context, VK_RETURN, 0, FALSE);
            else if (IsTraditional(Context.Language))
                Zhuyin_Typed(&Context, VK_RETURN, 0, FALSE);
            else
                Pinyin_Take(&Context, (int)Value);
            break;
        case NI_SETCANDIDATE_PAGESTART:
            Ok = State->Listing;
            if (Ok)
            {
                Candidates_Select(&Context, (int)min(Value, MAX_CANDIDATES));
                Emit(&Context, WM_IME_NOTIFY, IMN_CHANGECANDIDATE, 1);
            }
            break;
        default:
            Ok = FALSE;
    }
    if (Ok && Action != NI_CLOSECANDIDATE && Action != NI_SETCANDIDATE_PAGESTART)
        Update(&Context);
    Context_Send(&Context);
    Context_Close(&Context);
    return Ok;
}

BOOL WINAPI ImeSelect(HIMC hIMC, BOOL fSelect)
{
    INPUTCONTEXT *pIC;
    STATE *State;
    TYPING Context;

    if (!hIMC)
        return TRUE;
    if (!fSelect)
    {
        /* The new keyboard is the thread's already, so don't reset the state by its language */
        pIC = ImmLockIMC(hIMC);
        if (!pIC)
            return FALSE;
        if (ImmGetIMCCSize(pIC->hPrivate) >= sizeof(STATE) && (State = ImmLockIMCC(pIC->hPrivate)) != NULL)
        {
            ZeroMemory(State, sizeof(*State));
            ImmUnlockIMCC(pIC->hPrivate);
        }
        ImmUnlockIMC(hIMC);
        return TRUE;
    }

    if (!Context_Open(&Context, hIMC))
        return FALSE;
    Context.State->Composing = FALSE;
    State_Reset(Context.State);
    Context.pIC->fOpen = TRUE;
    Context.pIC->fdwConversion = IME_CMODE_NATIVE;
    if (Context.State->Language == LANG_JAPANESE)
        Context.pIC->fdwConversion |= IME_CMODE_FULLSHAPE | IME_CMODE_ROMAN;
    Context.pIC->fdwSentence = IME_SMODE_PHRASEPREDICT;
    Context.pIC->fdwInit |= INIT_CONVERSION | INIT_SENTENCE;
    Context_Close(&Context);
    return TRUE;
}

BOOL WINAPI ImeSetActiveContext(HIMC hIMC, BOOL fFlag)
{
    return TRUE;
}

BOOL WINAPI ImeInquire(LPIMEINFO Info, LPWSTR Class, DWORD Flags)
{
    if (Flags & IME_SYSINFO_WINLOGON)
        return FALSE; /* a password is typed key by key */
    ZeroMemory(Info, sizeof(*Info));
    Info->dwPrivateDataSize = sizeof(STATE);
    Info->fdwProperty = IME_PROP_UNICODE | IME_PROP_AT_CARET | IME_PROP_CANDLIST_START_FROM_1 |
                        IME_PROP_NEED_ALTKEY | IME_PROP_COMPLETE_ON_UNSELECT;
    Info->fdwConversionCaps = IME_CMODE_NATIVE;
    if (PRIMARYLANGID(CurrentLanguage()) == LANG_JAPANESE)
        Info->fdwConversionCaps |= IME_CMODE_FULLSHAPE | IME_CMODE_ROMAN;
    Info->fdwSentenceCaps = IME_SMODE_PHRASEPREDICT;
    lstrcpyW(Class, UI_CLASS);
    return TRUE;
}

DWORD WINAPI ImeConversionList(HIMC hIMC, LPCWSTR Source, LPCANDIDATELIST List, DWORD cbList, UINT Flag)
{
    ENGINE_CANDIDATE *Items;
    DWORD cb = 0;
    int c, cch = Source ? lstrlenW(Source) : 0;

    if (Flag != GCL_CONVERSION || cch < 1 || cch > ENGINE_MAX_INPUT)
        return 0;
    Items = HeapAlloc(GetProcessHeap(), 0, MAX_CANDIDATES * sizeof(*Items));
    if (!Items)
        return 0;
    c = Dict_Candidates(CurrentLanguage(), Source, cch, 0, cch, Items, MAX_CANDIDATES);
    if (c)
        cb = FillCandidateList(Items, c, cbList ? List : NULL, cbList);
    HeapFree(GetProcessHeap(), 0, Items);
    return cb;
}

/* The settings: there is just one thing to do */
BOOL WINAPI ImeConfigure(HKL hKL, HWND hWnd, DWORD Mode, LPVOID Data)
{
    WCHAR Title[64], Text[512];

    if (Mode == IME_CONFIG_REGISTERWORD)
        return FALSE;
    LoadStringW(g_hInst, IDS_TITLE, Title, _countof(Title));
    LoadStringW(g_hInst, IDS_FORGET, Text, _countof(Text));
    if (MessageBoxW(hWnd, Text, Title, MB_YESNO | MB_DEFBUTTON2) == IDYES)
    {
        Dict_Forget();
        LoadStringW(g_hInst, IDS_FORGOTTEN, Text, _countof(Text));
        MessageBoxW(hWnd, Text, Title, MB_OK);
    }
    return TRUE;
}

BOOL WINAPI ImeRegisterWord(LPCWSTR Reading, DWORD Style, LPCWSTR String)
{
    if (!Reading || !String || !*Reading || !*String || lstrlenW(Reading) > ENGINE_MAX_INPUT)
        return FALSE;
    Dict_Learn(CurrentLanguage(), Reading, lstrlenW(Reading), String);
    return TRUE;
}

BOOL WINAPI ImeUnregisterWord(LPCWSTR Reading, DWORD Style, LPCWSTR String)
{
    return FALSE;
}

UINT WINAPI ImeGetRegisterWordStyle(UINT nItem, LPSTYLEBUFW Styles)
{
    return 0;
}

UINT WINAPI ImeEnumRegisterWord(REGISTERWORDENUMPROCW Proc, LPCWSTR Reading, DWORD Style, LPCWSTR String, LPVOID Data)
{
    return 0;
}

BOOL WINAPI ImeSetCompositionString(HIMC hIMC, DWORD Index, LPCVOID Comp, DWORD cbComp, LPCVOID Read, DWORD cbRead)
{
    return FALSE;
}

LRESULT WINAPI ImeEscape(HIMC hIMC, UINT Escape, LPVOID Data)
{
    return 0;
}

BOOL WINAPI ImeDestroy(UINT Reserved)
{
    return !Reserved;
}

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID Reserved)
{
    switch (Reason)
    {
        case DLL_PROCESS_ATTACH:
            g_hInst = hInstance;
            DisableThreadLibraryCalls(hInstance);
            Dict_Init();
            return UI_Register();
        case DLL_PROCESS_DETACH:
            UI_Unregister();
            if (!Reserved)
                Dict_Free();
            break;
    }
    return TRUE;
}
