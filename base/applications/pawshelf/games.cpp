/*
 * PROJECT:     PawOS Games folder
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Gives every installed game a folder in Games, with ways to the game, its files and its saves
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Only shortcuts are made here. The game's own files, its mods and its saves are never written to, moved or deleted.
 */

#include "pawshelf.h"

using namespace Shelf;

struct Game
{
    Text Id, Title, Dir;
    Text Program, Arguments;    /* how to start it */
    Text Icon;                  /* a file with its icon */
    Text SteamId;
};

typedef std::vector<Game> Games;

static Text SteamFolder()
{
    static const struct { HKEY Root; LPCWSTR Key, Value; REGSAM View; } places[] =
    {
        { HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", 0 },
        { HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath", KEY_WOW64_32KEY },
        { HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath", KEY_WOW64_64KEY },
    };
    for (size_t i = 0; i < _countof(places); i++)
    {
        Text path = RegText(places[i].Root, places[i].Key, places[i].Value, places[i].View);
        for (size_t j = 0; j < path.size(); j++)
            if (path[j] == L'/')
                path[j] = L'\\';
        if (IsFolder(path))
            return path;
    }
    return Text();
}

static Text EpicFolder()
{
    Text data = KnownFolder(FOLDERID_ProgramData);
    return data.empty() ? data : data + L"\\Epic\\EpicGamesLauncher\\Data\\Manifests";
}

/* Where a shop notes down its games */
Texts ShopFolders()
{
    Texts folders;
    Text steam = SteamFolder();
    if (!steam.empty() && IsFolder(steam + L"\\steamapps"))
        folders.push_back(steam + L"\\steamapps");
    if (IsFolder(EpicFolder()))
        folders.push_back(EpicFolder());
    return folders;
}

static Texts List(const Text &folder, LPCWSTR pattern, bool folders)
{
    Texts names;
    WIN32_FIND_DATAW data;
    HANDLE hFind = FindFirstFileW((folder + L"\\" + pattern).c_str(), &data);
    if (hFind == INVALID_HANDLE_VALUE)
        return names;
    do
    {
        bool isFolder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (isFolder == folders && lstrcmpW(data.cFileName, L".") && lstrcmpW(data.cFileName, L".."))
            names.push_back(data.cFileName);
    }
    while (names.size() < 2000 && FindNextFileW(hFind, &data));
    FindClose(hFind);
    return names;
}

struct Look
{
    INT Seen;
    bool IsGame;
    Text Program;           /* the biggest one that is nearest to the top */
    INT Depth;
    ULONGLONG Size;
};

static void LookInside(const Text &folder, INT depth, Look &look)
{
    WIN32_FIND_DATAW data;
    Texts deeper;
    HANDLE hFind = FindFirstFileW((folder + L"\\*").c_str(), &data);
    if (hFind == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (++look.Seen > 4000)
            break;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (data.cFileName[0] != L'.' && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                deeper.push_back(folder + L"\\" + data.cFileName);
            continue;
        }
        if (IsGameFile(data.cFileName))
            look.IsGame = true;
        ULONGLONG size = ((ULONGLONG)data.nFileSizeHigh << 32) | data.nFileSizeLow;
        if (Same(PathFindExtensionW(data.cFileName), L".exe") && !IsHelper(data.cFileName) &&
            (look.Program.empty() || (depth == look.Depth && size > look.Size)))
        {
            look.Program = folder + L"\\" + data.cFileName;
            look.Depth = depth;
            look.Size = size;
        }
    }
    while (FindNextFileW(hFind, &data));
    FindClose(hFind);
    for (size_t i = 0; depth < 3 && i < deeper.size(); i++)
        LookInside(deeper[i], depth + 1, look);
}

static Look LookAt(const Text &folder)
{
    Look look = { 0, false, Text(), 0, 0 };
    LookInside(folder, 0, look);
    return look;
}

static void Add(Games &games, const Game &game)
{
    if (game.Title.empty() || FolderName(game.Title).empty() || IsTool(game.Title))
        return;
    for (size_t i = 0; i < games.size(); i++)
        if (games[i].Id == game.Id || (!game.Dir.empty() && Same(games[i].Dir, game.Dir)))
            return;
    games.push_back(game);
}

/***** where games come from *****/

static void FindSteam(Games &games)
{
    Text steam = SteamFolder();
    if (steam.empty())
        return;
    Texts libraries = VdfValues(ReadFileText(steam + L"\\steamapps\\libraryfolders.vdf"), L"path");
    libraries.push_back(steam);
    for (size_t i = 0; i < libraries.size(); i++)
    {
        Text apps = NoSlash(libraries[i]) + L"\\steamapps";
        Texts files = List(apps, L"appmanifest_*.acf", false);
        for (size_t j = 0; j < files.size(); j++)
        {
            Text file = ReadFileText(apps + L"\\" + files[j]);
            Texts id = VdfValues(file, L"appid"), name = VdfValues(file, L"name");
            Texts dir = VdfValues(file, L"installdir"), state = VdfValues(file, L"StateFlags");
            /* 4 = all of it is there */
            if (id.empty() || name.empty() || dir.empty() || state.empty() || !(_wtoi(state[0].c_str()) & 4))
                continue;
            if (id[0].find_first_not_of(L"0123456789") != Text::npos || dir[0].find_first_of(L"\\/:") != Text::npos)
                continue;
            Game game;
            game.SteamId = id[0];
            game.Id = L"steam-" + id[0];
            game.Title = name[0];
            game.Dir = apps + L"\\common\\" + dir[0];
            game.Program = steam + L"\\steam.exe";
            game.Arguments = L"-applaunch " + id[0];
            if (!IsFolder(game.Dir))
                continue;
            game.Icon = LookAt(game.Dir).Program;
            Add(games, game);
        }
    }
}

static void FindGog(Games &games)
{
    static const WCHAR list[] = L"SOFTWARE\\GOG.com\\Games";
    static const REGSAM views[] = { KEY_WOW64_32KEY, KEY_WOW64_64KEY };
    for (size_t v = 0; v < _countof(views); v++)
    {
        HKEY hKey;
        WCHAR name[64];
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, list, 0, KEY_ENUMERATE_SUB_KEYS | views[v], &hKey) != ERROR_SUCCESS)
            continue;
        for (DWORD i = 0; RegEnumKeyW(hKey, i, name, _countof(name)) == ERROR_SUCCESS; i++)
        {
            Text key = Text(list) + L"\\" + name;
            /* extras of a game say which one they belong to */
            if (!RegText(HKEY_LOCAL_MACHINE, key, L"dependsOn", views[v]).empty())
                continue;
            Game game;
            game.Id = Text(L"gog-") + name;
            game.Title = RegText(HKEY_LOCAL_MACHINE, key, L"gameName", views[v]);
            game.Dir = NoSlash(RegText(HKEY_LOCAL_MACHINE, key, L"path", views[v]));
            game.Program = RegText(HKEY_LOCAL_MACHINE, key, L"exe", views[v]);
            game.Arguments = RegText(HKEY_LOCAL_MACHINE, key, L"launchParam", views[v]);
            if (!IsFolder(game.Dir))
                continue;
            if (!PathFileExistsW(game.Program.c_str()))
                game.Program = LookAt(game.Dir).Program;
            game.Icon = game.Program;
            Add(games, game);
        }
        RegCloseKey(hKey);
    }
}

static void FindEpic(Games &games)
{
    Text folder = EpicFolder();
    Texts files = List(folder, L"*.item", false);
    for (size_t i = 0; i < files.size(); i++)
    {
        Text file = ReadFileText(folder + L"\\" + files[i]);
        Game game;
        game.Id = L"epic-" + JsonText(file, L"AppName");
        game.Title = JsonText(file, L"DisplayName");
        game.Dir = JsonText(file, L"InstallLocation");
        for (size_t j = 0; j < game.Dir.size(); j++)
            if (game.Dir[j] == L'/')
                game.Dir[j] = L'\\';
        game.Dir = NoSlash(game.Dir);
        if (!IsFolder(game.Dir) || game.Id.find(L'\\') != Text::npos)
            continue;
        Text exe = JsonText(file, L"LaunchExecutable");
        for (size_t j = 0; j < exe.size(); j++)
            if (exe[j] == L'/')
                exe[j] = L'\\';
        game.Program = game.Dir + L"\\" + exe;
        if (exe.empty() || !PathFileExistsW(game.Program.c_str()))
            game.Program = LookAt(game.Dir).Program;
        game.Icon = game.Program;
        Add(games, game);
    }
}

/* "C:\Game\game.exe",0 -> C:\Game\game.exe */
static Text ProgramIn(Text line)
{
    line = Trim(line);
    if (!line.empty() && line[0] == L'"')
        return line.substr(1, line.find(L'"', 1) - 1);
    size_t end = Lower(line).find(L".exe");
    return end == Text::npos ? Text() : line.substr(0, end + 4);
}

static bool MayBeProgramFolder(const Text &dir)
{
    if (dir.size() < 4 || dir[1] != L':' || !IsFolder(dir))
        return false;
    WCHAR windows[MAX_PATH];
    GetWindowsDirectoryW(windows, _countof(windows));
    if (IsIn(dir, windows))
        return false;
    /* A folder that holds other things too, like Program Files itself */
    Texts homes;
    homes.push_back(KnownFolder(FOLDERID_ProgramFiles));
    homes.push_back(KnownFolder(FOLDERID_ProgramFilesX86));
    homes.push_back(KnownFolder(FOLDERID_Profile));
    homes.push_back(KnownFolder(FOLDERID_Desktop));
    homes.push_back(KnownFolder(FOLDERID_Documents));
    homes.push_back(KnownFolder(FOLDERID_LocalAppData));
    homes.push_back(KnownFolder(FOLDERID_RoamingAppData));
    for (size_t i = 0; i < homes.size(); i++)
        if (!homes[i].empty() && IsIn(homes[i], dir))
            return false;
    return true;
}

/* All of "Add or Remove Programs" */
std::vector<Program> InstalledPrograms()
{
    static const WCHAR list[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
    static const struct { HKEY Root; REGSAM View; } places[] =
    {
        { HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY }, { HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY }, { HKEY_CURRENT_USER, 0 }
    };
    std::vector<Program> programs;
    for (size_t p = 0; p < _countof(places); p++)
    {
        HKEY hKey;
        WCHAR name[256];
        if (RegOpenKeyExW(places[p].Root, list, 0, KEY_ENUMERATE_SUB_KEYS | places[p].View, &hKey) != ERROR_SUCCESS)
            continue;
        for (DWORD i = 0; RegEnumKeyW(hKey, i, name, _countof(name)) == ERROR_SUCCESS; i++)
        {
            Text key = Text(list) + L"\\" + name;
            Program program;
            program.Key = name;
            program.Title = RegText(places[p].Root, key, L"DisplayName", places[p].View);
            if (program.Title.empty() || !RegText(places[p].Root, key, L"ParentKeyName", places[p].View).empty())
                continue;
            program.Folder = NoSlash(RegText(places[p].Root, key, L"InstallLocation", places[p].View));
            if (!program.Folder.empty() && program.Folder[0] == L'"')
                program.Folder = NoSlash(program.Folder.substr(1, program.Folder.find(L'"', 1) - 1));
            static const LPCWSTR values[] = { L"DisplayIcon", L"UninstallString" };
            for (size_t v = 0; v < _countof(values); v++)
            {
                Text file = ProgramIn(RegText(places[p].Root, key, values[v], places[p].View));
                size_t slash = file.rfind(L'\\');
                if (slash == Text::npos)
                    continue;
                program.Files.push_back(file);
                if (program.Folder.empty() && file.find(L'\\') != slash && MayBeProgramFolder(file.substr(0, slash)))
                    program.Folder = file.substr(0, slash);
            }
            if (!MayBeProgramFolder(program.Folder))
                program.Folder.clear();
            programs.push_back(program);
        }
        RegCloseKey(hKey);
    }
    return programs;
}

static void FindInstalled(Games &games)
{
    Text steam = SteamFolder();
    std::vector<Program> programs = InstalledPrograms();
    for (size_t i = 0; i < programs.size(); i++)
    {
        const Program &program = programs[i];
        if (program.Folder.empty() || Same(program.Folder, steam))
            continue;
        Look look = LookAt(program.Folder);
        if (!look.IsGame && !IsKnownGame(WithoutVersion(program.Title)))
            continue;
        Game game;
        game.Title = WithoutVersion(program.Title);
        game.Id = L"app-" + Plain(game.Title);
        game.Dir = program.Folder;
        game.Program = look.Program;
        /* the first of its files is its icon, and mostly the game itself */
        if (!program.Files.empty() && IsIn(program.Files[0], game.Dir) && !IsHelper(PathFindFileNameW(program.Files[0].c_str())) &&
            PathFileExistsW(program.Files[0].c_str()))
        {
            game.Program = program.Files[0];
        }
        game.Icon = game.Program;
        Add(games, game);
    }
}

/***** where saves are *****/

static Text SavesIn(const Text &root, INT depth, const Texts &names, const Text &notThis)
{
    if (!IsFolder(root))
        return Text();
    Texts folders = List(root, L"*", true);
    for (size_t i = 0; i < folders.size(); i++)
    {
        Text path = root + L"\\" + folders[i];
        if (Matches(names, folders[i]) && !IsIn(notThis, path))
        {
            Text unreal = path + L"\\Saved\\SaveGames";
            return IsFolder(unreal) ? unreal : path;
        }
    }
    for (size_t i = 0; depth > 1 && i < folders.size(); i++)
    {
        Text found = SavesIn(root + L"\\" + folders[i], depth - 1, names, notThis);
        if (!found.empty())
            return found;
    }
    return Text();
}

static Text FindSaves(const Game &game)
{
    Text saved = KnownFolder(FOLDERID_SavedGames), documents = KnownFolder(FOLDERID_Documents);

    /* the table knows some games by name */
    std::vector<TidyLine> table = TidyTable();
    for (size_t i = 0; i < table.size(); i++)
    {
        if (table[i].Game == L"*" || Plain(table[i].Game) != Plain(game.Title))
            continue;
        if (IsFolder(saved + L"\\" + table[i].Folder))
            return saved + L"\\" + table[i].Folder;
        if (IsFolder(documents + L"\\" + table[i].Folder))
            return documents + L"\\" + table[i].Folder;
    }

    Texts names = SaveNames(game.Title, PathFindFileNameW(game.Dir.c_str()));
    Text places[] = { saved, documents, KnownFolder(FOLDERID_RoamingAppData), KnownFolder(FOLDERID_LocalAppDataLow),
                      KnownFolder(FOLDERID_LocalAppData) };
    for (size_t i = 0; i < _countof(places); i++)
    {
        Text found = SavesIn(places[i], 2, names, game.Dir);
        if (!found.empty())
            return found;
    }

    if (!game.SteamId.empty())
    {
        Text users = SteamFolder() + L"\\userdata";
        Texts ids = List(users, L"*", true);
        for (size_t i = 0; i < ids.size(); i++)
        {
            Text path = users + L"\\" + ids[i] + L"\\" + game.SteamId + L"\\remote";
            if (IsFolder(path))
                return path;
        }
    }
    return Text();
}

/***** the folder *****/

static bool MakeLink(const Text &file, const Text &target, const Text &arguments, const Text &folder, const Text &icon, LPCWSTR tip)
{
    IShellLinkW *link;
    if (target.empty() || FAILED(CoCreateInstance(CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void **)&link)))
        return false;
    link->SetPath(target.c_str());
    if (!arguments.empty())
        link->SetArguments(arguments.c_str());
    if (!folder.empty())
        link->SetWorkingDirectory(folder.c_str());
    if (!icon.empty())
        link->SetIconLocation(icon.c_str(), 0);
    link->SetDescription(tip);
    IPersistFile *persist;
    HRESULT hr = link->QueryInterface(IID_IPersistFile, (void **)&persist);
    if (SUCCEEDED(hr))
    {
        hr = persist->Save(file.c_str(), TRUE);
        persist->Release();
    }
    link->Release();
    if (SUCCEEDED(hr))
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, file.c_str(), NULL);
    return SUCCEEDED(hr);
}

static void SetShelfText(const Text &id, LPCWSTR value, const Text &text)
{
    SHSetValueW(HKEY_CURRENT_USER, (Text(SHELF_KEY L"\\") + id).c_str(), value, REG_SZ, text.c_str(),
                (DWORD)((text.size() + 1) * sizeof(WCHAR)));
}

static Text ShelfText(const Text &id, LPCWSTR value)
{
    return RegText(HKEY_CURRENT_USER, Text(SHELF_KEY L"\\") + id, value);
}

static void MakeGameLinks(const Text &path, const Text &folder, const Game &game)
{
    size_t slash = game.Program.rfind(L'\\');
    MakeLink(path + L"\\Play " + folder + L".lnk", game.Program, game.Arguments,
             slash == Text::npos ? game.Dir : game.Program.substr(0, slash), game.Icon, L"Starts the game");
    MakeLink(path + L"\\Game files.lnk", game.Dir, Text(), Text(), Text(), L"The folder the game is installed in");
}

/* The folder shows the game's own icon */
static void SetFolderIcon(const Text &path, const Text &icon)
{
    if (icon.empty())
        return;
    Text ini = path + L"\\desktop.ini";
    WritePrivateProfileStringW(L".ShellClassInfo", L"IconFile", icon.c_str(), ini.c_str());
    WritePrivateProfileStringW(L".ShellClassInfo", L"IconIndex", L"0", ini.c_str());
    WritePrivateProfileStringW(NULL, NULL, NULL, ini.c_str());
    SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY);
}

static void TakeFolderIcon(const Text &path)
{
    Text ini = path + L"\\desktop.ini";
    SetFileAttributesW(ini.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(ini.c_str());
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
}

static bool GiveSaves(const Text &path, const Game &game)
{
    Text saves = FindSaves(game);
    if (saves.empty() || !MakeLink(path + L"\\Saves.lnk", saves, Text(), Text(), Text(), L"Where the game keeps your saves"))
        return false;
    SetShelfText(game.Id, L"Saves", saves);
    return true;
}

/* Is there still a program in it? */
static bool HasProgram(const Text &dir)
{
    WIN32_FIND_DATAW found;
    HANDLE hFind = FindFirstFileW((dir + L"\\*.exe").c_str(), &found);
    if (hFind == INVALID_HANDLE_VALUE)
        return false;
    FindClose(hFind);
    return true;
}

/* An uninstalled game. Its saves stay on the shelf; without any, the shelf goes.
 * False if its files are still there: an uninstaller often signs off first and deletes then */
static bool TakeDown(const Text &games, const Text &id)
{
    Text dir = ShelfText(id, L"Dir"), folder = ShelfText(id, L"Folder"), saves = ShelfText(id, L"Saves");
    /* A drive that isn't plugged in is no uninstalled game */
    WCHAR root[4] = { dir.empty() ? L'C' : dir[0], L':', L'\\', 0 };
    if (!IsFolder(root) || folder.empty() || folder.find_first_of(L"\\/:") != Text::npos)
        return true;
    /* Uninstallers often leave empty folders. A shop's game counts until its folder is gone */
    if (IsFolder(dir) && (id.compare(0, 4, L"app-") != 0 || HasProgram(dir)))
        return false;
    Text path = games + L"\\" + folder;
    if (IsFolder(path))
    {
        DeleteFileW((path + L"\\Play " + folder + L".lnk").c_str());
        DeleteFileW((path + L"\\Game files.lnk").c_str());
        TakeFolderIcon(path);       /* it was in the game's files */
        SetShelfText(id, L"Dir", Text());
        if (IsFolder(saves) && PathFileExistsW((path + L"\\Saves.lnk").c_str()))
        {
            SHChangeNotify(SHCNE_UPDATEDIR, SHCNF_PATHW, path.c_str(), NULL);
            return true;
        }
        DeleteFileW((path + L"\\Saves.lnk").c_str());
        /* Only an empty shelf can go. What the user put there stays */
        if (RemoveDirectoryW(path.c_str()))
            SHChangeNotify(SHCNE_RMDIR, SHCNF_PATHW, path.c_str(), NULL);
    }
    SHDeleteKeyW(HKEY_CURRENT_USER, (Text(SHELF_KEY L"\\") + id).c_str());
    return true;
}

static void PutOwnGames(const Text &games)
{
    static const struct { LPCWSTR Exe, Name; } own[] =
    {
        { L"sol.exe", L"Solitaire" }, { L"spider.exe", L"Spider Solitaire" }, { L"winmine.exe", L"Minesweeper" }
    };
    /* Once only: a user who throws them out means it */
    if (!RegText(HKEY_CURRENT_USER, SHELF_KEY, L"Own").empty())
        return;
    WCHAR system[MAX_PATH];
    GetSystemDirectoryW(system, _countof(system));
    for (size_t i = 0; i < _countof(own); i++)
    {
        Text exe = Text(system) + L"\\" + own[i].Exe;
        if (PathFileExistsW(exe.c_str()))
            MakeLink(games + L"\\" + own[i].Name + L".lnk", exe, Text(), Text(), Text(), L"Comes with PawOS");
    }
    SHSetValueW(HKEY_CURRENT_USER, SHELF_KEY, L"Own", REG_SZ, L"1", 2 * sizeof(WCHAR));
}

bool SyncShelves(bool *lookAgain)
{
    Text games = KnownFolder(FOLDERID_Profile);
    if (games.empty())
        return true;
    games += L"\\Games";
    if (!IsFolder(games) && !CreateDirectoryW(games.c_str(), NULL))
        return true;
    PutOwnGames(games);

    Games found;
    FindSteam(found);
    FindGog(found);
    FindEpic(found);
    FindInstalled(found);

    bool complete = true;
    for (size_t i = 0; i < found.size(); i++)
    {
        const Game &game = found[i];
        Text folder = ShelfText(game.Id, L"Folder");
        if (folder.empty())
        {
            Text name = FolderName(game.Title);
            folder = name;
            for (INT n = 2; n < 100 && PathFileExistsW((games + L"\\" + folder).c_str()); n++)
                folder = name + L" (" + (WCHAR)(L'0' + n / 10) + (WCHAR)(L'0' + n % 10) + L")";
            Text path = games + L"\\" + folder;
            if (!CreateDirectoryW(path.c_str(), NULL))
                continue;
            MakeGameLinks(path, folder, game);
            SetFolderIcon(path, game.Icon);
            SetShelfText(game.Id, L"Folder", folder);
            SetShelfText(game.Id, L"Dir", game.Dir);
            SHChangeNotify(SHCNE_MKDIR, SHCNF_PATHW, path.c_str(), NULL);
            if (!GiveSaves(path, game))
                complete = false;
            continue;
        }

        /* The user threw the shelf out or gave it another name: it's theirs now */
        Text path = games + L"\\" + folder;
        if (!IsFolder(path))
            continue;
        if (!Same(ShelfText(game.Id, L"Dir"), game.Dir))
        {
            MakeGameLinks(path, folder, game);
            SetFolderIcon(path, game.Icon);
            SetShelfText(game.Id, L"Dir", game.Dir);
        }
        if (ShelfText(game.Id, L"Saves").empty() && !GiveSaves(path, game))
            complete = false;
    }

    Texts gone;
    HKEY hKey;
    WCHAR id[256];
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SHELF_KEY, 0, KEY_ENUMERATE_SUB_KEYS, &hKey) == ERROR_SUCCESS)
    {
        for (DWORD i = 0; RegEnumKeyW(hKey, i, id, _countof(id)) == ERROR_SUCCESS; i++)
        {
            bool here = false;
            for (size_t j = 0; j < found.size(); j++)
                here = here || Same(found[j].Id, id);
            if (!here)
                gone.push_back(id);
        }
        RegCloseKey(hKey);
    }
    for (size_t i = 0; i < gone.size(); i++)
        if (!TakeDown(games, gone[i]))
            *lookAgain = true;
    return complete;
}
