/* g++ -O2 -Wall -Wextra tests/rename_test.cpp -o /tmp/rename_test && /tmp/rename_test */
#include <stdio.h>
#include <stdlib.h>
typedef int BOOL, INT;
typedef unsigned UINT;
#define TRUE 1
#define FALSE 0
#include "../rename.h"

static int s_Failed;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); s_Failed++; } } while (0)

static std::vector<CRenameItem> Items(const std::vector<std::wstring> &names)
{
    std::vector<CRenameItem> items;
    for (size_t i = 0; i < names.size(); i++)
        items.push_back(CRenameItem(names[i], FALSE));
    return items;
}

/* does the steps on a pretend folder: nothing may be written over, and everybody must arrive */
static void Play(std::vector<CRenameItem> &items, const std::set<std::wstring> &others)
{
    std::vector<CRenameStep> steps = PlanSteps(items, others);
    std::set<std::wstring> folder(others);
    std::vector<std::wstring> now;
    for (size_t i = 0; i < items.size(); i++)
    {
        folder.insert(LowerCase(items[i].Old));
        now.push_back(items[i].Old);
    }
    size_t size = folder.size();
    for (size_t i = 0; i < steps.size(); i++)
    {
        CHECK(now[steps[i].Item] == steps[i].From);
        CHECK(folder.erase(LowerCase(steps[i].From)) == 1);
        CHECK(folder.insert(LowerCase(steps[i].To)).second);
        now[steps[i].Item] = steps[i].To;
    }
    CHECK(folder.size() == size);
    for (size_t i = 0; i < items.size(); i++)
        CHECK(now[i] == (items[i].State == NAME_NEW ? items[i].New : items[i].Old));
}

int main()
{
    std::set<std::wstring> none, others;
    UINT wrong;
    CRenameRules r;
    std::vector<CRenameItem> items = Items({ L"IMG_1.JPG", L"img_2.jpg", L"IMG_10.jpg" });
    CHECK(MakeNames(items, r, none, &wrong) == 0 && !wrong);

    r.Pattern = L"Beach trip";
    CHECK(MakeNames(items, r, none, &wrong) == 3 && !wrong);
    CHECK(items[0].New == L"Beach trip 1.JPG" && items[2].New == L"Beach trip 3.jpg");
    r.Pattern = L"Beach ###";
    r.Start = 9;
    MakeNames(items, r, none, &wrong);
    CHECK(items[0].New == L"Beach 009.JPG" && items[1].New == L"Beach 010.jpg");
    r.Pattern = L"#";
    MakeNames(items, r, none, &wrong);
    CHECK(items[0].New == L"09.JPG" && items[1].New == L"10.jpg");
    others.insert(L"10.jpg");
    CHECK(MakeNames(items, r, others, &wrong) == 2 && wrong == 1 && items[1].State == NAME_TAKEN);

    r = CRenameRules();
    r.Find = L"img_";
    r.Replace = L"Dog ";
    CHECK(MakeNames(items, r, none, &wrong) == 3 && items[1].New == L"Dog 2.jpg");
    r.MatchCase = TRUE;
    CHECK(MakeNames(items, r, none, &wrong) == 1);
    r.Find = L".jpg";       /* the ending stays */
    CHECK(MakeNames(items, r, none, &wrong) == 0);

    r = CRenameRules();
    r.Pattern = L"Old * (#)";
    MakeNames(items, r, none, &wrong);
    CHECK(items[0].New == L"Old IMG_1 (1).JPG");
    r.Pattern = L"what?";
    MakeNames(items, r, none, &wrong);
    CHECK(wrong == 3 && items[0].State == NAME_BAD);
    r = CRenameRules();
    r.Letters = LETTERS_FIRST;
    items = Items({ L"my OLD dog.txt", L"MY-CAT.tar.gz", L".profile" });
    MakeNames(items, r, none, &wrong);
    CHECK(items[0].New == L"My Old Dog.txt" && items[1].New == L"My-Cat.tar.gz" && items[2].New == L".profile");
    items = Items({ L"a1.txt", L"b1.txt" });
    r = CRenameRules();
    r.Find = L"b";
    r.Replace = L"a";
    CHECK(MakeNames(items, r, none, &wrong) == 0 && wrong == 2);
    CHECK(!IsGoodName(L"con.txt") && !IsGoodName(L"LPT1") && !IsGoodName(L"x.") && !IsGoodName(L" x") && IsGoodName(L"console.txt"));

    /* a row that moves up, one that moves down, only big letters, a circle, and by chance */
    items = Items({ L"1", L"2", L"3", L"4" });
    r = CRenameRules();
    r.Pattern = L"#";
    r.Start = 2;
    CHECK(MakeNames(items, r, none, &wrong) == 4);
    CHECK(PlanSteps(items, none).size() == 4);
    Play(items, none);
    items = Items({ L"2", L"3", L"4" });
    r.Start = 1;
    MakeNames(items, r, none, &wrong);
    CHECK(PlanSteps(items, none).size() == 3);
    Play(items, none);
    items = Items({ L"dog", L"DOGS" });
    items[0].New = L"DOG";
    items[0].State = NAME_NEW;
    Play(items, none);
    for (int round = 0; round < 3000; round++)
    {
        size_t n = 1 + rand() % 12;
        std::vector<std::wstring> from, to;
        for (size_t i = 0; i < n * 2; i++)
            from.push_back(Digits((UINT)i, 1));
        to = from;
        for (size_t i = n * 2; i > 1; i--)
        {
            std::swap(from[i - 1], from[rand() % i]);
            std::swap(to[i - 1], to[rand() % i]);
        }
        from.resize(n);
        items = Items(from);
        for (size_t i = 0; i < n; i++)
        {
            items[i].New = to[i];
            items[i].State = to[i] == from[i] ? NAME_SAME : NAME_NEW;
        }
        others.clear();
        others.insert(L"~paw0001.tmp");
        Play(items, others);
    }
    items.clear();
    for (UINT i = 0; i < 20000; i++)
        items.push_back(CRenameItem(Digits(i + 1, 1), FALSE));
    r.Start = 2;
    MakeNames(items, r, none, &wrong);
    Play(items, none);
    puts(s_Failed ? "FAILED" : "all passed");
    return s_Failed != 0;
}
