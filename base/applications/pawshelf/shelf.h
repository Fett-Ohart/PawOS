/*
 * PROJECT:     PawOS Games folder
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tells games from other programs and finds the folder that belongs to one
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * No Windows headers in here, so tests/shelf_test.cpp can run on any computer.
 */

#pragma once

#include <string>
#include <vector>
#include <wctype.h>

namespace Shelf
{

typedef std::wstring Text;
typedef std::vector<Text> Texts;

inline Text Lower(Text text)
{
    for (size_t i = 0; i < text.size(); i++)
        text[i] = (wchar_t)towlower(text[i]);
    return text;
}

inline bool Same(const Text &a, const Text &b)
{
    return Lower(a) == Lower(b);
}

inline Text Trim(const Text &text)
{
    size_t from = 0, to = text.size();
    while (from < to && (iswspace(text[from]) || text[from] == 0xFEFF))
        from++;
    while (to > from && iswspace(text[to - 1]))
        to--;
    return text.substr(from, to - from);
}

/* "The Witcher(R) 3: Wild Hunt" -> "thewitcher3wildhunt" */
inline Text Plain(const Text &name)
{
    Text out;
    for (size_t i = 0; i < name.size(); i++)
    {
        if (name[i] == L'&')
            out += L"and";
        else if (iswalnum(name[i]))
            out += (wchar_t)towlower(name[i]);
    }
    return out;
}

/* "Some Game version 1.2" and "Some Game 1.2.3" -> "Some Game". A number without a dot belongs to the name */
inline Text WithoutVersion(const Text &name)
{
    for (size_t i = 1; i < name.size(); i++)
    {
        if (name[i - 1] != L' ')
            continue;
        size_t at = i;
        if (Lower(name.substr(at, 8)) == L"version ")
            return Trim(name.substr(0, i));
        if (towlower(name[at]) == L'v')
            at++;
        size_t digits = at;
        while (digits < name.size() && iswdigit(name[digits]))
            digits++;
        if (digits > at && digits + 1 < name.size() && name[digits] == L'.' && iswdigit(name[digits + 1]))
            return Trim(name.substr(0, i));
    }
    return Trim(name);
}

/* A title as the name of a folder: "Baldur's Gate: II?" -> "Baldur's Gate - II" */
inline Text FolderName(const Text &title)
{
    Text out;
    for (size_t i = 0; i < title.size() && out.size() < 80; i++)
    {
        wchar_t c = title[i];
        if (c == 0xAE || c == 0xA9 || c == 0x2122 || c < L' ')
            continue;
        if (c == L':')
            out += (!out.empty() && out[out.size() - 1] != L' ') ? L" -" : L"-";
        else if (c == L'/' || c == L'\\' || c == L'|')
            out += L'-';
        else if (c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>')
            continue;
        else
            out += c;
    }
    out = Trim(out);
    while (!out.empty() && (out[out.size() - 1] == L'.' || out[out.size() - 1] == L' '))
        out.erase(out.size() - 1);
    /* the names Windows keeps for itself */
    static const wchar_t *const taken[] = { L"con", L"prn", L"aux", L"nul", L"com1", L"com2", L"com3", L"com4", L"lpt1", L"lpt2" };
    for (size_t i = 0; i < sizeof(taken) / sizeof(taken[0]); i++)
        if (Lower(out) == taken[i])
            out += L" game";
    return out;
}

/* All values with this key in one of Steam's text files:  "key"  "value" */
inline Texts VdfValues(const Text &file, const Text &key)
{
    Texts found;
    Text last;
    bool haveKey = false;
    for (size_t i = 0; i < file.size(); i++)
    {
        if (file[i] == L'{' || file[i] == L'}')
            haveKey = false;
        if (file[i] != L'"')
            continue;
        Text word;
        for (i++; i < file.size() && file[i] != L'"'; i++)
        {
            if (file[i] == L'\\' && i + 1 < file.size())
                i++;
            word += file[i];
        }
        if (haveKey && Same(last, key))
            found.push_back(word);
        haveKey = !haveKey;
        last = word;
    }
    return found;
}

/* The text of "key": "text" in Epic's flat JSON files. Letters written as \u.... are left out */
inline Text JsonText(const Text &file, const Text &key)
{
    size_t at = file.find(L"\"" + key + L"\"");
    if (at == Text::npos)
        return Text();
    at += key.size() + 2;
    while (at < file.size() && iswspace(file[at]))
        at++;
    if (at >= file.size() || file[at] != L':')
        return Text();
    for (at++; at < file.size() && iswspace(file[at]); at++)
        ;
    if (at >= file.size() || file[at] != L'"')
        return Text();
    Text out;
    for (at++; at < file.size() && file[at] != L'"'; at++)
    {
        if (file[at] == L'\\' && at + 1 < file.size())
        {
            at++;
            if (file[at] == L'u')
            {
                at += 4;
                continue;
            }
        }
        out += file[at];
    }
    return out;
}

/* Things a shop installs that nobody plays */
inline bool IsTool(const Text &title)
{
    static const wchar_t *const starts[] =
    {
        L"steamworkscommon", L"steamlinuxruntime", L"proton", L"directx", L"microsoftvisual", L"epiconlineservices",
        L"unrealengine", L"goggalaxy", L"steamvr"
    };
    Text plain = Plain(title);
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]); i++)
        if (plain.compare(0, wcslen(starts[i]), starts[i]) == 0)
            return true;
    return plain.empty();
}

/* Files that come with games and hardly with anything else. Careful rather than complete: a
 * game that is missed can be added by hand, a text editor among the games looks silly */
inline bool IsGameFile(const Text &name)
{
    static const wchar_t *const names[] =
    {
        L"steam_api.dll", L"steam_api64.dll", L"steam_appid.txt", L"galaxy.dll", L"galaxy64.dll", L"unityplayer.dll",
        L"binkw32.dll", L"binkw64.dll", L"bink2w32.dll", L"bink2w64.dll", L"eossdk-win64-shipping.dll",
        L"eossdk-win32-shipping.dll", L"mss32.dll", L"physxloader.dll", L"physxcore.dll",
        L"sdl_mixer.dll", L"sdl2_mixer.dll", L"sdl3_mixer.dll", L"fmod.dll", L"fmod64.dll", L"fmodex.dll", L"fmodex64.dll"
    };
    Text lower = Lower(name);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (lower == names[i])
            return true;
    return lower.compare(0, 8, L"goggame-") == 0;
}

/* Free games that bring none of those files. Whole names, or the start of one with a version after it */
inline bool IsKnownGame(const Text &title)
{
    static const wchar_t *const names[] =
    {
        L"0ad", L"alienarena", L"armagetronadvanced", L"assaultcube", L"battleforwesnoth", L"cataclysmdarkdaysahead",
        L"dungeoncrawlstonesoup", L"dwarffortress", L"endlesssky", L"flightgear", L"freeciv", L"freecol", L"freedoom",
        L"freedroidrpg", L"frozenbubble", L"gzdoom", L"hedgewars", L"lincity", L"luanti", L"megaglest", L"mindustry",
        L"minetest", L"minecraft", L"minecraftlauncher", L"naev", L"nethack", L"openarena", L"openmw", L"openra",
        L"openrct2", L"openttd", L"osu", L"pingus", L"pokerth", L"redeclipse", L"sauerbraten", L"simutrans",
        L"speeddreams", L"stuntrally", L"supertux", L"supertux2", L"supertuxkart", L"teeworlds", L"torcs", L"triplea",
        L"unknownhorizons", L"warsow", L"warzone2100", L"wesnoth", L"widelands", L"xonotic", L"zeroad", L"beyondallreason"
    };
    Text plain = Plain(title);
    if (plain.compare(0, 3, L"the") == 0)
        plain = plain.substr(3);
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    {
        size_t length = wcslen(names[i]);
        if (plain.compare(0, length, names[i]) == 0 &&
            plain.find_first_not_of(L"0123456789", length) == Text::npos)
        {
            return true;
        }
    }
    return false;
}

/* Programs beside a game that don't start it */
inline bool IsHelper(const Text &exe)
{
    static const wchar_t *const parts[] =
    {
        L"unins", L"setup", L"install", L"crash", L"redist", L"report", L"updat", L"dxweb", L"dotnet", L"helper",
        L"cefprocess", L"subprocess", L"config", L"editor", L"server", L"benchmark"
    };
    Text lower = Lower(exe);
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++)
        if (lower.find(parts[i]) != Text::npos)
            return true;
    return false;
}

/* What a game's own folder of saves may be called. Only whole names count */
inline Texts SaveNames(const Text &title, const Text &installFolder)
{
    static const wchar_t *const vague[] =
    {
        L"game", L"games", L"bin", L"data", L"app", L"program", L"programs", L"saves", L"microsoft", L"temp", L"windows",
        L"enhancededition", L"specialedition", L"definitiveedition", L"goldedition", L"gameoftheyearedition", L"remastered",
        L"complete", L"system", L"steam", L"unity", L"publisher"
    };
    Texts all, names;
    all.push_back(Plain(title));
    size_t colon = title.rfind(L':');
    if (colon != Text::npos)
        all.push_back(Plain(title.substr(colon + 1)));
    all.push_back(Plain(installFolder));
    /* It leaves the front of its name out */
    if (all[0].compare(0, 16, L"battleforwesnoth") == 0)
        all.push_back(L"wesnoth");
    for (size_t i = 0; i < all.size(); i++)
    {
        bool usable = all[i].size() >= 3;
        for (size_t j = 0; j < sizeof(vague) / sizeof(vague[0]); j++)
            usable = usable && all[i] != vague[j];
        for (size_t j = 0; j < names.size(); j++)
            usable = usable && names[j] != all[i];
        if (usable)
            names.push_back(all[i]);
    }
    return names;
}

inline bool Matches(const Texts &saveNames, const Text &folder)
{
    /* "Wesnoth1.18" is Wesnoth. Only with a dot: "Fallout4" is not Fallout */
    size_t end = folder.find_last_not_of(L"0123456789.");
    Text version = end == Text::npos ? Text() : folder.substr(end + 1);
    Text plain = Plain(folder), bare = version.find(L'.', 1) != Text::npos ? Plain(folder.substr(0, end + 1)) : plain;
    for (size_t i = 0; i < saveNames.size(); i++)
        if (saveNames[i] == plain || saveNames[i] == bare)
            return true;
    return false;
}

struct TidyLine
{
    Text Folder, Game;
};

/* One line of pawtidy.txt. False for notes, empty lines and names that aren't one plain folder */
inline bool ReadTidyLine(const Text &line, TidyLine &out)
{
    Text text = Trim(line);
    if (text.empty() || text[0] == L'#')
        return false;
    size_t equal = text.find(L'=');
    if (equal == Text::npos)
        return false;
    out.Folder = Trim(text.substr(0, equal));
    out.Game = Trim(text.substr(equal + 1));
    return !out.Folder.empty() && out.Folder.find_first_of(L"\\/:*?\"<>|") == Text::npos &&
           out.Folder[out.Folder.size() - 1] != L'.';
}

inline Texts Lines(const Text &file)
{
    Texts lines;
    size_t from = 0;
    while (from <= file.size())
    {
        size_t to = file.find(L'\n', from);
        if (to == Text::npos)
            to = file.size();
        lines.push_back(file.substr(from, to - from));
        from = to + 1;
    }
    return lines;
}

/***** what an installer placed. A folder has a backslash at its end, and all that is in it counts *****/

struct Program
{
    Text Key, Title;        /* in "Add or Remove Programs" */
    Text Folder;            /* where it is installed, without a backslash at the end. Empty if nobody knows */
    Texts Files;            /* its icon, its uninstaller */
};

inline Text NoSlash(Text path)
{
    while (!path.empty() && path[path.size() - 1] == L'\\')
        path.erase(path.size() - 1);
    return path;
}

inline bool IsIn(const Text &path, const Text &folder)
{
    return !folder.empty() && path.size() >= folder.size() && Same(path.substr(0, folder.size()), folder) &&
           (path.size() == folder.size() || path[folder.size()] == L'\\');
}

/* Does this note clearly belong to that program? */
inline bool IsOf(const Text &note, const Program &program)
{
    Text path = NoSlash(note);
    bool folder = path.size() != note.size();
    if (IsIn(path, program.Folder) || (folder && IsIn(program.Folder, path)))
        return true;
    for (size_t i = 0; i < program.Files.size(); i++)
        if (folder ? IsIn(program.Files[i], path) : Same(program.Files[i], path))
            return true;
    Text name = path.substr(path.rfind(L'\\') + 1);
    size_t dot = name.rfind(L'.');
    if (!folder && dot != Text::npos)
        name.erase(dot);
    Text title = Plain(WithoutVersion(program.Title));
    return title.size() >= 3 && Plain(name) == title;
}

/* "C:\Games\" made for C:\Games\Foo: only Foo is the program's, others may move in beside it */
inline Text Narrow(const Text &note, const Program &program)
{
    Text path = NoSlash(note);
    if (path.size() != note.size() && !program.Folder.empty() && IsIn(program.Folder, path))
        return program.Folder + L"\\";
    return note;
}

inline void AddNote(Texts &notes, const Text &note)
{
    for (size_t i = 0; i < notes.size(); i++)
        if (Same(notes[i], note) || (notes[i][notes[i].size() - 1] == L'\\' && IsIn(note, NoSlash(notes[i]))))
            return;
    notes.push_back(note);
}

struct Note
{
    unsigned Maker;         /* number of the part of the installer that made it */
    Text Path;
};
typedef std::vector<Note> Notes;

/* Shares out what one installer made. One program in it: everything is that program's. More than
 * one, such as a game that brings a runtime along: what clearly belongs to one of them, and what was
 * made by a part of the installer that worked for only one of them */
inline std::vector<Texts> ShareOut(const Notes &notes, const std::vector<Program> &programs)
{
    std::vector<Texts> shares(programs.size());
    std::vector<size_t> involved;
    for (size_t p = 0; p < programs.size(); p++)
        for (size_t i = 0; i < notes.size(); i++)
            if (IsOf(notes[i].Path, programs[p]))
            {
                involved.push_back(p);
                break;
            }
    for (size_t i = 0; i < notes.size(); i++)
    {
        std::vector<size_t> owners;
        for (size_t j = 0; j < involved.size(); j++)
            if (IsOf(notes[i].Path, programs[involved[j]]))
                owners.push_back(involved[j]);
        for (size_t j = 0; owners.empty() && j < involved.size(); j++)
            for (size_t k = 0; k < notes.size(); k++)
                if ((involved.size() == 1 || notes[k].Maker == notes[i].Maker) && IsOf(notes[k].Path, programs[involved[j]]))
                {
                    owners.push_back(involved[j]);
                    /* and nobody else? */
                    for (size_t l = j + 1; l < involved.size() && owners.size() == 1; l++)
                        for (size_t m = 0; m < notes.size(); m++)
                            if (notes[m].Maker == notes[i].Maker && IsOf(notes[m].Path, programs[involved[l]]))
                            {
                                owners.push_back(involved[l]);
                                break;
                            }
                    break;
                }
        for (size_t j = 0; j < owners.size(); j++)
        {
            Text narrow = Narrow(notes[i].Path, programs[owners[j]]);
            if (owners.size() == 1 || narrow != notes[i].Path)
                AddNote(shares[owners[j]], narrow);
        }
    }
    return shares;
}

}
