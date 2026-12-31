/*
 * PROJECT:     PawOS findstr
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Does this string occur in this line? Plain strings and findstr's small set of patterns
 *
 * Patterns: .  any character       *  zero or more of the one before    ^  start of the line    $  end of the line
 *           [abc] [a-z] [^a-z]     \x the character x itself            \<  start of a word     \>  end of a word
 * Plain C, so that tests/matchtest.c can run on any computer.
 */

#include <ctype.h>
#include <string.h>
#include "match.h"

#define LOW(c) (Case ? (unsigned char)(c) : tolower((unsigned char)(c)))

static int IsWord(const char *Line, size_t Length, size_t At)
{
    return At < Length && (isalnum((unsigned char)Line[At]) || Line[At] == '_');
}

/* How many characters of the pattern describe one character of the text */
static size_t OneLength(const char *P)
{
    size_t n;

    if (P[0] == '\\' && P[1])
        return 2;
    if (P[0] != '[')
        return 1;
    n = (P[1] == '^') ? 2 : 1;
    if (P[n] == ']')
        n++;
    while (P[n] && P[n] != ']')
        n++;
    return P[n] ? n + 1 : 1;    /* never closed: just a bracket */
}

static int OneFits(const char *P, size_t n, char Text, int Case)
{
    int c = LOW(Text), Not, Hit = 0;
    size_t i;

    if (P[0] == '\\' && n == 2)
        return LOW(P[1]) == c;
    if (P[0] == '.')
        return 1;
    if (P[0] != '[' || n == 1)
        return LOW(P[0]) == c;
    Not = (P[1] == '^');
    for (i = Not ? 2 : 1; i < n - 1; ++i)
    {
        if (i + 2 < n - 1 && P[i + 1] == '-')
        {
            if ((unsigned char)Text >= (unsigned char)P[i] && (unsigned char)Text <= (unsigned char)P[i + 2])
                Hit = 1;
            if (c >= LOW(P[i]) && c <= LOW(P[i + 2]))
                Hit = 1;
            i += 2;
        }
        else if (LOW(P[i]) == c)
        {
            Hit = 1;
        }
    }
    return Hit != Not;
}

/* Where the pattern ends in the line when it starts at At, or -1 */
static long FitsHere(const char *P, const char *Line, size_t Length, size_t At, int Case, int ToEnd)
{
    size_t n, Most;
    long End;

    for (;;)
    {
        if (!*P)
            return (!ToEnd || At == Length) ? (long)At : -1;
        if (P[0] == '$' && !P[1])
            return At == Length ? (long)At : -1;
        if (P[0] == '\\' && P[1] == '<')
        {
            if (!IsWord(Line, Length, At) || (At && IsWord(Line, Length, At - 1)))
                return -1;
            P += 2;
            continue;
        }
        if (P[0] == '\\' && P[1] == '>')
        {
            if (IsWord(Line, Length, At) || !At || !IsWord(Line, Length, At - 1))
                return -1;
            P += 2;
            continue;
        }
        n = OneLength(P);
        if (P[n] == '*')
        {
            for (Most = 0; At + Most < Length && OneFits(P, n, Line[At + Most], Case); ++Most)
                ;
            for (;; --Most)
            {
                End = FitsHere(P + n + 1, Line, Length, At + Most, Case, ToEnd);
                if (End >= 0 || !Most)
                    return End;
            }
        }
        if (At >= Length || !OneFits(P, n, Line[At], Case))
            return -1;
        P += n;
        At++;
    }
}

int MatchLine(const char *What, const char *Line, size_t Length, int Flags)
{
    int Case = !(Flags & MATCH_IGNORE_CASE);
    size_t n, At, i;

    if (Flags & MATCH_PATTERN)
    {
        if (*What == '^')
            return FitsHere(What + 1, Line, Length, 0, Case, Flags & MATCH_AT_END) >= 0;
        for (At = 0; At <= Length; ++At)
        {
            if (FitsHere(What, Line, Length, At, Case, Flags & MATCH_AT_END) >= 0)
                return 1;
            if (Flags & MATCH_AT_START)
                break;
        }
        return 0;
    }
    n = strlen(What);
    if (!n || n > Length)
        return 0;
    for (At = (Flags & MATCH_AT_END) ? Length - n : 0; At + n <= Length; ++At)
    {
        for (i = 0; i < n && LOW(What[i]) == LOW(Line[At + i]); ++i)
            ;
        if (i == n && (!(Flags & MATCH_AT_START) || !At))
            return 1;
        if (Flags & MATCH_AT_START)
            break;
    }
    return 0;
}

int LooksLikePattern(const char *What)
{
    for (; *What; ++What)
    {
        if (*What == '\\' && What[1])
        {
            if (What[1] == '<' || What[1] == '>')
                return 1;
            What++;
        }
        else if (strchr(".*^$[", *What))
        {
            return 1;
        }
    }
    return 0;
}

/* In a plain string only \\ and \" stand for something else */
void PlainString(char *What)
{
    char *To = What;

    while (*What)
    {
        if (*What == '\\' && (What[1] == '\\' || What[1] == '"'))
            What++;
        *To++ = *What++;
    }
    *To = 0;
}
