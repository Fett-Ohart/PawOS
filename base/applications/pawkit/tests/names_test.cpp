/* Tries names.h and sums.h without PawOS: g++ -O2 -fshort-wchar names_test.cpp -o names_test && ./names_test */
#include <stdio.h>
#include <time.h>
#include <string>
#include "../names.h"
#include "../sums.h"

WCHAR g_Fold[65536];
static int s_Failed;
#define CHECK(x) do { if (!(x)) { s_Failed++; printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

struct W
{
    WCHAR s[300];
    int n;
    W(const char *p) { for (n = 0; p[n]; n++) s[n] = (unsigned char)p[n]; s[n] = 0; }
};

static DWORD Add(CNames &names, DWORD parent, const char *p, WORD flags = 0)
{
    W w(p);
    return names.Add(parent, w.s, w.n, flags);
}

static std::string Path(CNames &names, DWORD entry)
{
    WCHAR path[600];
    int n = names.Path(entry, path, 600);
    std::string s;
    for (int i = 0; i < n; i++)
        s += (char)path[i];
    return s;
}

static std::string Best(CNames &names, const char *text, int which = 0, DWORD *total = NULL)
{
    CHits<10> hits;
    names.Search(CQuery(W(text).s), hits);
    if (total)
        *total = hits.Total;
    return which < hits.Count ? Path(names, hits.Hit[which].Entry) : "";
}

static double Sum(const char *text)
{
    double d;
    return CSum<char>().Work(text, d) ? d : -12345;
}

int main()
{
    for (int i = 0; i < 65536; i++)
        g_Fold[i] = (WCHAR)(i >= 'A' && i <= 'Z' ? i + 32 : i);

    CNames names;
    DWORD c = Add(names, NO_ENTRY, "C:", NAME_FOLDER);
    DWORD win = Add(names, c, "reactos", NAME_FOLDER | NAME_SYSTEM);
    Add(names, win, "beach.dll", NAME_SYSTEM);
    DWORD hol = Add(names, c, "Holiday", NAME_FOLDER);
    DWORD jpg = Add(names, hol, "Beach.jpg");
    Add(names, hol, "long beach party.png");
    Add(names, hol, "MyBeachHouse.txt");
    CHECK(Path(names, jpg) == "C:\\Holiday\\Beach.jpg");
    CHECK(Best(names, "beach") == "C:\\Holiday\\Beach.jpg");
    CHECK(Best(names, "BEACH", 3) == "C:\\reactos\\beach.dll");
    CHECK(Best(names, "beach holiday") == "C:\\Holiday\\Beach.jpg");
    CHECK(Best(names, "holiday\\beach") == "C:\\Holiday\\Beach.jpg");
    CHECK(Best(names, "holiday") == "C:\\Holiday");
    CHECK(Best(names, "*.png") == "C:\\Holiday\\long beach party.png");
    CHECK(Best(names, "be?ch.*") == "C:\\Holiday\\Beach.jpg");
    CHECK(Best(names, "house") == "C:\\Holiday\\MyBeachHouse.txt");
    CHECK(Best(names, "nothing") == "");
    CHECK(Best(names, "   ") == "");
    CHECK(Add(names, hol, "bEACH.JPG") == jpg);

    {
        CNames games;
        DWORD g = Add(games, NO_ENTRY, "C:", NAME_FOLDER), s7 = Add(games, g, "Saves 07", NAME_FOLDER), s8 = Add(games, g, "Saves 08", NAME_FOLDER);
        Add(games, s8, "slot 071 wolf.sav");
        Add(games, s7, "slot 100 wolf.sav");
        CHECK(Best(games, "saves 07 wolf") == "C:\\Saves 07\\slot 100 wolf.sav");
        CHECK(Best(games, "saves 07 wolf", 1) == "C:\\Saves 08\\slot 071 wolf.sav");
    }

    /* renaming, moving, removing */
    W sea("sea.jpg");
    CHECK(names.Rename(jpg, hol, sea.s, sea.n));
    CHECK(Best(names, "sea.jpg") == "C:\\Holiday\\sea.jpg");
    CHECK(names.Find(hol, W("beach.jpg").s, 9) == NO_ENTRY);
    CHECK(names.Rename(jpg, c, sea.s, sea.n));
    CHECK(Best(names, "sea.jpg") == "C:\\sea.jpg");
    names.Remove(hol);
    CHECK(Best(names, "house") == "");
    CHECK(Best(names, "sea") == "C:\\sea.jpg");
    DWORD hol2 = Add(names, c, "holiday", NAME_FOLDER);
    CHECK(hol2 != hol && Best(names, "house") == "");
    names.Remove(hol);
    CHECK(names.Find(c, W("holiday").s, 7) == hol2);

    /* sums */
    CHECK(Sum("2+3*4") == 14);
    CHECK(Sum("(2+3)*4=") == 20);
    CHECK(Sum("20% * 80") == 16);
    CHECK(Sum("2^3^2") == 512);
    CHECK(Sum("-2^2") == -4);
    CHECK(Sum("1,250 x 2") == 2500);
    CHECK(fabs(Sum("0.1+0.2") - 0.3) < 1e-12);
    CHECK(Sum("2026") == -12345);
    CHECK(Sum("report 3") == -12345);
    CHECK(Sum("1/0") == -12345);
    CHECK(Sum("3+") == -12345);
    CHECK(Sum("1,2+3") == -12345);
    CHECK(Sum(std::string(5000, '(').c_str()) == -12345);

    /* a big drive */
    CNames big;
    DWORD root = Add(big, NO_ENTRY, "D:", NAME_FOLDER), folder = root;
    const char *words[] = { "photo", "report", "save", "texture", "sound", "wolf", "level", "backup" };
    srand(1);
    clock_t t = clock();
    for (int i = 0; i < 1000000; i++)
    {
        char s[80];
        sprintf(s, "%s_%s_%d.dat", words[rand() % 8], words[rand() % 8], i);
        DWORD e = Add(big, folder, s, i % 20 ? 0 : NAME_FOLDER);
        if (i % 20 == 0)
            folder = i % 400 ? e : root;
    }
    printf("adding a million names: %.0f ms\n", (clock() - t) * 1000.0 / CLOCKS_PER_SEC);
    const char *asks[] = { "w", "wolf", "wolf 9999", "zebra", "*.dat" };
    for (int i = 0; i < 5; i++)
    {
        DWORD total;
        t = clock();
        Best(big, asks[i], 0, &total);
        printf("\"%s\": %u found in %.0f ms\n", asks[i], total, (clock() - t) * 1000.0 / CLOCKS_PER_SEC);
    }
    printf(s_Failed ? "%d FAILED\n" : "all passed\n", s_Failed);
    return s_Failed != 0;
}
