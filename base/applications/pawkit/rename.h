/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Works out new names for many files. Builds on any computer: see tests/rename_test.cpp
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <string>
#include <vector>
#include <set>
#include <algorithm>
#include <wctype.h>

enum { LETTERS_KEEP, LETTERS_SMALL, LETTERS_BIG, LETTERS_FIRST };
enum { NAME_SAME, NAME_NEW, NAME_BAD, NAME_TWICE, NAME_TAKEN };

struct CRenameRules
{
    std::wstring Find, Replace;     /* Find empty: nothing is replaced */
    BOOL MatchCase;
    std::wstring Pattern;           /* empty: keeps the name. * is the old name, ### a number */
    UINT Start;
    INT Letters;
    CRenameRules() : MatchCase(FALSE), Start(1), Letters(LETTERS_KEEP) {}
};

struct CRenameItem
{
    std::wstring Old, New;
    BOOL Folder;
    INT State;
    CRenameItem(const std::wstring &old, BOOL folder) : Old(old), New(old), Folder(folder), State(NAME_SAME) {}
};

static inline std::wstring LowerCase(std::wstring s)
{
    for (size_t i = 0; i < s.size(); i++)
        s[i] = (wchar_t)towlower(s[i]);
    return s;
}

/* Where the ending starts: ".jpg". Folders have none, and neither has ".htaccess" */
static inline size_t EndingAt(const std::wstring &name, BOOL folder)
{
    size_t dot = folder ? std::wstring::npos : name.rfind(L'.');
    return dot == std::wstring::npos || dot == 0 ? name.size() : dot;
}

static inline std::wstring ReplaceAll(const std::wstring &s, const std::wstring &find, const std::wstring &with, BOOL matchCase)
{
    std::wstring in = matchCase ? s : LowerCase(s), what = matchCase ? find : LowerCase(find), out;
    size_t from = 0, at;
    if (find.empty())
        return s;
    while ((at = in.find(what, from)) != std::wstring::npos)
    {
        out += s.substr(from, at - from) + with;
        from = at + what.size();
    }
    return out + s.substr(from);
}

static inline std::wstring Digits(UINT number, size_t width)
{
    std::wstring s;
    do
        s.insert(s.begin(), (wchar_t)(L'0' + number % 10));
    while (number /= 10);
    while (s.size() < width)
        s.insert(s.begin(), L'0');
    return s;
}

static inline std::wstring NewName(const CRenameItem &item, const CRenameRules &rules, UINT index, UINT count)
{
    size_t end = EndingAt(item.Old, item.Folder);
    std::wstring name = ReplaceAll(item.Old.substr(0, end), rules.Find, rules.Replace, rules.MatchCase);
    if (!rules.Pattern.empty())
    {
        std::wstring pattern = rules.Pattern, made;
        if (count > 1 && pattern.find_first_of(L"*#") == std::wstring::npos)
            pattern += pattern[pattern.size() - 1] == L' ' ? L"#" : L" #";     /* else they would all get the same name */
        for (size_t i = 0; i < pattern.size(); i++)
        {
            if (pattern[i] == L'*')
                made += name;
            else if (pattern[i] == L'#')
            {
                size_t width = 1;
                for (; i + 1 < pattern.size() && pattern[i + 1] == L'#'; i++)
                    width++;
                size_t needed = Digits(rules.Start + count - 1, 1).size();
                made += Digits(rules.Start + index, width > needed ? width : needed);
            }
            else
                made += pattern[i];
        }
        name = made;
    }
    BOOL start = TRUE;
    for (size_t i = 0; rules.Letters != LETTERS_KEEP && i < name.size(); i++)
    {
        BOOL big = rules.Letters == LETTERS_BIG || (rules.Letters == LETTERS_FIRST && start);
        name[i] = (wchar_t)(big ? towupper(name[i]) : towlower(name[i]));
        start = name[i] == L' ' || name[i] == L'-' || name[i] == L'_' || name[i] == L'(';
    }
    return name + item.Old.substr(end);
}

static inline BOOL IsGoodName(const std::wstring &name)
{
    static const wchar_t *const reserved[] = { L"con", L"prn", L"aux", L"nul" };
    if (name.empty() || name.size() > 255 || name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos)
        return FALSE;
    for (size_t i = 0; i < name.size(); i++)
    {
        if (name[i] < 32)
            return FALSE;
    }
    if (name[name.size() - 1] == L'.' || name[name.size() - 1] == L' ' || name[0] == L' ')
        return FALSE;
    std::wstring stem = LowerCase(name.substr(0, name.find(L'.')));
    if (stem.empty() && name.find_first_not_of(L'.') == std::wstring::npos)
        return FALSE;
    for (size_t i = 0; i < 4; i++)
    {
        if (stem == reserved[i])
            return FALSE;
    }
    return !(stem.size() == 4 && (stem.substr(0, 3) == L"com" || stem.substr(0, 3) == L"lpt") && stem[3] >= L'1' && stem[3] <= L'9');
}

/*
 * Gives every item its new name and says what is wrong with it.
 * others: what else is in the folder, in small letters. Returns how many change, and in *wrong how many can't.
 */
static inline UINT MakeNames(std::vector<CRenameItem> &items, const CRenameRules &rules, const std::set<std::wstring> &others, UINT *wrong)
{
    std::multiset<std::wstring> all;
    UINT change = 0;
    *wrong = 0;
    for (size_t i = 0; i < items.size(); i++)
    {
        items[i].New = NewName(items[i], rules, (UINT)i, (UINT)items.size());
        all.insert(LowerCase(items[i].New));
    }
    for (size_t i = 0; i < items.size(); i++)
    {
        CRenameItem &item = items[i];
        std::wstring lower = LowerCase(item.New);
        if (all.count(lower) > 1)
            item.State = NAME_TWICE;
        else if (item.New == item.Old)
            item.State = NAME_SAME;
        else if (!IsGoodName(item.New))
            item.State = NAME_BAD;
        else if (others.count(lower))
            item.State = NAME_TAKEN;
        else
            item.State = NAME_NEW;
        change += item.State == NAME_NEW;
        *wrong += item.State > NAME_NEW;
    }
    return change;
}

struct CRenameStep
{
    std::wstring From, To;
    size_t Item;
};

/*
 * The order in which nothing gets in the way of anything else: "2" becomes "3" before "1" becomes "2".
 * Names that go round in a circle take a detour over a name that nobody uses.
 */
static inline std::vector<CRenameStep> PlanSteps(const std::vector<CRenameItem> &items, const std::set<std::wstring> &others)
{
    std::vector<CRenameStep> steps, ends;
    std::set<std::wstring> used(others);
    std::vector<size_t> left;
    for (size_t i = 0; i < items.size(); i++)
    {
        used.insert(LowerCase(items[i].Old));
        if (items[i].State == NAME_NEW)
            left.push_back(i);
    }
    UINT spare = 0;
    /* one walk from the end, one from the start, and so on: moving a row of numbers up or down takes a single walk */
    for (BOOL back = TRUE; !left.empty(); back = !back)
    {
        std::vector<size_t> wait;
        if (back)
            std::reverse(left.begin(), left.end());
        for (size_t n = 0; n < left.size(); n++)
        {
            size_t i = left[n];
            std::wstring from = LowerCase(items[i].Old), to = LowerCase(items[i].New);
            if (from != to && used.count(to))
            {
                wait.push_back(i);
                continue;
            }
            CRenameStep step = { items[i].Old, items[i].New, i };
            steps.push_back(step);
            used.erase(from);
            used.insert(to);
        }
        if (wait.size() == left.size() && !back)
        {
            /* a circle */
            size_t i = wait.back();
            std::wstring name;
            do
                name = L"~paw" + Digits(++spare, 4) + L".tmp";
            while (used.count(name));
            CRenameStep step = { items[i].Old, name, i }, end = { name, items[i].New, i };
            steps.push_back(step);
            ends.push_back(end);
            used.erase(LowerCase(items[i].Old));
            used.insert(name);
            wait.pop_back();
        }
        if (back)
            std::reverse(wait.begin(), wait.end());
        left = wait;
    }
    steps.insert(steps.end(), ends.begin(), ends.end());
    return steps;
}
