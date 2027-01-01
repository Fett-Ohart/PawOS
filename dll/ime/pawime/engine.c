/*
 * PROJECT:     PawOS typing helper (IME)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     From sounds to characters: Japanese, Chinese, Korean. Knows nothing about windows.
 *
 * How it decides: every word that fits somewhere in the input is a stepping stone, rare words cost
 * more, and (in Japanese) so do words that don't go well together. The cheapest way across wins.
 */

#include "engine.h"
#include <stdlib.h>
#include <string.h>

#define COST_NEVER      0x3FFFFFFF
#define COST_UNKNOWN    400     /* a character that no word covers */
#define COST_PARTIAL    30      /* pinyin: the last syllable isn't finished */
#define COST_LEANING    35      /* a particle with nothing before it to lean on */
#define COST_LETTER     25      /* pinyin: only the first letter of a syllable, each */

#define V_HIRAGANA 0xFF
#define V_KATAKANA 0xFE

typedef struct _WORDREF
{
    WORD Pair;
    BYTE Cost;
    BYTE Length;        /* or V_* */
    const BYTE *Text;   /* maybe not aligned */
} WORDREF;

typedef struct _KEYREF
{
    BYTE Key[256];
    int cbKey;
    int cWords;
    const BYTE *Words;  /* the first one */
    const BYTE *Next;   /* the key after this one */
    DWORD Block;
    int InBlock;
} KEYREF;

static DWORD U32(const BYTE *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((DWORD)p[3] << 24);
}

static WORD U16(const BYTE *p)
{
    return (WORD)(p[0] | (p[1] << 8));
}

static int Len(const WCHAR *s)
{
    int n = 0;
    while (s[n]) n++;
    return n;
}

static BOOL Same(const WCHAR *a, const WCHAR *b)
{
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

BOOL Engine_Open(ENGINE *Engine, const void *File, size_t Size)
{
    const BYTE *p = File;

    memset(Engine, 0, sizeof(*Engine));
    if (Size < 64 || memcmp(p, "PAWD", 4) || U32(p + 4) != 1 || U32(p + 56) > Size)
        return FALSE;

    Engine->Base = p;
    Engine->Size = U32(p + 56);
    Engine->Kind = U32(p + 8);
    Engine->Blocks = U32(p + 16);
    Engine->Index = U32(p + 20);
    Engine->Pairs = U32(p + 24);
    Engine->cPairs = U32(p + 28);
    Engine->Extra = U32(p + 32);
    Engine->cbExtra = U32(p + 36);
    Engine->Matrix = U32(p + 40);
    Engine->nMatrix = U32(p + 44);
    Engine->Data = U32(p + 48);
    Engine->cbData = U32(p + 52);
    return Engine->Blocks &&
           Engine->Index <= Engine->Size && Engine->Blocks <= (Engine->Size - Engine->Index) / 4 &&
           Engine->Pairs <= Engine->Size && Engine->cPairs <= (Engine->Size - Engine->Pairs) / 4 &&
           Engine->Extra <= Engine->Size && Engine->cbExtra <= Engine->Size - Engine->Extra &&
           Engine->nMatrix < 0x10000 && Engine->Matrix <= Engine->Size &&
           (size_t)Engine->nMatrix * Engine->nMatrix <= Engine->Size - Engine->Matrix &&
           Engine->Data <= Engine->Size && Engine->cbData <= Engine->Size - Engine->Data;
}

/* ---- The dictionary ---------------------------------------------------------------------- */

static const BYTE *NextWord(const ENGINE *Engine, const BYTE *p, WORDREF *Word)
{
    const BYTE *End = Engine->Base + Engine->Data + Engine->cbData;

    if (End - p < 4)
        return NULL;
    Word->Pair = U16(p);
    Word->Cost = p[2];
    Word->Length = p[3];
    Word->Text = p + 4;
    p += 4;
    if (Word->Length < V_KATAKANA)
    {
        if (End - p < Word->Length * 2)
            return NULL;
        p += Word->Length * 2;
    }
    return p;
}

static BOOL ReadKey(const ENGINE *Engine, const BYTE *p, KEYREF *Key)
{
    const BYTE *End = Engine->Base + Engine->Data + Engine->cbData;
    WORDREF Word;
    int i, Shared, New;

    if (End - p < 3)
        return FALSE;
    Shared = p[0];
    New = p[1];
    if (Shared > Key->cbKey || Shared + New > 255 || End - p < New + 3)
        return FALSE;
    memcpy(Key->Key + Shared, p + 2, New);
    Key->cbKey = Shared + New;
    p += 2 + New;
    Key->cWords = *p++;
    Key->Words = p;
    for (i = 0; i < Key->cWords; i++)
    {
        p = NextWord(Engine, p, &Word);
        if (!p)
            return FALSE;
    }
    Key->Next = p;
    return TRUE;
}

static BOOL OpenBlock(const ENGINE *Engine, DWORD Block, KEYREF *Key)
{
    DWORD Offset;

    if (Block >= Engine->Blocks)
        return FALSE;
    Offset = U32(Engine->Base + Engine->Index + Block * 4);
    if (Offset >= Engine->cbData)
        return FALSE;
    Key->cbKey = 0;
    Key->Block = Block;
    Key->InBlock = 0;
    return ReadKey(Engine, Engine->Base + Engine->Data + Offset, Key);
}

static BOOL NextKey(const ENGINE *Engine, KEYREF *Key)
{
    if (++Key->InBlock >= 16)
        return OpenBlock(Engine, Key->Block + 1, Key);
    if (Key->Block + 1 == Engine->Blocks &&
        Key->Next >= Engine->Base + Engine->Data + Engine->cbData - 2)
    {
        return FALSE;
    }
    return ReadKey(Engine, Key->Next, Key);
}

static int CompareKey(const BYTE *a, int cba, const BYTE *b, int cbb)
{
    int d = memcmp(a, b, cba < cbb ? cba : cbb);
    return d ? d : cba - cbb;
}

/* The first key that isn't smaller */
static BOOL FindKey(const ENGINE *Engine, const BYTE *Wanted, int cb, KEYREF *Key)
{
    DWORD Low = 0, High = Engine->Blocks, Mid;

    while (High - Low > 1)
    {
        Mid = Low + (High - Low) / 2;
        if (!OpenBlock(Engine, Mid, Key))
            return FALSE;
        if (CompareKey(Key->Key, Key->cbKey, Wanted, cb) <= 0)
            Low = Mid;
        else
            High = Mid;
    }
    if (!OpenBlock(Engine, Low, Key))
        return FALSE;
    while (CompareKey(Key->Key, Key->cbKey, Wanted, cb) < 0)
    {
        if (!NextKey(Engine, Key))
            return FALSE;
    }
    return TRUE;
}

static BOOL IsKey(const KEYREF *Key, const BYTE *Wanted, int cb)
{
    return Key->cbKey == cb && !memcmp(Key->Key, Wanted, cb);
}

static BOOL HasPrefix(const KEYREF *Key, const BYTE *Wanted, int cb)
{
    return Key->cbKey >= cb && !memcmp(Key->Key, Wanted, cb);
}

/* The text of a word. Key: the characters that the user typed for it */
static int WordText(const WORDREF *Word, const WCHAR *Input, int cch, WCHAR *Out, int cchOut)
{
    int i, n = Word->Length >= V_KATAKANA ? cch : Word->Length;

    if (n >= cchOut)
        n = cchOut - 1;
    for (i = 0; i < n; i++)
    {
        if (Word->Length == V_HIRAGANA)
            Out[i] = Input[i];
        else if (Word->Length == V_KATAKANA)
            Out[i] = Input[i] >= 0x3041 && Input[i] <= 0x3096 ? Input[i] + 0x60 : Input[i];
        else
            Out[i] = U16(Word->Text + i * 2);
    }
    Out[n] = 0;
    return n;
}

/* ---- Letters to key bytes ---------------------------------------------------------------- */

/* Japanese, zhuyin and Hangul: one character of input is always the same bytes. 0: no such key */
static int CharToKey(const ENGINE *Engine, WCHAR ch, BYTE *Key)
{
    switch (Engine->Kind)
    {
        case ENGINE_JAPANESE:
            if (ch >= 0x3041 && ch <= 0x3096)
                Key[0] = (BYTE)(ch - 0x3040);
            else if (ch == 0x30FC)
                Key[0] = 0x60;
            else
                return 0;
            return 1;

        case ENGINE_ZHUYIN:
        case ENGINE_HANJA:
            Key[0] = (BYTE)(ch >> 8);
            Key[1] = (BYTE)ch;
            return 2;
    }
    return 0;
}

static int TextToKey(const ENGINE *Engine, const WCHAR *Input, int cch, BYTE *Key)
{
    int i, n, cb = 0;

    for (i = 0; i < cch; i++)
    {
        if (cb + 2 > ENGINE_MAX_KEY)
            return 0;
        n = CharToKey(Engine, Input[i], Key + cb);
        if (!n)
            return 0;
        cb += n;
    }
    return cb;
}

/* The next syllable of the pinyin table */
static const BYTE *NextSyllable(const ENGINE *Engine, const BYTE *p)
{
    if (!p)
        p = Engine->Base + Engine->Extra;
    else
        p += 3 + strlen((const char *)p + 2);
    if (p + 3 > Engine->Base + Engine->Extra + Engine->cbExtra || !p[0])
        return NULL;
    return p;
}

static WCHAR Lower(WCHAR ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch;
}

/* How many letters do a syllable and the input share? */
static int MatchSyllable(const BYTE *Syllable, const WCHAR *Input, int cch)
{
    int i;
    for (i = 0; i < cch && Syllable[2 + i] && Syllable[2 + i] == Lower(Input[i]); i++);
    return i;
}

/* ---- The lattice --------------------------------------------------------------------------- */

typedef struct _NODE
{
    int Start, End;
    int Cost;       /* from the start of the input to the end of this word */
    int From;       /* the node before, -1: none */
    WORD Left, Right;
    int Next;       /* the next node with the same end */
    WORDREF Word;   /* Text NULL and Length 0: just the characters of the input */
    const WCHAR *UserText;
} NODE;

typedef struct _LATTICE
{
    ENGINE *Engine;
    const WCHAR *Input;
    int cch;
    NODE *Nodes;
    int cNodes, cMaxNodes;
    int Ends[ENGINE_MAX_INPUT + 1];
    BOOL Failed;
    BOOL Part;      /* this is the rest of something, so it may start with an ending */
} LATTICE;

static BOOL Lattice_Init(LATTICE *Lattice, ENGINE *Engine, const WCHAR *Input, int cch)
{
    int i;

    memset(Lattice, 0, sizeof(*Lattice));
    if (cch > ENGINE_MAX_INPUT)
        return FALSE;
    Lattice->Engine = Engine;
    Lattice->Input = Input;
    Lattice->cch = cch;
    for (i = 0; i <= cch; i++)
        Lattice->Ends[i] = -1;
    return TRUE;
}

static int Connection(const ENGINE *Engine, int Left, int Right)
{
    if (!Engine->nMatrix)
        return 0;
    if (Left >= (int)Engine->nMatrix || Right >= (int)Engine->nMatrix)
        return 255;
    return Engine->Base[Engine->Matrix + (size_t)Left * Engine->nMatrix + Right];
}

static int BestBefore(const LATTICE *Lattice, int Start, int Left, int *From)
{
    int i, Cost, Best = COST_NEVER;

    *From = -1;
    if (!Start)
    {
        Cost = Connection(Lattice->Engine, 0, Left);
        if (Lattice->Engine->nMatrix && Left < (int)Lattice->Engine->cbExtra &&
            Lattice->Engine->Base[Lattice->Engine->Extra + Left] == 1 && !Lattice->Part)
        {
            Cost += COST_LEANING;
        }
        return Cost;
    }
    for (i = Lattice->Ends[Start]; i >= 0; i = Lattice->Nodes[i].Next)
    {
        Cost = Lattice->Nodes[i].Cost + Connection(Lattice->Engine, Lattice->Nodes[i].Right, Left);
        if (Cost < Best)
        {
            Best = Cost;
            *From = i;
        }
    }
    return Best;
}

static void AddNode(LATTICE *Lattice, int Start, int End, const WORDREF *Word, int Cost,
                    const WCHAR *UserText)
{
    ENGINE *Engine = Lattice->Engine;
    NODE *Node;
    int From, i, Left = 0, Right = 0, Before;

    if (Word->Pair < Engine->cPairs)
    {
        Left = U16(Engine->Base + Engine->Pairs + Word->Pair * 4);
        Right = U16(Engine->Base + Engine->Pairs + Word->Pair * 4 + 2);
    }

    Before = BestBefore(Lattice, Start, Left, &From);
    if (Before >= COST_NEVER)
        return;
    Cost += Before;

    /* Of all the ways to get here with the same class behind us, only the best can win */
    for (i = Lattice->Ends[End]; i >= 0; i = Lattice->Nodes[i].Next)
    {
        if (Lattice->Nodes[i].Right == Right)
            break;
    }
    if (i >= 0)
    {
        Node = &Lattice->Nodes[i];
        if (Node->Cost <= Cost)
            return;
    }
    else
    {
        if (Lattice->cNodes == Lattice->cMaxNodes)
        {
            int cNew = Lattice->cMaxNodes ? Lattice->cMaxNodes * 2 : 256;
            NODE *New = realloc(Lattice->Nodes, cNew * sizeof(NODE));
            if (!New)
            {
                Lattice->Failed = TRUE;
                return;
            }
            Lattice->Nodes = New;
            Lattice->cMaxNodes = cNew;
        }
        Node = &Lattice->Nodes[Lattice->cNodes];
        Node->Next = Lattice->Ends[End];
        Lattice->Ends[End] = Lattice->cNodes++;
    }
    Node->Start = Start;
    Node->End = End;
    Node->Cost = Cost;
    Node->From = From;
    Node->Left = (WORD)Left;
    Node->Right = (WORD)Right;
    Node->Word = *Word;
    Node->UserText = UserText;
}

static void AddWords(LATTICE *Lattice, int Start, int End, const KEYREF *Key, int Extra)
{
    const BYTE *p = Key->Words;
    WORDREF Word;
    int i;

    for (i = 0; i < Key->cWords && p; i++)
    {
        p = NextWord(Lattice->Engine, p, &Word);
        if (p)
            AddNode(Lattice, Start, End, &Word, Word.Cost + Extra, NULL);
    }
}

/* Words that the user picked before, for engines without classes */
static void AddUserWords(LATTICE *Lattice, int Start, int End, const BYTE *Key, int cbKey, int Extra)
{
    ENGINE *Engine = Lattice->Engine;
    WORDREF Word = { 0 };
    int i;

    if (Engine->nMatrix)
        return;
    for (i = Engine->cUser - 1; i >= 0; i--)
    {
        if (CompareKey(Engine->User[i].Key, Engine->User[i].cbKey, Key, cbKey) != 0)
            continue;
        AddNode(Lattice, Start, End, &Word, 60 + Extra, Engine->User[i].Text);
        break; /* the newest */
    }
}

/* Pinyin: all words that start here, syllable by syllable */
static void PinyinWords(LATTICE *Lattice, int Start, int Pos, BYTE *Key, int cbKey)
{
    ENGINE *Engine = Lattice->Engine;
    const WCHAR *Input = Lattice->Input;
    const BYTE *Syllable = NULL;
    KEYREF Found;
    int Match, Rest, End;

    while (Pos < Lattice->cch && Input[Pos] == '\'')
        Pos++;
    Rest = Lattice->cch - Pos;
    if (!Rest || cbKey + 2 > 16)
        return;

    while ((Syllable = NextSyllable(Engine, Syllable)) != NULL)
    {
        Match = MatchSyllable(Syllable, Input + Pos, Rest);
        if (!Match || (Syllable[2 + Match] && Match < Rest))
            continue;
        Key[cbKey] = Syllable[0];
        Key[cbKey + 1] = Syllable[1];
        if (!FindKey(Engine, Key, cbKey + 2, &Found) || !HasPrefix(&Found, Key, cbKey + 2))
        {
            /* Not in the dictionary, but maybe in the user's */
            if (!Syllable[2 + Match])
                AddUserWords(Lattice, Start, Pos + Match, Key, cbKey + 2, 0);
            continue;
        }
        End = Pos + Match;
        while (End < Lattice->cch && Input[End] == '\'')
            End++;
        if (Syllable[2 + Match]) /* only the beginning of it, at the end of the input */
        {
            if (IsKey(&Found, Key, cbKey + 2))
                AddWords(Lattice, Start, End, &Found, COST_PARTIAL);
            continue;
        }
        if (IsKey(&Found, Key, cbKey + 2))
            AddWords(Lattice, Start, End, &Found, 0);
        AddUserWords(Lattice, Start, End, Key, cbKey + 2, 0);
        PinyinWords(Lattice, Start, End, Key, cbKey + 2);
    }
}

/* The first letter of a syllable as in make_dicts.py, 0: none. zh, ch, sh are two letters */
static int PinyinInitial(const WCHAR *Input, int cch, BOOL Two)
{
    static const char Letters[] = "bpmfdtnlgkhjqx???rzcsyw";
    WCHAR ch = Lower(Input[0]);
    int i;

    if (Two)
    {
        if (cch < 2 || Lower(Input[1]) != 'h')
            return 0;
        return ch == 'z' ? 16 : ch == 'c' ? 17 : ch == 's' ? 18 : 0;
    }
    for (i = 0; Letters[i]; i++)
    {
        if (Letters[i] == ch)
            return i + 2;
    }
    return 0;
}

static void PinyinLetters(LATTICE *Lattice, int Start, int Pos, BYTE *Key, int cbKey)
{
    KEYREF Found;
    int Two, Initial;

    if (cbKey > 7)
        return;
    for (Two = 0; Two < 2 && Pos < Lattice->cch; Two++)
    {
        Initial = PinyinInitial(Lattice->Input + Pos, Lattice->cch - Pos, Two);
        if (!Initial)
            continue;
        Key[cbKey] = (BYTE)Initial;
        if (!FindKey(Lattice->Engine, Key, cbKey + 1, &Found) || !HasPrefix(&Found, Key, cbKey + 1))
        {
            continue;
        }
        if (cbKey > 1 && IsKey(&Found, Key, cbKey + 1))
            AddWords(Lattice, Start, Pos + 1 + Two, &Found, COST_LETTER * cbKey);
        PinyinLetters(Lattice, Start, Pos + 1 + Two, Key, cbKey + 1);
    }
}

static void AddUnknown(LATTICE *Lattice, int Start)
{
    WORDREF Word = { 0 };
    AddNode(Lattice, Start, Start + 1, &Word, COST_UNKNOWN, NULL);
}

/* No Japanese word begins with a small letter, or with the line that makes a vowel long */
static BOOL CanBegin(const ENGINE *Engine, WCHAR ch)
{
    if (Engine->Kind != ENGINE_JAPANESE)
        return TRUE;
    return !(ch == 0x3041 || ch == 0x3043 || ch == 0x3045 || ch == 0x3047 || ch == 0x3049 ||
             ch == 0x3063 || ch == 0x3083 || ch == 0x3085 || ch == 0x3087 || ch == 0x30FC);
}

static void Lattice_Fill(LATTICE *Lattice)
{
    ENGINE *Engine = Lattice->Engine;
    BYTE Key[ENGINE_MAX_KEY + 2];
    KEYREF Found;
    int Start, End, cb, n;

    for (Start = 0; Start < Lattice->cch; Start++)
    {
        if (Start && Lattice->Ends[Start] < 0)
            continue; /* no way leads here */

        AddUnknown(Lattice, Start);
        if (Engine->Kind == ENGINE_PINYIN)
        {
            PinyinWords(Lattice, Start, Start, Key, 0);
            Key[0] = 0xF0;
            PinyinLetters(Lattice, Start, Start, Key, 1);
            continue;
        }

        for (End = Start, cb = 0; End < Lattice->cch && cb + 2 <= ENGINE_MAX_KEY; End++)
        {
            n = CharToKey(Engine, Lattice->Input[End], Key + cb);
            if (!n)
                break;
            cb += n;
            if (End + 1 < Lattice->cch && !CanBegin(Engine, Lattice->Input[End + 1]))
                continue;
            AddUserWords(Lattice, Start, End + 1, Key, cb, 0);
            if (!FindKey(Engine, Key, cb, &Found) || !HasPrefix(&Found, Key, cb))
            {
                if (Engine->nMatrix || !Engine->cUser)
                    break;
                continue;
            }
            if (IsKey(&Found, Key, cb))
                AddWords(Lattice, Start, End + 1, &Found, 0);
        }
    }
}

static int NodeText(const LATTICE *Lattice, const NODE *Node, WCHAR *Out, int cchOut)
{
    int i, n;

    if (Node->UserText || !Node->Word.Text)
    {
        const WCHAR *From = Node->UserText ? Node->UserText : Lattice->Input + Node->Start;
        n = Node->UserText ? Len(From) : Node->End - Node->Start;
        if (n >= cchOut)
            n = cchOut - 1;
        for (i = 0; i < n; i++)
            Out[i] = From[i];
        Out[n] = 0;
        return n;
    }
    return WordText(&Node->Word, Lattice->Input + Node->Start, Node->End - Node->Start, Out, cchOut);
}

/* The best way across, as clauses. Whole: all of it is one clause */
static int Lattice_Best(LATTICE *Lattice, int Offset, BOOL Whole, ENGINE_CLAUSE *Clauses, int cMax)
{
    ENGINE *Engine = Lattice->Engine;
    int Path[ENGINE_MAX_INPUT], n = 0, i, Cost, Best = COST_NEVER, Node = -1, c = -1, cch = 0;
    BYTE Kind, KindBefore = 0;
    BOOL Join;

    if (Lattice->Failed || !Lattice->cch || cMax < 1)
        return 0;
    for (i = Lattice->Ends[Lattice->cch]; i >= 0; i = Lattice->Nodes[i].Next)
    {
        Cost = Lattice->Nodes[i].Cost + Connection(Engine, Lattice->Nodes[i].Right, 0);
        if (Cost < Best)
        {
            Best = Cost;
            Node = i;
        }
    }
    for (; Node >= 0 && n < ENGINE_MAX_INPUT; Node = Lattice->Nodes[Node].From)
        Path[n++] = Node;

    while (n-- > 0)
    {
        const NODE *Word = &Lattice->Nodes[Path[n]];
        int Length = Word->End - Word->Start;

        Kind = Word->Left < Engine->cbExtra && Engine->nMatrix ?
               Engine->Base[Engine->Extra + Word->Left] : 0;
        /* Particles belong to the word before them, "o-" and "go-" to the one behind */
        Join = c >= 0 && (Whole || (Engine->nMatrix && (Kind == 1 || KindBefore == 2)));
        /* So do characters that nobody could make anything of */
        if (c >= 0 && !Word->Word.Text && !Word->UserText &&
            !Lattice->Nodes[Path[n + 1]].Word.Text && !Lattice->Nodes[Path[n + 1]].UserText)
        {
            Join = TRUE;
        }
        if (!Join || cch >= ENGINE_MAX_TEXT - 1)
        {
            if (c + 1 >= cMax)
                break;
            c++;
            cch = 0;
            Clauses[c].Start = (WORD)(Offset + Word->Start);
            Clauses[c].Length = 0;
        }
        cch += NodeText(Lattice, Word, Clauses[c].Text + cch, ENGINE_MAX_TEXT - cch);
        Clauses[c].Length = (WORD)(Clauses[c].Length + Length);
        KindBefore = Kind;
    }
    return c + 1;
}

static int ConvertPart(ENGINE *Engine, const WCHAR *Input, int Start, int cch, BOOL Whole,
                       BOOL Part, ENGINE_CLAUSE *Clauses, int cMax)
{
    LATTICE Lattice;
    int n = 0;

    if (cch > 0 && Lattice_Init(&Lattice, Engine, Input + Start, cch))
    {
        Lattice.Part = Part;
        Lattice_Fill(&Lattice);
        n = Lattice_Best(&Lattice, Start, Whole, Clauses, cMax);
        free(Lattice.Nodes);
    }
    return n;
}

/* What did the user pick for exactly this the last time? */
static const WCHAR *UserChoice(ENGINE *Engine, const WCHAR *Input, int cch)
{
    BYTE Key[ENGINE_MAX_KEY + 2];
    int i, cb = TextToKey(Engine, Input, cch, Key);

    for (i = Engine->cUser - 1; cb && i >= 0; i--)
    {
        if (!CompareKey(Engine->User[i].Key, Engine->User[i].cbKey, Key, cb))
            return Engine->User[i].Text;
    }
    return NULL;
}

int Engine_Convert(ENGINE *Engine, const WCHAR *Input, int cch,
                   ENGINE_CLAUSE *Clauses, int cFixed, int cMax)
{
    int i, j, n = 0, Pos = 0;
    const WCHAR *Choice;

    for (i = 0; i < cFixed && i < cMax && Pos < cch; i++)
    {
        int Length = Clauses[i].Length;
        if (Length > cch - Pos)
            Length = cch - Pos;
        if (Length < 1 || !ConvertPart(Engine, Input, Pos, Length, TRUE, FALSE, &Clauses[i], 1))
            break;
        Pos += Length;
        n++;
    }
    /* Picked before, all of it? Then don't take it to pieces again */
    Choice = Engine->Kind == ENGINE_JAPANESE ? UserChoice(Engine, Input + Pos, cch - Pos) : NULL;
    n += ConvertPart(Engine, Input, Pos, cch - Pos, Choice != NULL, FALSE, Clauses + n, cMax - n);

    if (Engine->Kind == ENGINE_JAPANESE)
    {
        for (i = 0; i < n; i++)
        {
            Choice = UserChoice(Engine, Input + Clauses[i].Start, Clauses[i].Length);
            if (!Choice)
                continue;
            for (j = 0; Choice[j]; j++)
                Clauses[i].Text[j] = Choice[j];
            Clauses[i].Text[j] = 0;
        }
    }
    return n;
}

/* ---- Candidates ---------------------------------------------------------------------------- */

typedef struct _LIST
{
    ENGINE_CANDIDATE *Items;
    int c, cMax;
} LIST;

static void AddCandidate(LIST *List, const WCHAR *Text, int Length)
{
    int i;

    if (List->c >= List->cMax || !*Text)
        return;
    for (i = 0; i < List->c; i++)
    {
        if (Same(List->Items[i].Text, Text))
            return;
    }
    for (i = 0; Text[i] && i < ENGINE_MAX_TEXT - 1; i++)
        List->Items[List->c].Text[i] = Text[i];
    List->Items[List->c].Text[i] = 0;
    List->Items[List->c].Length = (WORD)Length;
    List->c++;
}

/* All words with this key, and behind each of them Tail */
static void AddKeyCandidates(ENGINE *Engine, LIST *List, const KEYREF *Key, const WCHAR *Input,
                             int cch, const WCHAR *Tail, int Length, int cLimit)
{
    WCHAR Text[ENGINE_MAX_TEXT];
    const BYTE *p = Key->Words;
    WORDREF Word;
    int i, n, t;

    for (i = 0; i < Key->cWords && i < cLimit && p; i++)
    {
        p = NextWord(Engine, p, &Word);
        if (!p)
            break;
        n = WordText(&Word, Input, cch, Text, ENGINE_MAX_TEXT);
        for (t = 0; Tail && Tail[t] && n < ENGINE_MAX_TEXT - 1; t++)
            Text[n++] = Tail[t];
        Text[n] = 0;
        AddCandidate(List, Text, Length);
    }
}

typedef struct _PINYINHIT
{
    int End, Cost;
    WCHAR Text[24];
} PINYINHIT;

typedef struct _PINYINHITS
{
    PINYINHIT *Items;
    int c, cMax;
} PINYINHITS;

static void CollectHits(ENGINE *Engine, PINYINHITS *Hits, const KEYREF *Key, int End, int Extra)
{
    const BYTE *p = Key->Words;
    WORDREF Word;
    int i;

    for (i = 0; i < Key->cWords && p; i++)
    {
        p = NextWord(Engine, p, &Word);
        if (!p || Hits->c >= Hits->cMax)
            break;
        Hits->Items[Hits->c].End = End;
        Hits->Items[Hits->c].Cost = Word.Cost + Extra;
        WordText(&Word, NULL, 0, Hits->Items[Hits->c].Text, 24);
        Hits->c++;
    }
}

static void PinyinHits(ENGINE *Engine, PINYINHITS *Hits, const WCHAR *Input, int cch, int Pos,
                       BYTE *Key, int cbKey)
{
    const BYTE *Syllable = NULL;
    KEYREF Found;
    int Match;

    while (Pos < cch && Input[Pos] == '\'')
        Pos++;
    if (Pos >= cch || cbKey + 2 > 16)
        return;
    while ((Syllable = NextSyllable(Engine, Syllable)) != NULL)
    {
        Match = MatchSyllable(Syllable, Input + Pos, cch - Pos);
        if (!Match || (Syllable[2 + Match] && Match < cch - Pos))
            continue;
        Key[cbKey] = Syllable[0];
        Key[cbKey + 1] = Syllable[1];
        if (!FindKey(Engine, Key, cbKey + 2, &Found) || !HasPrefix(&Found, Key, cbKey + 2))
            continue;
        if (IsKey(&Found, Key, cbKey + 2))
            CollectHits(Engine, Hits, &Found, Pos + Match, Syllable[2 + Match] ? COST_PARTIAL : 0);
        if (!Syllable[2 + Match])
            PinyinHits(Engine, Hits, Input, cch, Pos + Match, Key, cbKey + 2);
    }
}

static void LetterHits(ENGINE *Engine, PINYINHITS *Hits, const WCHAR *Input, int cch, int Pos,
                       BYTE *Key, int cbKey)
{
    KEYREF Found;
    int Two, Initial;

    if (cbKey > 7)
        return;
    for (Two = 0; Two < 2 && Pos < cch; Two++)
    {
        Initial = PinyinInitial(Input + Pos, cch - Pos, Two);
        if (!Initial)
            continue;
        Key[cbKey] = (BYTE)Initial;
        if (!FindKey(Engine, Key, cbKey + 1, &Found) || !HasPrefix(&Found, Key, cbKey + 1))
            continue;
        if (cbKey > 1 && IsKey(&Found, Key, cbKey + 1))
            CollectHits(Engine, Hits, &Found, Pos + 1 + Two, COST_LETTER * cbKey);
        LetterHits(Engine, Hits, Input, cch, Pos + 1 + Two, Key, cbKey + 1);
    }
}

static int CompareHits(const void *a, const void *b)
{
    const PINYINHIT *x = a, *y = b;
    /* Longer words first; the same length: the common ones */
    if (x->End != y->End)
        return y->End - x->End;
    return x->Cost - y->Cost;
}

static void PinyinCandidates(ENGINE *Engine, LIST *List, const WCHAR *Input, int cch)
{
    ENGINE_CLAUSE Best;
    PINYINHITS Hits = { NULL, 0, 4000 };
    BYTE Key[ENGINE_MAX_KEY];
    int i;

    if (ConvertPart(Engine, Input, 0, cch, TRUE, FALSE, &Best, 1))
        AddCandidate(List, Best.Text, cch);

    Hits.Items = malloc(Hits.cMax * sizeof(PINYINHIT));
    if (!Hits.Items)
        return;
    PinyinHits(Engine, &Hits, Input, cch, 0, Key, 0);
    Key[0] = 0xF0;
    LetterHits(Engine, &Hits, Input, cch, 0, Key, 1);
    qsort(Hits.Items, Hits.c, sizeof(PINYINHIT), CompareHits);
    for (i = 0; i < Hits.c; i++)
        AddCandidate(List, Hits.Items[i].Text, Hits.Items[i].End);
    free(Hits.Items);
}

int Engine_Candidates(ENGINE *Engine, const WCHAR *Input, int cch, int Start, int Length,
                      ENGINE_CANDIDATE *Items, int cMax)
{
    LIST List = { Items, 0, cMax };
    BYTE Key[ENGINE_MAX_KEY + 2];
    KEYREF Found;
    ENGINE_CLAUSE Tail;
    WCHAR Text[ENGINE_MAX_TEXT];
    const WCHAR *Choice;
    int i, cb;

    if (Start < 0 || Length < 1 || Length > cch - Start || Length >= ENGINE_MAX_TEXT)
        return 0;
    Input += Start;

    if (Engine->Kind == ENGINE_PINYIN)
    {
        PinyinCandidates(Engine, &List, Input, cch - Start);
        return List.c;
    }

    Choice = UserChoice(Engine, Input, Length);
    if (Choice)
        AddCandidate(&List, Choice, Length);
    if (Engine->Kind != ENGINE_HANJA && ConvertPart(Engine, Input, 0, Length, TRUE, FALSE, &Tail, 1))
        AddCandidate(&List, Tail.Text, Length);

    cb = TextToKey(Engine, Input, Length, Key);
    if (cb && FindKey(Engine, Key, cb, &Found) && IsKey(&Found, Key, cb))
        AddKeyCandidates(Engine, &List, &Found, Input, Length, NULL, Length, 255);

    if (Engine->Kind == ENGINE_HANJA)
        return List.c;

    /* "kisha" + "ga": other words for the first part, with the same ending */
    for (i = Length - 1; i > 0; i--)
    {
        if (!CanBegin(Engine, Input[i]))
            continue;
        cb = TextToKey(Engine, Input, i, Key);
        if (!cb || !FindKey(Engine, Key, cb, &Found) || !IsKey(&Found, Key, cb))
            continue;
        if (!ConvertPart(Engine, Input, i, Length - i, TRUE, TRUE, &Tail, 1))
            continue;
        AddKeyCandidates(Engine, &List, &Found, Input, i, Tail.Text, Length,
                         i * 2 >= Length ? 24 : 4);
    }

    if (Engine->Kind == ENGINE_JAPANESE)
    {
        /* And as it was typed, in both alphabets */
        for (i = 0; i < Length; i++)
            Text[i] = Input[i];
        Text[Length] = 0;
        if (List.c == List.cMax)
            List.c -= 2;
        AddCandidate(&List, Text, Length);
        for (i = 0; i < Length; i++)
        {
            if (Text[i] >= 0x3041 && Text[i] <= 0x3096)
                Text[i] += 0x60;
        }
        AddCandidate(&List, Text, Length);
    }
    return List.c;
}

/* ---- Learning ------------------------------------------------------------------------------ */

static int PinyinKey(ENGINE *Engine, const WCHAR *Input, int cch, int Syllables, BYTE *Key)
{
    const BYTE *Syllable = NULL;
    int Match, cb;

    while (cch && *Input == '\'')
        Input++, cch--;
    if (!Syllables)
        return cch ? -1 : 0;
    while ((Syllable = NextSyllable(Engine, Syllable)) != NULL)
    {
        Match = MatchSyllable(Syllable, Input, cch);
        if (Syllable[2 + Match])
            continue;
        cb = PinyinKey(Engine, Input + Match, cch - Match, Syllables - 1, Key + 2);
        if (cb < 0)
            continue;
        Key[0] = Syllable[0];
        Key[1] = Syllable[1];
        return cb + 2;
    }
    return -1;
}

BOOL Engine_Learn(ENGINE *Engine, const WCHAR *Input, int cch, const WCHAR *Text)
{
    ENGINE_USERWORD New;
    int i, cb, n = Len(Text);

    memset(&New, 0, sizeof(New));
    if (!Engine->User || n < 1 || n >= 24 || cch < 1)
        return FALSE;
    if (Engine->Kind == ENGINE_PINYIN)
        cb = n <= 8 ? PinyinKey(Engine, Input, cch, n, New.Key) : 0;
    else
        cb = TextToKey(Engine, Input, cch, New.Key);
    if (cb < 1)
        return FALSE;
    New.cbKey = (BYTE)cb;
    for (i = 0; i < n; i++)
        New.Text[i] = Text[i];

    for (i = 0; i < Engine->cUser; i++)
    {
        if (!CompareKey(Engine->User[i].Key, Engine->User[i].cbKey, New.Key, cb) &&
            Same(Engine->User[i].Text, New.Text))
        {
            break;
        }
    }
    if (i == Engine->cUser - 1 && i >= 0)
        return FALSE; /* it's the newest already */
    if (i == Engine->cUser && Engine->cUser == Engine->cMaxUser)
        i = 0; /* full: the oldest goes */
    if (i < Engine->cUser)
    {
        memmove(&Engine->User[i], &Engine->User[i + 1],
                (Engine->cUser - i - 1) * sizeof(ENGINE_USERWORD));
        Engine->cUser--;
    }
    Engine->User[Engine->cUser++] = New;
    return TRUE;
}

/* ---- Showing what was typed ------------------------------------------------------------------ */

int Engine_SpacePinyin(ENGINE *Engine, const WCHAR *Input, int cch, WCHAR *Out, int cchOut)
{
    int Pos = 0, n = 0, Match, Best;
    const BYTE *Syllable;

    while (Pos < cch && n < cchOut - 2)
    {
        /* The longest syllable, but "fangan" stays "fang an": close enough for reading */
        Best = 1;
        for (Syllable = NextSyllable(Engine, NULL); Syllable; Syllable = NextSyllable(Engine, Syllable))
        {
            Match = MatchSyllable(Syllable, Input + Pos, cch - Pos);
            if (Match > Best && (!Syllable[2 + Match] || Match == cch - Pos))
                Best = Match;
        }
        if (n && Out[n - 1] != ' ' && Input[Pos] != '\'')
            Out[n++] = ' ';
        for (; Best && n < cchOut - 1; Best--, Pos++)
        {
            if (Input[Pos] != '\'')
                Out[n++] = Input[Pos];
            else if (n && Out[n - 1] != ' ')
                Out[n++] = ' ';
        }
    }
    Out[n] = 0;
    return n;
}

static const WCHAR ZhuyinInitials[] = {
    0x3105,0x3106,0x3107,0x3108,0x3109,0x310A,0x310B,0x310C,0x310D,0x310E,0x310F,
    0x3110,0x3111,0x3112,0x3113,0x3114,0x3115,0x3116,0x3117,0x3118,0x3119 };
static const WCHAR ZhuyinMedials[] = { 0x3127,0x3128,0x3129 };
static const WCHAR ZhuyinFinals[] = {
    0x311A,0x311B,0x311C,0x311D,0x311E,0x311F,0x3120,0x3121,0x3122,0x3123,0x3124,0x3125,0x3126 };
static const WCHAR ZhuyinTones[] = { 0x02D9,0x02CA,0x02C7,0x02CB };

WCHAR Engine_ZhuyinCode(int Initial, int Medial, int Final, int Tone)
{
    return (WCHAR)(((Initial * 4 + Medial + 1) << 8) | (Final * 5 + Tone + 1));
}

int Engine_ZhuyinText(WCHAR Code, WCHAR *Out)
{
    int High = (Code >> 8) - 1, Low = (Code & 0xFF) - 1, n = 0;

    if (High < 0 || Low < 0 || High / 4 > 21 || Low / 5 > 13)
        return 0;
    if (High / 4)
        Out[n++] = ZhuyinInitials[High / 4 - 1];
    if (High % 4)
        Out[n++] = ZhuyinMedials[High % 4 - 1];
    if (Low / 5)
        Out[n++] = ZhuyinFinals[Low / 5 - 1];
    if (Low % 5)
        Out[n++] = ZhuyinTones[Low % 5 - 1];
    return n;
}
