/* g++ -O2 -Wall -Wextra tests/shelf_test.cpp -o /tmp/shelf_test && /tmp/shelf_test pawtidy.txt */
#include "../shelf.h"
#include <stdio.h>
#include <fstream>
#include <sstream>
#include <set>
using namespace Shelf;

static int s_bad;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); s_bad++; } } while (0)

int main(int argc, char **argv)
{
    CHECK(Plain(L"The Witcher\u00AE 3: Wild Hunt") == L"thewitcher3wildhunt");
    CHECK(Plain(L"Mount & Blade") == Plain(L"Mount and Blade"));
    CHECK(FolderName(L"Baldur's Gate: II?") == L"Baldur's Gate - II");
    CHECK(FolderName(L"A/B...") == L"A-B");
    CHECK(FolderName(L"con") == L"con game");
    CHECK(FolderName(L"???").empty());
    CHECK(FolderName(L"..\\..\\x") == L"..-..-x");

    CHECK(WithoutVersion(L"OpenTTD 14.1") == L"OpenTTD" && WithoutVersion(L"Portal 2") == L"Portal 2");
    CHECK(WithoutVersion(L"Foo version 7") == L"Foo" && WithoutVersion(L"Bar v1.0 beta") == L"Bar" && WithoutVersion(L"1.5 Men") == L"1.5 Men");

    Text vdf = L"\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n\t\t\"label\" \"path\"\n"
               L"\t\t\"apps\"\n\t\t{\n\t\t\t\"489830\" \"123\"\n\t\t}\n\t}\n\t\"1\"\n\t{\n\t\t\"path\" \"D:\\\\Games\"\n\t}\n}\n";
    Texts paths = VdfValues(vdf, L"path");
    CHECK(paths.size() == 2 && paths[0] == L"C:\\Program Files (x86)\\Steam" && paths[1] == L"D:\\Games");
    Text acf = L"\"AppState\"\n{\n\t\"appid\"\t\t\"489830\"\n\t\"name\"\t\t\"The Elder Scrolls V: Skyrim Special Edition\"\n"
               L"\t\"StateFlags\"\t\t\"4\"\n\t\"installdir\"\t\t\"Skyrim Special Edition\"\n}";
    CHECK(VdfValues(acf, L"name").size() == 1 && VdfValues(acf, L"installdir")[0] == L"Skyrim Special Edition");
    CHECK(VdfValues(L"\"name", L"name").empty());
    CHECK(VdfValues(L"\"name\" \"x\\", L"name").size() == 1);

    Text item = L"{ \"FormatVersion\": 0, \"DisplayName\": \"Some \\\"Game\\\"\", \"InstallLocation\" : \"C:\\\\Games\\\\Some\" }";
    CHECK(JsonText(item, L"DisplayName") == L"Some \"Game\"");
    CHECK(JsonText(item, L"InstallLocation") == L"C:\\Games\\Some");
    CHECK(JsonText(item, L"FormatVersion").empty() && JsonText(item, L"Nope").empty() && JsonText(L"\"a\":\"\\u", L"a").empty());

    Texts skyrim = SaveNames(L"The Elder Scrolls V: Skyrim Special Edition", L"Skyrim Special Edition");
    CHECK(Matches(skyrim, L"Skyrim Special Edition") && !Matches(skyrim, L"Skyrim") && !Matches(skyrim, L"Special Edition"));
    CHECK(!Matches(SaveNames(L"Baldur's Gate: Enhanced Edition", L"bin"), L"Enhanced Edition"));
    CHECK(!Matches(SaveNames(L"Go", L""), L"go"));
    CHECK(Matches(SaveNames(L"Battle for Wesnoth 1.18.8", L"Battle for Wesnoth 1.18.8"), L"Wesnoth1.18"));
    CHECK(!Matches(SaveNames(L"Fallout", L"Fallout"), L"Fallout4"));

    CHECK(IsTool(L"Steamworks Common Redistributables") && IsTool(L"Proton 9.0") && !IsTool(L"Portal 2"));
    CHECK(IsGameFile(L"Steam_API64.dll") && IsGameFile(L"goggame-1207664643.info") && !IsGameFile(L"notepad++.exe"));
    CHECK(IsKnownGame(L"OpenTTD 14.1") && IsKnownGame(L"The Battle for Wesnoth") && IsKnownGame(L"0 A.D.") &&
          !IsKnownGame(L"OpenMW Mod Manager") && !IsKnownGame(L"Osu Notes") && !IsKnownGame(L"Wrye Bash"));
    CHECK(IsHelper(L"unins000.exe") && IsHelper(L"UnityCrashHandler64.exe") && !IsHelper(L"witcher3.exe"));

    TidyLine line;
    CHECK(ReadTidyLine(L"  The Witcher 3 = The Witcher 3: Wild Hunt\r", line) && line.Folder == L"The Witcher 3" &&
          line.Game == L"The Witcher 3: Wild Hunt");
    CHECK(!ReadTidyLine(L"# x = y", line) && !ReadTidyLine(L"..\\x = y", line) && !ReadTidyLine(L"= y", line) && !ReadTidyLine(L".. = y", line));

    {
        Program foo = { L"Foo_is1", L"Foo Quest version 1.2", L"C:\\Games\\Foo", Texts(1, L"C:\\Games\\Foo\\unins000.exe") };
        Program runtime = { L"{123}", L"Some Runtime", L"", Texts(1, L"C:\\ProgramData\\Cache\\rt.exe") };
        Program other = { L"Other", L"Other", L"C:\\Program Files\\Other", Texts() };
        std::vector<Program> all;
        all.push_back(other);
        all.push_back(foo);
        Note made[] =
        {
            { 1, L"C:\\Games\\" }, { 1, L"C:\\Users\\A\\Desktop\\Play it.lnk" }, { 1, L"C:\\ProgramData\\Zed\\" },
            { 2, L"C:\\ProgramData\\Cache\\" }, { 2, L"C:\\Windows\\system32\\rt.dll" }, { 3, L"C:\\Nobody\\" }
        };
        Notes notes(made, made + 3);
        std::vector<Texts> shares = ShareOut(notes, all);
        CHECK(shares[0].empty() && shares[1].size() == 3 && shares[1][0] == L"C:\\Games\\Foo\\");
        all.push_back(runtime);
        notes.assign(made, made + 6);
        shares = ShareOut(notes, all);
        CHECK(shares[0].empty() && shares[1].size() == 3 && shares[2].size() == 2 && shares[2][0] == L"C:\\ProgramData\\Cache\\");
        /* one part made it all: only what is clear */
        for (size_t i = 0; i < notes.size(); i++)
            notes[i].Maker = 1;
        shares = ShareOut(notes, all);
        CHECK(shares[1].size() == 1 && shares[2].size() == 1);
        CHECK(!IsOf(L"C:\\Games\\Foobar\\", foo) && IsOf(L"C:\\Games\\Foo\\new.dll", foo) && !IsOf(L"C:\\Games", foo));
        Texts list;
        AddNote(list, L"C:\\A\\");
        AddNote(list, L"c:\\a\\b.txt");
        AddNote(list, L"C:\\Ab.txt");
        CHECK(list.size() == 2);
        CHECK(ShareOut(Notes(), all)[1].empty() && ShareOut(notes, std::vector<Program>()).empty());
    }

    if (argc > 1)
    {
        std::ifstream in(argv[1]);
        std::stringstream all;
        all << in.rdbuf();
        std::string bytes = all.str();
        Texts lines = Lines(Text(bytes.begin(), bytes.end()));
        std::set<Text> seen;
        for (size_t i = 0; i < lines.size(); i++)
            if (ReadTidyLine(lines[i], line))
                CHECK(!line.Game.empty() && seen.insert(Lower(line.Folder)).second);
        printf("%d folders in the table\n", (int)seen.size());
        CHECK(seen.size() > 10 && seen.size() < 100);
    }
    printf(s_bad ? "%d wrong\n" : "all fine\n", s_bad);
    return s_bad != 0;
}
