/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The list of every file name on a drive, small and quick to search
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Plain C++ without any system calls, so tests/names_test.cpp can try it on any computer.
 * Whoever uses it does the locking.
 */

#pragma once

#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
typedef unsigned short WCHAR;
typedef unsigned short WORD;
typedef unsigned int DWORD;
#endif

#define NO_ENTRY        0xFFFFFFFFu

#define NAME_FOLDER     1
#define NAME_HIDDEN     2
#define NAME_SYSTEM     4       /* belongs to PawOS or a program: shown after your own files */
#define NAME_DEAD       8

#define MAX_WORDS       8
#define MAX_QUERY       128
#define MAX_DEPTH       128

extern WCHAR g_Fold[65536];     /* every letter in lower case. Fill it before anything else */

struct NAMEENTRY
{
    DWORD Parent;
    DWORD Name;                 /* where the letters are */
    DWORD Next;                 /* the next one in the same bucket */
    WORD Length;
    WORD Flags;
};

struct NAMEHIT
{
    DWORD Entry;
    int Score;
};

/* What was typed, cut into words. A word with * or ? in it has to fit the whole name */
struct CQuery
{
    WCHAR Text[MAX_QUERY];
    int Start[MAX_WORDS], Length[MAX_WORDS];
    bool Pattern[MAX_WORDS];
    int Count;

    static int Len(const WCHAR *s)
    {
        int n = 0;
        while (s[n])
            n++;
        return n;
    }

    explicit CQuery(const WCHAR *text) : Count(0)
    {
        int n = 0;
        while (text[n] && n < MAX_QUERY - 1)
        {
            WCHAR c = g_Fold[text[n]];
            Text[n++] = (c == '"' || c == '\t' || c == '\\' || c == '/') ? (WCHAR)' ' : c;
        }
        Text[n] = 0;
        for (int i = 0; i < n && Count < MAX_WORDS;)
        {
            while (Text[i] == ' ')
                i++;
            int start = i;
            bool pattern = false;
            for (; i < n && Text[i] != ' '; i++)
                pattern |= Text[i] == '*' || Text[i] == '?';
            if (i > start)
            {
                Start[Count] = start;
                Length[Count] = i - start;
                Pattern[Count++] = pattern;
            }
        }
    }
};

static inline bool IsLetter(WCHAR c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c > 127;
}

static inline bool FitsPattern(const WCHAR *name, int cName, const WCHAR *pat, int cPat)
{
    int n = 0, p = 0, star = -1, mark = 0;
    while (n < cName)
    {
        if (p < cPat && pat[p] == '*')
        {
            star = p++;
            mark = n;
        }
        else if (p < cPat && (pat[p] == '?' || pat[p] == g_Fold[name[n]]))
        {
            n++;
            p++;
        }
        else if (star >= 0)
        {
            p = star + 1;
            n = ++mark;
        }
        else
        {
            return false;
        }
    }
    while (p < cPat && pat[p] == '*')
        p++;
    return p == cPat;
}

/* How well one word fits a name: 0 not at all, up to 100 for the whole name */
static inline int FitWord(const WCHAR *name, int cName, const WCHAR *word, int cWord, bool pattern)
{
    if (pattern)
        return FitsPattern(name, cName, word, cWord) ? 60 : 0;
    int best = 0;
    WCHAR first = word[0];
    for (int i = 0; i + cWord <= cName; i++)
    {
        if (g_Fold[name[i]] != first)
            continue;
        int j = 1;
        while (j < cWord && g_Fold[name[i + j]] == word[j])
            j++;
        if (j < cWord)
            continue;
        if (i == 0)
        {
            if (cWord == cName)
                return 100;
            return name[cWord] == '.' ? 90 : IsLetter(g_Fold[name[cWord]]) ? 70 : 80;
        }
        bool start = !IsLetter(g_Fold[name[i - 1]]) || (name[i] != g_Fold[name[i]] && name[i - 1] == g_Fold[name[i - 1]]);
        bool end = i + cWord == cName || !IsLetter(g_Fold[name[i + cWord]]);
        int fit = start ? (end ? 65 : 50) : 30;
        if (fit > best)
            best = fit;
        if (best == 65)
            break;
    }
    return best;
}

/* The best hits, best first */
template<int MAX> struct CHits
{
    NAMEHIT Hit[MAX];
    int Count;
    DWORD Total;
    CHits() : Count(0), Total(0) {}
    void Add(DWORD entry, int score)
    {
        Total++;
        if (Count == MAX && score <= Hit[MAX - 1].Score)
            return;
        int i = Count < MAX ? Count++ : MAX - 1;
        for (; i > 0 && Hit[i - 1].Score < score; i--)
            Hit[i] = Hit[i - 1];
        Hit[i].Entry = entry;
        Hit[i].Score = score;
    }
};

class CNames
{
    enum { ENTRY_BITS = 14, LETTER_BITS = 17, MAX_CHUNKS = 1 << 15 };

    NAMEENTRY **m_Entries;
    WCHAR **m_Letters;
    DWORD m_cEntries, m_cAlive, m_cLetters, m_cLetterChunks;
    DWORD *m_Buckets, m_cBuckets;

    CNames(const CNames &);
    CNames &operator=(const CNames &);

    NAMEENTRY &E(DWORD i) const { return m_Entries[i >> ENTRY_BITS][i & ((1 << ENTRY_BITS) - 1)]; }

    static DWORD Hash(DWORD parent, const WCHAR *name, int length)
    {
        DWORD h = parent * 2654435761u + 5381;
        for (int i = 0; i < length; i++)
            h = (h ^ g_Fold[name[i]]) * 16777619u;
        return h ^ (h >> 15);
    }

    bool Grow()
    {
        DWORD c = m_cBuckets ? m_cBuckets * 2 : 4096;
        DWORD *p = (DWORD *)malloc(c * sizeof(DWORD));
        if (!p)
            return m_cBuckets != 0;
        memset(p, 0xFF, c * sizeof(DWORD));
        for (DWORD i = 0; i < m_cEntries; i++)
        {
            NAMEENTRY &e = E(i);
            if (e.Flags & NAME_DEAD)
                continue;
            DWORD b = Hash(e.Parent, Name(i), e.Length) & (c - 1);
            e.Next = p[b];
            p[b] = i;
        }
        free(m_Buckets);
        m_Buckets = p;
        m_cBuckets = c;
        return true;
    }

    /* Copies the letters, returns NO_ENTRY when there is no memory left */
    DWORD Keep(const WCHAR *name, int length)
    {
        DWORD room = 1 << LETTER_BITS;
        DWORD at = m_cLetters & (room - 1);
        if (m_cLetterChunks == 0 || at + length > room || (at == 0 && m_cLetters == m_cLetterChunks << LETTER_BITS))
        {
            if (m_cLetterChunks == MAX_CHUNKS)
                return NO_ENTRY;
            WCHAR *p = (WCHAR *)malloc(room * sizeof(WCHAR));
            if (!p)
                return NO_ENTRY;
            m_Letters[m_cLetterChunks] = p;
            m_cLetters = m_cLetterChunks++ << LETTER_BITS;
        }
        DWORD where = m_cLetters;
        memcpy(m_Letters[where >> LETTER_BITS] + (where & (room - 1)), name, length * sizeof(WCHAR));
        m_cLetters += length;
        return where;
    }

    void Unhook(DWORD entry)
    {
        NAMEENTRY &e = E(entry);
        DWORD *p = &m_Buckets[Hash(e.Parent, Name(entry), e.Length) & (m_cBuckets - 1)];
        while (*p != NO_ENTRY && *p != entry)
            p = &E(*p).Next;
        if (*p == entry)
            *p = e.Next;
    }

    void Hook(DWORD entry)
    {
        NAMEENTRY &e = E(entry);
        DWORD *p = &m_Buckets[Hash(e.Parent, Name(entry), e.Length) & (m_cBuckets - 1)];
        e.Next = *p;
        *p = entry;
    }

public:
    CNames() : m_cEntries(0), m_cAlive(0), m_cLetters(0), m_cLetterChunks(0), m_Buckets(NULL), m_cBuckets(0)
    {
        m_Entries = (NAMEENTRY **)calloc(MAX_CHUNKS, sizeof(void *));
        m_Letters = (WCHAR **)calloc(MAX_CHUNKS, sizeof(void *));
    }

    ~CNames()
    {
        for (DWORD i = 0; m_Entries && i < MAX_CHUNKS && m_Entries[i]; i++)
            free(m_Entries[i]);
        for (DWORD i = 0; m_Letters && i < m_cLetterChunks; i++)
            free(m_Letters[i]);
        free(m_Entries);
        free(m_Letters);
        free(m_Buckets);
    }

    DWORD Count() const { return m_cEntries; }
    DWORD Alive() const { return m_cAlive; }
    const WCHAR *Name(DWORD i) const
    {
        DWORD at = E(i).Name;
        return m_Letters[at >> LETTER_BITS] + (at & ((1 << LETTER_BITS) - 1));
    }
    const NAMEENTRY &Entry(DWORD i) const { return E(i); }

    DWORD Find(DWORD parent, const WCHAR *name, int length) const
    {
        if (!m_cBuckets)
            return NO_ENTRY;
        for (DWORD i = m_Buckets[Hash(parent, name, length) & (m_cBuckets - 1)]; i != NO_ENTRY; i = E(i).Next)
        {
            const NAMEENTRY &e = E(i);
            if (e.Parent != parent || e.Length != length)
                continue;
            const WCHAR *other = Name(i);
            int j = 0;
            while (j < length && g_Fold[other[j]] == g_Fold[name[j]])
                j++;
            if (j == length)
                return i;
        }
        return NO_ENTRY;
    }

    /* Adding a name that is there already gives back the old entry */
    DWORD Add(DWORD parent, const WCHAR *name, int length, WORD flags)
    {
        DWORD i = Find(parent, name, length);
        if (i != NO_ENTRY)
        {
            E(i).Flags = flags;
            return i;
        }
        if (!m_Entries || !m_Letters || length <= 0 || length > 0x7FFF)
            return NO_ENTRY;
        if (m_cEntries >= m_cBuckets && !Grow())
            return NO_ENTRY;
        i = m_cEntries;
        DWORD chunk = i >> ENTRY_BITS;
        if (chunk >= MAX_CHUNKS)
            return NO_ENTRY;
        if (!m_Entries[chunk])
        {
            m_Entries[chunk] = (NAMEENTRY *)malloc(sizeof(NAMEENTRY) << ENTRY_BITS);
            if (!m_Entries[chunk])
                return NO_ENTRY;
        }
        DWORD at = Keep(name, length);
        if (at == NO_ENTRY)
            return NO_ENTRY;
        NAMEENTRY &e = E(i);
        e.Parent = parent;
        e.Name = at;
        e.Length = (WORD)length;
        e.Flags = flags;
        m_cEntries++;
        m_cAlive++;
        Hook(i);
        return i;
    }

    /* What was inside a removed folder goes with it: Search and IsAlive look at the parents too */
    void Remove(DWORD entry)
    {
        if (entry >= m_cEntries || (E(entry).Flags & NAME_DEAD))
            return;
        Unhook(entry);
        E(entry).Flags |= NAME_DEAD;
        m_cAlive--;
    }

    bool Rename(DWORD entry, DWORD parent, const WCHAR *name, int length)
    {
        if (entry >= m_cEntries || (E(entry).Flags & NAME_DEAD) || length <= 0)
            return false;
        DWORD at = Keep(name, length);
        if (at == NO_ENTRY)
            return false;
        DWORD old = Find(parent, name, length);
        if (old != NO_ENTRY && old != entry)
            Remove(old);
        Unhook(entry);
        NAMEENTRY &e = E(entry);
        e.Parent = parent;
        e.Name = at;
        e.Length = (WORD)length;
        Hook(entry);
        return true;
    }

    bool IsAlive(DWORD entry) const
    {
        for (int i = 0; entry != NO_ENTRY; i++)
        {
            if (i == MAX_DEPTH || (E(entry).Flags & NAME_DEAD))
                return false;
            entry = E(entry).Parent;
        }
        return true;
    }

    /* The whole path. Returns its length, or 0 when it doesn't fit */
    int Path(DWORD entry, WCHAR *path, int size) const
    {
        DWORD way[MAX_DEPTH];
        int depth = 0, at = 0;
        for (; entry != NO_ENTRY; entry = E(entry).Parent)
        {
            if (depth == MAX_DEPTH)
                return 0;
            way[depth++] = entry;
        }
        while (depth--)
        {
            int length = E(way[depth]).Length;
            if (at + length + 2 > size)
                return 0;
            memcpy(path + at, Name(way[depth]), length * sizeof(WCHAR));
            at += length;
            if (depth)
                path[at++] = '\\';
        }
        path[at] = 0;
        return at;
    }

    /*
     * Every word has to be in the name or in the name of a folder around it, and at least one in the name itself.
     * So "beach holiday" finds Holiday\beach.jpg.
     */
    int Fit(DWORD entry, const CQuery &q) const
    {
        const NAMEENTRY &e = E(entry);
        if (e.Flags & NAME_DEAD)
            return 0;
        const WCHAR *name = Name(entry);
        int sum = 0, missing = 0, fits[MAX_WORDS];
        unsigned miss = 0;
        for (int w = 0; w < q.Count; w++)
        {
            int fit = FitWord(name, e.Length, q.Text + q.Start[w], q.Length[w], q.Pattern[w]);
            sum += fits[w] = fit;
            if (fit <= 50)
                miss |= 1u << w;
            if (!fit)
                missing++;
        }
        if (missing == q.Count)
            return 0;
        /* a whole word in a folder's name says more than a piece of one in the file's name */
        for (int w = 0; w < q.Count && q.Count > 1; w++)
        {
            if (!(miss & (1u << w)))
                continue;
            DWORD up = e.Parent;
            int fit = 0;
            for (int i = 0; up != NO_ENTRY && i < MAX_DEPTH && fit < 60; i++, up = E(up).Parent)
            {
                int one = FitWord(Name(up), E(up).Length, q.Text + q.Start[w], q.Length[w], q.Pattern[w]);
                if (one > fit)
                    fit = one;
            }
            if (!fit && !fits[w])
                return 0;
            fit = fit >= 60 ? 58 : fit ? 10 : 0;
            if (fit > fits[w])
                sum += fit - fits[w];
        }
        if (!IsAlive(entry))
            return 0;
        int score = sum * 100 / q.Count;
        if (e.Flags & NAME_FOLDER)
            score += 300;
        if (e.Flags & NAME_SYSTEM)
            score -= 12000;
        if (e.Flags & NAME_HIDDEN)
            score -= 5000;
        score -= e.Length < 200 ? e.Length : 200;       /* the shorter name is nearer to what was typed */
        return score + 30000;
    }

    template<int MAX> void Search(const CQuery &q, CHits<MAX> &hits) const
    {
        if (!q.Count)
            return;
        for (DWORD i = 0; i < m_cEntries; i++)
        {
            int score = Fit(i, q);
            if (score)
                hits.Add(i, score);
        }
    }
};
