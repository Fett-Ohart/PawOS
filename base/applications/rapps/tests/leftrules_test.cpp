/* g++ -Wall -Wextra tests/leftrules_test.cpp -o /tmp/left && /tmp/left */
#include "../include/leftrules.h"
#include <stdio.h>
using namespace LeftRules;
static int bad;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); bad++; } } while (0)
static bool Clean(const wchar_t *in, const wchar_t *want)
{
    wchar_t out[LEFT_MAX_NAME];
    CleanName(in, out);
    if (wcscmp(out, want))
        printf("%ls -> %ls\n", in, out);
    return !wcscmp(out, want);
}
int main()
{
    CHECK(Clean(L"7-Zip 24.09 (x64 edition)", L"7-Zip"));
    CHECK(Clean(L"Notepad++ (64-bit x64)", L"Notepad++"));
    CHECK(Clean(L"Portal 2", L"Portal 2"));
    CHECK(Clean(L"VLC media player version 3.0", L"VLC media player"));
    CHECK(Clean(L"Paint.NET v5.0.1", L"Paint.NET"));
    CHECK(Clean(L"Foo - 1.2", L"Foo"));
    CHECK(Clean(L"1.2", L"1.2"));
    CHECK(Clean(L"  ", L""));
    CHECK(IsUsable(L"7-Zip") && IsUsable(L"VLC") && IsUsable(L"Portal 2"));
    CHECK(!IsUsable(L"") && !IsUsable(L"Go") && !IsUsable(L"Microsoft") && !IsUsable(L"common files") && !IsUsable(L"..."));
    CHECK(!IsUsable(L"a\\b") && !IsUsable(L"{1234-abc}") && !IsUsable(L"%TEMP%") && !IsUsable(L"1.2") && !IsUsable(L"abc."));
    const wchar_t *kept[] = { L"C:\\Windows", L"C:\\Program Files", L"C:\\Users\\Me\\AppData\\Roaming", L"", L"C:\\Program Files\\Suite\\Other" };
    CHECK(MayGo(L"C:\\Program Files\\Foo", kept, 5));
    CHECK(MayGo(L"C:\\Program Files (x86)", kept, 5) && MayGo(L"D:\\Games\\Foo", kept, 5));
    CHECK(!MayGo(L"C:\\Program Files", kept, 5) && !MayGo(L"c:\\program files", kept, 5) && !MayGo(L"C:\\Users", kept, 5));
    CHECK(!MayGo(L"C:\\Users\\Me", kept, 5) && !MayGo(L"C:\\Program Files\\Suite", kept, 5));
    CHECK(!MayGo(L"C:\\", kept, 5) && !MayGo(L"C:", kept, 5) && !MayGo(L"\\\\server\\x", kept, 5) && !MayGo(L"", kept, 5));
    CHECK(!MayGo(L"C:\\Foo\\..", kept, 5) && !MayGo(L"C:\\PROGRA~1", kept, 5) && !MayGo(L"C:\\Foo\\", kept, 5));
    CHECK(IsInside(L"C:\\a\\b", L"C:\\A") && !IsInside(L"C:\\ab", L"C:\\a") && IsInside(L"C:\\a", L"C:\\a\\"));
    const wchar_t *never[] = { L"C:\\Windows", L"", L"C:\\Users\\Me\\Documents" };
    CHECK(MayOffer(L"C:\\ProgramData\\Zed", L"C:\\Users\\Me\\Desktop", never, 3) && MayOffer(L"C:\\Users\\Me\\Desktop\\Foo.LNK", L"C:\\Users\\Me\\Desktop", never, 3));
    CHECK(!MayOffer(L"C:\\Users\\Me\\Desktop\\letter.txt", L"C:\\Users\\Me\\Desktop", never, 3) && !MayOffer(L"c:\\windows\\system32\\x.dll", L"", never, 3));
    CHECK(!MayOffer(L"C:\\Users\\Me\\Documents\\Foo", L"", never, 3));
    puts(bad ? "FAILED" : "all good");
    return bad != 0;
}
