/* g++ -O2 -Wall -Wextra tests/update_test.cpp -o /tmp/update_test && /tmp/update_test ../../../media/pawos/update/latest.txt */
#include <stdio.h>
#include <string>
#include "../update.h"

static int s_Failed;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); s_Failed++; } } while (0)
static CLatest l;
static bool Read(const std::string &s) { return ReadLatest(s.data(), s.size(), &l); }

int main(int argc, char **argv)
{
    CHECK(IsNewer("0.2", "0.1"));
    CHECK(IsNewer("0.10", "0.9"));
    CHECK(IsNewer("1.0", "0.99.5"));
    CHECK(IsNewer("0.1.1", "0.1"));
    CHECK(!IsNewer("0.1", "0.1"));
    CHECK(!IsNewer("0.1.0", "0.1"));
    CHECK(!IsNewer("0.1", "0.2"));
    CHECK(!IsNewer("", "0.1"));
    CHECK(!IsNewer("9x", "0.1"));
    CHECK(!IsNewer("99999999999", "0.1"));
    CHECK(!IsNewer("1.2.3.4.5", "0.1"));
    CHECK(!IsNewer("1.", "0.1"));

    CHECK(Read("Version: 0.2\r\nDate: 2027-01-12\r\nPage: https://github.com/Fett-Ohart/PawOS/releases\r\n\r\nTabs!\r\n\r\nMore.\r\n"));
    CHECK(!strcmp(l.Version, "0.2") && l.Year == 2027 && l.Month == 1 && l.Day == 12);
    CHECK(!strcmp(l.Page, UPDATE_HOME "/releases"));
    CHECK(!strcmp(l.News, "Tabs!\n\nMore."));

    CHECK(Read("\xEF\xBB\xBFVersion: 3.0\n\nHi\x1b[2J\x07 there"));
    CHECK(!strcmp(l.News, "Hi[2J there") && l.Year == 0 && !strcmp(l.Page, UPDATE_HOME));

    const char *bad[] = { "https://evil.example/", "http://github.com/Fett-Ohart/PawOS", "https://github.com/Fett-Ohart/PawOS-fake/x",
                          "https://github.com/Fett-Ohart/PawOS/../../evil", "https://github.com/Fett-Ohart/PawOS/\" /x",
                          "https://github.com/Fett-Ohart/PawOS@evil.example", "file:///c:/x.exe", "calc.exe" };
    for (const char *page : bad)
    {
        CHECK(Read(std::string("Version: 1.0\nPage: ") + page + "\n"));
        CHECK(!strcmp(l.Page, UPDATE_HOME));
    }

    CHECK(!Read(""));
    CHECK(!Read("<html><body>404: Not Found</body></html>"));
    CHECK(!Read("Version: soon\n"));
    CHECK(!Read(std::string("Version: 1.0\n\0x", 15)));
    CHECK(!Read("Version: 1.0\n\n" + std::string(UPDATE_MAX_FILE, 'a')));
    CHECK(Read("Version: 1.0\n\n" + std::string(UPDATE_MAX_FILE - 14, 'a')));
    CHECK(!Read("Version: " + std::string(5000, '1') + "\n"));

    /* anything at all, to see that nothing runs over */
    unsigned seed = 7;
    for (int i = 0; i < 200000; i++)
    {
        static const char letters[] = "Version: 0.1\n\nPage: https://github.com/Fett-Ohart/PawOS/Date: 2026-12-31\r.:";
        std::string s;
        for (int n = (seed >> 8) % 90; n; n--)
        {
            seed = seed * 1103515245 + 12345;
            s += (seed >> 16) % 9 ? letters[(seed >> 20) % (sizeof(letters) - 1)] : (char)(seed >> 24);
        }
        seed = seed * 1103515245 + 12345;
        Read(s);
        CHECK(IsOurPage(l.Page));
    }

    if (argc > 1)
    {
        FILE *f = fopen(argv[1], "rb");
        char data[UPDATE_MAX_FILE + 1];
        size_t size = f ? fread(data, 1, sizeof(data), f) : 0;
        CHECK(ReadLatest(data, size, &l) && l.Year && l.News[0]);
        printf("the real file says %s\n", l.Version);
    }
    puts(s_Failed ? "FAILED" : "all good");
    return s_Failed != 0;
}
