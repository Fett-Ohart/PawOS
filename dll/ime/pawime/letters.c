/*
 * PROJECT:     PawOS typing helper (IME)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     From keys to letters: Kana from Latin letters, zhuyin, Hangul, punctuation
 */

#include "pawime.h"

/* ---- Japanese ------------------------------------------------------------------------------ */

/* Everything that isn't made by a rule below. Longer spellings are tried first. */
static const struct { char Keys[5]; WCHAR Kana[4]; } s_Kana[] =
{
    {"shi",L"し"},{"chi",L"ち"},{"tsu",L"つ"},{"sha",L"しゃ"},{"shu",L"しゅ"},{"sho",L"しょ"},{"she",L"しぇ"},
    {"cha",L"ちゃ"},{"chu",L"ちゅ"},{"cho",L"ちょ"},{"che",L"ちぇ"},{"ja",L"じゃ"},{"ji",L"じ"},{"ju",L"じゅ"},
    {"jo",L"じょ"},{"je",L"じぇ"},{"fu",L"ふ"},{"fa",L"ふぁ"},{"fi",L"ふぃ"},{"fe",L"ふぇ"},{"fo",L"ふぉ"},{"fyu",L"ふゅ"},
    {"va",L"ゔぁ"},{"vi",L"ゔぃ"},{"vu",L"ゔ"},{"ve",L"ゔぇ"},{"vo",L"ゔぉ"},{"tsa",L"つぁ"},{"tsi",L"つぃ"},{"tse",L"つぇ"},{"tso",L"つぉ"},
    {"thi",L"てぃ"},{"thu",L"てゅ"},{"dhi",L"でぃ"},{"dhu",L"でゅ"},{"twu",L"とぅ"},{"dwu",L"どぅ"},{"wha",L"うぁ"},{"whi",L"うぃ"},
    {"whe",L"うぇ"},{"who",L"うぉ"},{"wi",L"うぃ"},{"we",L"うぇ"},{"wyi",L"ゐ"},{"wye",L"ゑ"},{"ye",L"いぇ"},
    {"xa",L"ぁ"},{"xi",L"ぃ"},{"xu",L"ぅ"},{"xe",L"ぇ"},{"xo",L"ぉ"},{"la",L"ぁ"},{"li",L"ぃ"},{"lu",L"ぅ"},{"le",L"ぇ"},{"lo",L"ぉ"},
    {"xya",L"ゃ"},{"xyu",L"ゅ"},{"xyo",L"ょ"},{"lya",L"ゃ"},{"lyu",L"ゅ"},{"lyo",L"ょ"},{"xtu",L"っ"},{"ltu",L"っ"},{"xtsu",L"っ"},{"ltsu",L"っ"},
    {"xwa",L"ゎ"},{"lwa",L"ゎ"},{"xka",L"ゕ"},{"xke",L"ゖ"},{"xn",L"ん"},{"nn",L"ん"},{"n'",L"ん"},
    {"kwa",L"くぁ"},{"qa",L"くぁ"},{"qi",L"くぃ"},{"qu",L"く"},{"qe",L"くぇ"},{"qo",L"くぉ"},{"gwa",L"ぐぁ"},
    {"ca",L"か"},{"ci",L"し"},{"cu",L"く"},{"ce",L"せ"},{"co",L"こ"},
    {"wa",L"わ"},{"wo",L"を"},{"wu",L"う"},{"ya",L"や"},{"yu",L"ゆ"},{"yo",L"よ"},{"yi",L"い"},
};

/* Consonant + vowel, and consonant + y + vowel (the I kana with a small one) */
static const struct { char Key; WCHAR Row[6]; } s_Rows[] =
{
    {0, L"あいうえお"}, {'k', L"かきくけこ"}, {'g', L"がぎぐげご"}, {'s', L"さしすせそ"}, {'z', L"ざじずぜぞ"},
    {'t', L"たちつてと"}, {'d', L"だぢづでど"}, {'n', L"なにぬねの"}, {'h', L"はひふへほ"}, {'b', L"ばびぶべぼ"},
    {'p', L"ぱぴぷぺぽ"}, {'m', L"まみむめも"}, {'r', L"らりるれろ"},
};
static const WCHAR s_SmallY[] = L"ゃぃゅぇょ";

static int VowelIndex(WCHAR ch)
{
    switch (ch)
    {
        case 'a': return 0;
        case 'i': return 1;
        case 'u': return 2;
        case 'e': return 3;
        case 'o': return 4;
    }
    return -1;
}

static BOOL IsLetter(WCHAR ch)
{
    return (ch >= 'a' && ch <= 'z') || ch == '\'';
}

static WCHAR SmallLatin(WCHAR ch)
{
    return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch;
}

/* One syllable from the letters at Keys. Returns how many letters it took, 0: not yet, -1: never */
static int KanaSyllable(const WCHAR *Keys, int cch, WCHAR *Out)
{
    int i, j, v;

    Out[0] = 0;
    v = VowelIndex(Keys[0]);
    if (v >= 0)
    {
        Out[0] = s_Rows[0].Row[v];
        Out[1] = 0;
        return 1;
    }
    for (i = 0; i < (int)_countof(s_Kana); i++)
    {
        for (j = 0; j < cch && s_Kana[i].Keys[j] && (WCHAR)s_Kana[i].Keys[j] == Keys[j]; j++);
        if (!s_Kana[i].Keys[j])
        {
            CopyMemory(Out, s_Kana[i].Kana, sizeof(s_Kana[i].Kana));
            return j;
        }
    }
    /* a double consonant: small tsu, and the second one stays. The same in "matcha" */
    if (cch >= 2 && IsLetter(Keys[0]) && Keys[0] != 'n' && Keys[0] != '\'' &&
        (Keys[0] == Keys[1] || (Keys[0] == 't' && Keys[1] == 'c')))
    {
        Out[0] = L'っ';
        Out[1] = 0;
        return 1;
    }
    for (i = 1; i < (int)_countof(s_Rows); i++)
    {
        if ((WCHAR)s_Rows[i].Key != Keys[0])
            continue;
        if (cch < 2)
            return 0;
        v = VowelIndex(Keys[1]);
        if (v >= 0)
        {
            Out[0] = s_Rows[i].Row[v];
            Out[1] = 0;
            return 2;
        }
        if (Keys[1] == 'y' && cch < 3)
            return 0;
        if (Keys[1] == 'y' && (v = VowelIndex(Keys[2])) >= 0)
        {
            Out[0] = s_Rows[i].Row[1];
            Out[1] = s_SmallY[v];
            Out[2] = 0;
            return 3;
        }
        if (Keys[0] == 'n') /* n before another consonant */
        {
            Out[0] = L'ん';
            Out[1] = 0;
            return 1;
        }
        break;
    }
    /* ja + y..., as in "jya", "cya" */
    if (cch >= 3 && Keys[1] == 'y' && (v = VowelIndex(Keys[2])) >= 0 && (Keys[0] == 'j' || Keys[0] == 'c'))
    {
        Out[0] = Keys[0] == 'j' ? L'じ' : L'ち';
        Out[1] = s_SmallY[v];
        Out[2] = 0;
        return 3;
    }
    /* Could it still become something? */
    for (i = 0; i < (int)_countof(s_Kana); i++)
    {
        for (j = 0; j < cch && (WCHAR)s_Kana[i].Keys[j] == Keys[j]; j++);
        if (j == cch)
            return 0;
    }
    if (cch == 2 && Keys[1] == 'y' && (Keys[0] == 'j' || Keys[0] == 'c'))
        return 0;
    return -1;
}

/* Turn the letters before the caret into Kana, as far as it goes. Finish: no more letters come */
void Kana_Update(STATE *State, BOOL Finish)
{
    int Pos = 0, n, k, End;
    WCHAR Kana[8], Keys[8];

    while (Pos < State->cch)
    {
        if (!IsLetter(SmallLatin(State->Input[Pos])))
        {
            Pos++;
            continue;
        }
        for (End = Pos; End < State->cch && End - Pos < 7 && IsLetter(SmallLatin(State->Input[End])); End++)
            Keys[End - Pos] = SmallLatin(State->Input[End]);
        n = KanaSyllable(Keys, End - Pos, Kana);
        if (n == 0 && Finish && Keys[0] == 'n')
        {
            n = 1;
            Kana[0] = L'ん';
            Kana[1] = 0;
        }
        if (n <= 0)
        {
            Pos++; /* it stays a letter */
            if (n == 0)
                Pos = End;
            continue;
        }
        k = lstrlenW(Kana);
        if (State->cch - n + k > ENGINE_MAX_INPUT)
            break;
        MoveMemory(State->Input + Pos + k, State->Input + Pos + n,
                   (State->cch - Pos - n) * sizeof(WCHAR));
        CopyMemory(State->Input + Pos, Kana, k * sizeof(WCHAR));
        State->cch += k - n;
        if (State->Caret >= Pos + n)
            State->Caret += k - n;
        else if (State->Caret > Pos)
            State->Caret = Pos + k;
        Pos += k;
    }
    State->Input[State->cch] = 0;
}

WCHAR Wide(WCHAR ch)
{
    if (ch == ' ')
        return 0x3000;
    if (ch > ' ' && ch < 0x7F)
        return ch + 0xFEE0;
    return ch;
}

/* Punctuation in Kana. Digits stay narrow, as most people want them today */
WCHAR Kana_Mark(WCHAR ch)
{
    switch (ch)
    {
        case '-':  return 0x30FC; /* the long vowel */
        case ',':  return 0x3001;
        case '.':  return 0x3002;
        case '[':  return 0x300C;
        case ']':  return 0x300D;
        case '/':  return 0x30FB;
        case '~':  return 0x301C;
        case '\\': return 0xFFE5;
    }
    if (ch >= '0' && ch <= '9')
        return ch;
    return Wide(ch);
}

int ToHalfKatakana(const WCHAR *Text, WCHAR *Out, int cchOut)
{
    int n = LCMapStringW(MAKELCID(MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT), SORT_DEFAULT),
                         LCMAP_HALFWIDTH | LCMAP_KATAKANA, Text, -1, Out, cchOut);
    return n > 0 ? n - 1 : 0;
}

/* ---- Chinese ------------------------------------------------------------------------------- */

WCHAR Chinese_Mark(STATE *State, WCHAR ch, BOOL Traditional, WCHAR *Second)
{
    *Second = 0;
    if (Traditional)
    {
        /* The plain keys are sounds there, so the usual marks are on Shift */
        switch (ch)
        {
            case '<':  return 0xFF0C;
            case '>':  return 0x3002;
            case '\'': return 0x3001;
            case '"':  return 0xFF1B;
        }
    }
    switch (ch)
    {
        case ',':  return 0xFF0C;
        case '.':  return 0x3002;
        case '?':  return 0xFF1F;
        case '!':  return 0xFF01;
        case ':':  return 0xFF1A;
        case ';':  return 0xFF1B;
        case '(':  return 0xFF08;
        case ')':  return 0xFF09;
        case '\\': return 0x3001;
        case '<':  return 0x300A;
        case '>':  return 0x300B;
        case '[':  return Traditional ? 0x300C : 0x3010;
        case ']':  return Traditional ? 0x300D : 0x3011;
        case '{':  return Traditional ? 0x300E : 0;
        case '}':  return Traditional ? 0x300F : 0;
        case '~':  return 0xFF5E;
        case '$':  return Traditional ? 0 : 0xFFE5;
        case '^':  *Second = 0x2026; return 0x2026;
        case '_':  *Second = 0x2014; return 0x2014;
        case '"':
            State->OpenDouble = !State->OpenDouble;
            return State->OpenDouble ? 0x201C : 0x201D;
        case '\'':
            State->OpenSingle = !State->OpenSingle;
            return State->OpenSingle ? 0x2018 : 0x2019;
    }
    return 0;
}

/* The usual (Dachen) keyboard: 21 initials, 3 medials, 13 finals, 4 marks of tone */
static const char s_Initials[] = "1qaz2wsxedcrfv5tgbyhn";
static const char s_Medials[] = "ujm";
static const char s_Finals[] = "8ik,9ol.0p;/-";
static const char s_Tones[] = "7634";

static int KeyIndex(const char *Keys, WCHAR ch)
{
    int i;
    for (i = 0; Keys[i]; i++)
    {
        if ((WCHAR)Keys[i] == ch)
            return i + 1;
    }
    return 0;
}

BOOL Zhuyin_IsKey(WCHAR ch)
{
    return KeyIndex(s_Initials, ch) || KeyIndex(s_Medials, ch) || KeyIndex(s_Finals, ch) || KeyIndex(s_Tones, ch);
}

/* One key of a syllable. TRUE: *Syllable is complete. The first tone is the space bar */
BOOL Zhuyin_Key(STATE *State, WCHAR ch, WCHAR *Syllable)
{
    int i;

    if ((i = KeyIndex(s_Initials, ch)) != 0)
        State->Initial = (BYTE)i;
    else if ((i = KeyIndex(s_Medials, ch)) != 0)
        State->Medial = (BYTE)i;
    else if ((i = KeyIndex(s_Finals, ch)) != 0)
        State->Final = (BYTE)i;
    else if ((i = KeyIndex(s_Tones, ch)) != 0 || ch == ' ')
    {
        if (!State->Initial && !State->Medial && !State->Final)
            return FALSE;
        *Syllable = Engine_ZhuyinCode(State->Initial, State->Medial, State->Final, i);
        State->Initial = State->Medial = State->Final = 0;
        return TRUE;
    }
    return FALSE;
}

int Zhuyin_Partial(const STATE *State, WCHAR *Out)
{
    if (!State->Initial && !State->Medial && !State->Final)
        return 0;
    return Engine_ZhuyinText(Engine_ZhuyinCode(State->Initial, State->Medial, State->Final, 0), Out);
}

/* ---- Korean ---------------------------------------------------------------------------------- */

/* The two-set keyboard, the one that Korean keyboards have printed on them */
static const char s_LeadKeys[] = "rRseEfaqQtTdwWczxvg";     /* the 19 leading consonants in order */
static const char s_VowelKeys[] = "k\0\0o\0\0i\0\0O\0\0j\0\0p\0\0u\0\0P\0\0h\0\0hk\0ho\0hl\0y\0\0"
                                  "n\0\0nj\0np\0nl\0b\0\0m\0\0ml\0l\0"; /* 21, 3 bytes each */
static const char s_TailKeys[] = "r\0\0R\0\0rt\0s\0\0sw\0sg\0e\0\0f\0\0fr\0fa\0fq\0ft\0fx\0fv\0fg\0"
                                 "a\0\0q\0\0qt\0t\0\0T\0\0d\0\0w\0\0c\0\0z\0\0x\0\0v\0\0g\0"; /* 27 */
static const WCHAR s_LeadLetters[] = L"ㄱㄲㄴㄷㄸㄹㅁㅂㅃㅅㅆㅇㅈㅉㅊㅋㅌㅍㅎ";

static int FindKeys(const char *Table, int c, char a, char b)
{
    int i;
    for (i = 0; i < c; i++)
    {
        if (Table[i * 3] == a && Table[i * 3 + 1] == b)
            return i + 1;
    }
    return 0;
}

/* Shift makes only some letters different */
static char HangulKey(WCHAR ch)
{
    static const char Doubles[] = "QWERTOP";
    int i;

    if (ch >= 'a' && ch <= 'z')
        return (char)ch;
    if (ch < 'A' || ch > 'Z')
        return 0;
    for (i = 0; Doubles[i]; i++)
    {
        if ((WCHAR)Doubles[i] == ch)
            return (char)ch;
    }
    return (char)(ch + 32);
}

WCHAR Hangul_Text(const STATE *State)
{
    if (State->Lead && State->Vowel)
        return (WCHAR)(0xAC00 + ((State->Lead - 1) * 21 + State->Vowel - 1) * 28 + State->Tail);
    if (State->Lead)
        return s_LeadLetters[State->Lead - 1];
    if (State->Vowel)
        return (WCHAR)(0x314F + State->Vowel - 1);
    return 0;
}

/* *Done gets the syllable that this key finished, if any. FALSE: not a letter */
BOOL Hangul_Key(STATE *State, WCHAR ch, WCHAR *Done)
{
    char Key = HangulKey(ch);
    const char *Old;
    int Lead, Vowel, i;

    *Done = 0;
    if (!Key)
        return FALSE;
    Lead = KeyIndex(s_LeadKeys, Key);
    Vowel = FindKeys(s_VowelKeys, 21, Key, 0);

    if (Lead)
    {
        if (State->Lead && State->Vowel)
        {
            if (!State->Tail)
            {
                i = FindKeys(s_TailKeys, 27, Key, 0);
                if (i)
                {
                    State->Tail = (BYTE)i;
                    return TRUE;
                }
            }
            else
            {
                Old = &s_TailKeys[(State->Tail - 1) * 3];
                i = Old[1] ? 0 : FindKeys(s_TailKeys, 27, Old[0], Key);
                if (i)
                {
                    State->Tail = (BYTE)i;
                    return TRUE;
                }
            }
        }
        *Done = Hangul_Text(State);
        State->Lead = (BYTE)Lead;
        State->Vowel = State->Tail = 0;
        return TRUE;
    }

    if (Vowel)
    {
        if (State->Tail)
        {
            /* The last consonant belongs to the new vowel: gab + a = ga ba */
            Old = &s_TailKeys[(State->Tail - 1) * 3];
            char Moves = Old[1] ? Old[1] : Old[0];
            State->Tail = (BYTE)(Old[1] ? FindKeys(s_TailKeys, 27, Old[0], 0) : 0);
            *Done = Hangul_Text(State);
            State->Lead = (BYTE)KeyIndex(s_LeadKeys, Moves);
            State->Vowel = (BYTE)Vowel;
            State->Tail = 0;
            return TRUE;
        }
        if (State->Vowel)
        {
            Old = &s_VowelKeys[(State->Vowel - 1) * 3];
            i = Old[1] ? 0 : FindKeys(s_VowelKeys, 21, Old[0], Key);
            if (i)
            {
                State->Vowel = (BYTE)i;
                return TRUE;
            }
            *Done = Hangul_Text(State);
            State->Lead = 0;
        }
        State->Vowel = (BYTE)Vowel;
        return TRUE;
    }
    return FALSE;
}

/* Take back one letter. FALSE: nothing left */
BOOL Hangul_Back(STATE *State)
{
    const char *Old;

    if (State->Tail)
    {
        Old = &s_TailKeys[(State->Tail - 1) * 3];
        State->Tail = (BYTE)(Old[1] ? FindKeys(s_TailKeys, 27, Old[0], 0) : 0);
    }
    else if (State->Vowel)
    {
        Old = &s_VowelKeys[(State->Vowel - 1) * 3];
        State->Vowel = (BYTE)(Old[1] ? FindKeys(s_VowelKeys, 21, Old[0], 0) : 0);
    }
    else
    {
        State->Lead = 0;
    }
    return State->Lead || State->Vowel;
}
