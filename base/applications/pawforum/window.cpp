/*
 * PROJECT:     PawOS Community
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The window: questions, answers, asking. The forum without a web browser around it
 * COPYRIGHT:   Copyright 2027 Rune Paw
 *
 * How a PawOS window looks: media/pawos/STYLE.md. Ordinary controls on one surface, so that the keyboard, the screen
 * reader and Large letters work by themselves. Each call to the forum runs in a thread of its own and comes back as
 * a message; an answer that nobody waits for any more is thrown away.
 */

#include "pawforum.h"
#include <windowsx.h>
#include <commctrl.h>
#include <richedit.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <stdlib.h>
#include <time.h>
#include <reactos/pawui.h>
#include "resource.h"

#define RULES_TOPIC     "1"                 /* the first page of the forum, made by its setup */
#define URL_CONTACT     L"https://runepaw.games/contact/"
#define URL_GITHUB      L"https://github.com/Fett-Ohart/PawOS"
#define KEY_FORUM       L"Software\\PawOS\\Forum"

#define CX_WINDOW       820                 /* at 96 dpi */
#define CY_WINDOW       600
#define EDGE            24
#define PER_PAGE        20
#define PER_TOPIC       50
#define WM_ANSWER       (WM_APP + 1)

enum { AT_LIST, AT_READ, AT_WRITE, AT_SIGNIN, AT_JOIN, AT_CLOSED };
enum { ASK_LIST, ASK_MORE, ASK_READ, ASK_READMORE, ASK_TOPICS, ASK_SIGNIN, ASK_JOIN, ASK_FORGOT, ASK_SEND };

struct TOPIC
{
    char Id[16];
    WCHAR Title[220], Under[200], Room[60];
    BOOL Solved;
};

static HINSTANCE s_hInstance;
static HWND s_hwnd;
static PAWUI s_Ui;
static INT s_View = -1, s_Before = AT_LIST;   /* where "Cancel" goes back to */
static WCHAR s_Status[600];
static BOOL s_StatusBad;

static char s_Token[200];
static WCHAR s_Name[64];

static TOPIC *s_Topics;
static INT s_cTopics;
static BOOL s_More;                 /* the list goes on */
static WCHAR s_Find[200];

static char s_Topic[16];            /* the one that is open, "" for a new question */
static WCHAR s_TopicTitle[220];
static TEXTBUF s_Page;              /* as RTF, without its head */
static INT s_Shown;                 /* posts in it */
static BOOL s_MorePosts, s_Locked;
static BOOL s_WantWrite;            /* signing in was only on the way to writing */
static struct { BOOL On; char Topic[16]; WCHAR Title[220]; } s_Rules;   /* they were opened while joining; what was open before */
static char s_Rooms[16][16];

static LONG s_Turn[2];              /* reading, writing: only the newest of each counts */
static BOOL s_Busy;                 /* something is being sent */

struct CStr
{
    WCHAR Text[500];
    CStr(UINT id, ...)
    {
        WCHAR format[500];
        va_list args;
        if (!LoadStringW(s_hInstance, id, format, _countof(format)))
            format[0] = 0;
        va_start(args, id);
        StringCchVPrintfW(Text, _countof(Text), format, args);
        va_end(args);
    }
    operator LPCWSTR() const { return Text; }
};

static void Wide(const char *utf8, LPWSTR text, INT count)
{
    /* cut at the end if it is too long, that's fine for names and titles */
    INT need = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    WCHAR *all = need > 0 ? (WCHAR *)malloc(need * sizeof(WCHAR)) : NULL;
    text[0] = 0;
    if (all && MultiByteToWideChar(CP_UTF8, 0, utf8, -1, all, need))
        StringCchCopyW(text, count, all);
    for (INT i = 0; text[i]; i++)
    {
        /* no line breaks, and nothing that turns the direction of writing */
        if (text[i] < 32 || (text[i] >= 0x202A && text[i] <= 0x202E) || (text[i] >= 0x2066 && text[i] <= 0x2069))
            text[i] = L' ';
    }
    free(all);
}

static char *Narrow(LPCWSTR text)
{
    INT need = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char *utf8 = (char *)calloc(1, need + 1);
    if (utf8)
        WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8, need, NULL, NULL);
    return utf8;
}

static char *FieldText(INT id)
{
    HWND field = GetDlgItem(s_hwnd, id);
    INT size = GetWindowTextLengthW(field) + 1;
    WCHAR *text = (WCHAR *)calloc(size, sizeof(WCHAR));
    char *utf8 = NULL;
    if (text)
    {
        GetWindowTextW(field, text, size);
        utf8 = Narrow(text);
        SecureZeroMemory(text, size * sizeof(WCHAR));
        free(text);
    }
    return utf8;
}

static void Forget(char *secret)
{
    if (secret)
        SecureZeroMemory(secret, strlen(secret));
    free(secret);
}

/***** the account. The password isn't kept, only the key that the forum gave for it, readable for this user alone *****/

static void LoadAccount()
{
    BYTE data[1000];
    DWORD size = sizeof(data), nameSize = sizeof(s_Name) - sizeof(WCHAR);
    DATA_BLOB in, out;
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, KEY_FORUM, 0, KEY_READ, &key))
        return;
    if (!RegQueryValueExW(key, L"Key", NULL, NULL, data, &size))
    {
        in.pbData = data;
        in.cbData = size;
        if (CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out))
        {
            if (out.cbData < sizeof(s_Token))
                CopyMemory(s_Token, out.pbData, out.cbData);
            LocalFree(out.pbData);
        }
    }
    if (RegQueryValueExW(key, L"Name", NULL, NULL, (BYTE *)s_Name, &nameSize))
        s_Name[0] = 0;
    RegCloseKey(key);
}

static void SaveAccount()
{
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, KEY_FORUM, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL))
        return;
    if (s_Token[0])
    {
        DATA_BLOB in = { (DWORD)strlen(s_Token), (BYTE *)s_Token }, out;
        if (CryptProtectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &out))
        {
            RegSetValueExW(key, L"Key", 0, REG_BINARY, out.pbData, out.cbData);
            LocalFree(out.pbData);
        }
        RegSetValueExW(key, L"Name", 0, REG_SZ, (const BYTE *)s_Name, (lstrlenW(s_Name) + 1) * sizeof(WCHAR));
    }
    else
    {
        RegDeleteValueW(key, L"Key");
        RegDeleteValueW(key, L"Name");
    }
    RegCloseKey(key);
}

/***** calls *****/

struct JOB
{
    INT What;
    LONG Turn;
    char Verb[8], Path[1200], Token[200];
    char *Body;
    WCHAR Name[64];                     /* for signing in after joining */
    NET_ANSWER Answer;
    char Key[200];
};

static INT KindOf(INT what) { return what >= ASK_SIGNIN; }

static DWORD WINAPI Worker(void *context)
{
    JOB *job = (JOB *)context;
    if (job->What == ASK_JOIN)
    {
        /* Body: what the forum gets for the new account, then a zero, then what it gets for signing in */
        const char *second = job->Body + strlen(job->Body) + 1;
        NET_ANSWER in = { 0 };
        Net_Join(job->Body, &job->Answer);
        if (job->Answer.Status == 201)
        {
            Net_Ask("POST", "/api/token", second, NULL, &in);
            StringCbCopyA(job->Key, sizeof(job->Key), Js_Text(in.Answer, "token"));
            Js_Free(in.Answer);
            if (job->Key[0])
            {
                /* the tick in the window counts for the forum too */
                Net_Ask("POST", "/api/fof-terms-policies/1/accept", "{}", job->Key, &in);
                Js_Free(in.Answer);
            }
        }
        SecureZeroMemory((void *)second, strlen(second));
    }
    else
        Net_Ask(job->Verb, job->Path, job->Body, job->Token[0] ? job->Token : NULL, &job->Answer);
    if (job->Body)
        SecureZeroMemory(job->Body, strlen(job->Body));
    if (!PostMessageW(s_hwnd, WM_ANSWER, 0, (LPARAM)job))
    {
        Js_Free(job->Answer.Answer);
        free(job->Body);
        free(job);
    }
    return 0;
}

static void Status(LPCWSTR text, BOOL bad = FALSE)
{
    StringCchCopyW(s_Status, _countof(s_Status), text);
    s_StatusBad = bad;
    SetDlgItemTextW(s_hwnd, IDC_LABEL + 9, s_Status);
    InvalidateRect(GetDlgItem(s_hwnd, IDC_LABEL + 9), NULL, TRUE);
}

static void SetBusy(BOOL busy)
{
    static const INT ids[] = { IDC_SEND, IDC_SIGNIN, IDC_JOIN, IDC_FORGOT };
    s_Busy = busy;
    for (UINT i = 0; i < _countof(ids); i++)
        EnableWindow(GetDlgItem(s_hwnd, ids[i]), !busy);
}

/* Takes the body over. NULL for reading. */
static void Ask(INT what, const char *verb, const char *path, char *body, LPCWSTR name = NULL)
{
    JOB *job = (JOB *)calloc(1, sizeof(*job));
    HANDLE thread = NULL;
    DWORD id;
    if (job)
    {
        job->What = what;
        job->Turn = ++s_Turn[KindOf(what)];
        job->Body = body;
        StringCbCopyA(job->Verb, sizeof(job->Verb), verb);
        if (SUCCEEDED(StringCbCopyA(job->Path, sizeof(job->Path), path)))
        {
            StringCbCopyA(job->Token, sizeof(job->Token), s_Token);
            if (name)
                StringCchCopyW(job->Name, _countof(job->Name), name);
            thread = CreateThread(NULL, 0, Worker, job, 0, &id);
        }
    }
    if (!thread)
    {
        Forget(body);
        free(job);
        Status(CStr(IDS_TROUBLE), TRUE);
        return;
    }
    CloseHandle(thread);
    if (KindOf(what))
        SetBusy(TRUE);
    Status(CStr(IDS_LOADING));
}

/***** the page with a question and its answers *****/

static INT64 TimeOf(const char *iso)
{
    INT y, m, d, h, n, s;
    SYSTEMTIME st = { 0 };
    FILETIME ft;
    if (sscanf(iso, "%d-%d-%dT%d:%d:%d", &y, &m, &d, &h, &n, &s) != 6)
        return 0;
    st.wYear = (WORD)y; st.wMonth = (WORD)m; st.wDay = (WORD)d;
    st.wHour = (WORD)h; st.wMinute = (WORD)n; st.wSecond = (WORD)s;
    if (!SystemTimeToFileTime(&st, &ft))
        return 0;
    return ((INT64)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000000;
}

static void Ago(const char *iso, LPWSTR text, INT count)
{
    FILETIME ft, local;
    SYSTEMTIME st;
    INT64 then = TimeOf(iso), passed;
    GetSystemTimeAsFileTime(&ft);
    passed = ((INT64)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000000 - then;
    text[0] = 0;
    if (!then)
        return;
    if (passed < 60)                /* also a PC whose clock is behind */
        StringCchCopyW(text, count, CStr(IDS_NOW));
    else if (passed < 3600)
        StringCchCopyW(text, count, CStr(IDS_MINUTES, (INT)(passed / 60)));
    else if (passed < 86400)
        StringCchCopyW(text, count, CStr(IDS_HOURS, (INT)(passed / 3600)));
    else if (passed < 86400 * 14)
        StringCchCopyW(text, count, CStr(IDS_DAYS, (INT)(passed / 86400)));
    else
    {
        then *= 10000000;
        ft.dwLowDateTime = (DWORD)then;
        ft.dwHighDateTime = (DWORD)(then >> 32);
        if (FileTimeToLocalFileTime(&ft, &local) && FileTimeToSystemTime(&local, &st))
            GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &st, NULL, text, count);
    }
}

/* Somebody or something the answer brought along ("included") */
static const JS *Along(const JS *answer, const char *type, const char *id)
{
    const JS *one = Js_At(answer, "included");
    for (one = one ? one->First : NULL; one && *id; one = one->Next)
    {
        if (!strcmp(Js_Text(one, "type"), type) && !strcmp(Js_Text(one, "id"), id))
            return one;
    }
    return NULL;
}

static void WriterOf(const JS *answer, const JS *what, LPWSTR name, INT count)
{
    const char *text = Js_Text(Along(answer, "users", Js_Text(what, "relationships.user.data.id")), "attributes.displayName");
    if (*text)
        Wide(text, name, count);
    else
        StringCchCopyW(name, count, CStr(IDS_GONE));
}

static void AddWide(TEXTBUF *buf, LPCWSTR text)
{
    char *utf8 = Narrow(text);
    if (utf8)
        Rtf_Text(buf, utf8);
    free(utf8);
}

static void AddPosts(const JS *answer)
{
    const JS *post = Js_At(answer, "data");
    for (post = post ? post->First : NULL; post; post = post->Next)
    {
        WCHAR name[80], ago[60];
        const char *html = Js_Text(post, "attributes.contentHtml");
        s_Shown++;
        if (strcmp(Js_Text(post, "attributes.contentType"), "comment") || !*html)
            continue;                       /* "renamed the discussion" and such */
        WriterOf(answer, post, name, _countof(name));
        Ago(Js_Text(post, "attributes.createdAt"), ago, _countof(ago));
        Buf_Str(&s_Page, "\\pard\\plain\\sb200\\sa60\\f0\\fs21\\b\\cf3 ");
        AddWide(&s_Page, name);
        Buf_Str(&s_Page, "\\b0\\fs17\\cf2    ");
        AddWide(&s_Page, ago);
        if (*Js_Text(post, "attributes.editedAt"))
        {
            Buf_Str(&s_Page, ", ");
            AddWide(&s_Page, CStr(IDS_EDITED));
        }
        Buf_Str(&s_Page, "\\par\r\n");
        Rtf_Post(&s_Page, html);
    }
    s_MorePosts = *Js_Text(answer, "links.next") != 0;
    post = Js_At(Along(answer, "discussions", s_Topic), "attributes.isLocked");
    s_Locked = post && post->Kind == JS_TRUE;
}

struct FEED { const char *Data; size_t Left; };

static DWORD CALLBACK Feed(DWORD_PTR cookie, BYTE *to, LONG size, LONG *done)
{
    FEED *feed = (FEED *)cookie;
    *done = (LONG)min((size_t)size, feed->Left);
    CopyMemory(to, feed->Data, *done);
    feed->Data += *done;
    feed->Left -= *done;
    return 0;
}

static void ShowPage(BOOL stay)
{
    HWND page = GetDlgItem(s_hwnd, IDC_PAGE);
    TEXTBUF rtf = { 0 };
    char head[500];
    LOGFONTW lf;
    POINT at = { 0, 0 };
    COLORREF c[3] = { s_Ui.Text, s_Ui.Dim, s_Ui.Accent };
    FEED feed;
    EDITSTREAM stream = { (DWORD_PTR)&feed, 0, Feed };
    char *face;

    GetObjectW(s_Ui.Font, sizeof(lf), &lf);
    face = Narrow(lf.lfFaceName);
    Buf_Str(&rtf, "{\\rtf1\\ansi\\uc1\\deff0{\\fonttbl{\\f0\\fswiss ");
    Rtf_Text(&rtf, face ? face : "Tahoma");
    free(face);
    StringCbPrintfA(head, sizeof(head), ";}{\\f1\\fmodern Lucida Console;}}{\\colortbl;\\red%d\\green%d\\blue%d;\\red%d\\green%d\\blue%d;\\red%d\\green%d\\blue%d;}\r\n",
                    GetRValue(c[0]), GetGValue(c[0]), GetBValue(c[0]), GetRValue(c[1]), GetGValue(c[1]), GetBValue(c[1]),
                    GetRValue(c[2]), GetGValue(c[2]), GetBValue(c[2]));
    Buf_Str(&rtf, head);
    if (s_Page.Data && !s_Page.Failed)
        Buf_Add(&rtf, s_Page.Data, s_Page.Size);
    if (s_MorePosts)
    {
        Buf_Str(&rtf, "\\pard\\plain\\sb200\\f0\\fs18\\cf2 ");
        AddWide(&rtf, CStr(IDS_LONGER));
        Buf_Str(&rtf, "\\par\r\n");
    }
    Buf_Str(&rtf, "}");

    if (stay)
        SendMessageW(page, EM_GETSCROLLPOS, 0, (LPARAM)&at);
    SendMessageW(page, WM_SETREDRAW, FALSE, 0);
    SendMessageW(page, EM_SETBKGNDCOLOR, 0, s_Ui.Page);
    SendMessageW(page, EM_AUTOURLDETECT, TRUE, 0);
    if (!rtf.Failed)
    {
        feed.Data = rtf.Data;
        feed.Left = rtf.Size;
        SendMessageW(page, EM_STREAMIN, SF_RTF, (LPARAM)&stream);
    }
    SendMessageW(page, EM_SETSEL, 0, 0);
    SendMessageW(page, EM_SETSCROLLPOS, 0, (LPARAM)&at);
    SendMessageW(page, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(page, NULL, TRUE);
    free(rtf.Data);
}

/***** the list *****/

static void AddTopics(const JS *answer)
{
    const JS *one = Js_At(answer, "data");
    HWND list = GetDlgItem(s_hwnd, IDC_LIST);
    INT count = 0, top = (INT)SendMessageW(list, LB_GETTOPINDEX, 0, 0), chosen = (INT)SendMessageW(list, LB_GETCURSEL, 0, 0);
    TOPIC *bigger;

    for (const JS *i = one ? one->First : NULL; i; i = i->Next)
        count++;
    bigger = (TOPIC *)realloc(s_Topics, (s_cTopics + count + 1) * sizeof(TOPIC));
    if (!bigger)
        return;
    s_Topics = bigger;
    for (one = one ? one->First : NULL; one; one = one->Next)
    {
        TOPIC *t = &s_Topics[s_cTopics];
        WCHAR name[80], ago[60];
        const long answers = Js_Number(one, "attributes.commentCount") - 1;
        const JS *best = Js_At(one, "attributes.hasBestAnswer");
        ZeroMemory(t, sizeof(*t));
        if (FAILED(StringCbCopyA(t->Id, sizeof(t->Id), Js_Text(one, "id"))) || strspn(t->Id, "0123456789") != strlen(t->Id) || !t->Id[0])
            continue;
        Wide(Js_Text(one, "attributes.title"), t->Title, _countof(t->Title));
        WriterOf(answer, one, name, _countof(name));
        Ago(Js_Text(one, "attributes.lastPostedAt"), ago, _countof(ago));
        StringCchCopyW(t->Under, _countof(t->Under), CStr(IDS_BY, name,
                       answers < 1 ? (LPCWSTR)CStr(IDS_NOANSWER) : answers == 1 ? (LPCWSTR)CStr(IDS_ONEANSWER) : (LPCWSTR)CStr(IDS_ANSWERS, answers), ago));
        Wide(Js_Text(Along(answer, "tags", Js_Text(one, "relationships.tags.data.0.id")), "attributes.name"), t->Room, _countof(t->Room));
        t->Solved = best && best->Kind != JS_FALSE && best->Kind != JS_NULL;
        s_cTopics++;
    }
    s_More = *Js_Text(answer, "links.next") != 0;

    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (INT i = 0; i < s_cTopics; i++)
    {
        /* the screen reader reads these */
        WCHAR line[500];
        StringCchPrintfW(line, _countof(line), L"%s, %s", s_Topics[i].Title, s_Topics[i].Under);
        SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)line);
    }
    if (s_More)
        SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)(LPCWSTR)CStr(IDS_MORE));
    SendMessageW(list, LB_SETCURSEL, chosen >= 0 ? chosen : 0, 0);
    SendMessageW(list, LB_SETTOPINDEX, top, 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, NULL, TRUE);
}

static void GetList(BOOL more)
{
    TEXTBUF path = { 0 };
    char *find = Narrow(s_Find), offset[40];
    Buf_Str(&path, "/api/discussions?include=user,tags&page%5Blimit%5D=20&page%5Boffset%5D=");
    StringCbPrintfA(offset, sizeof(offset), "%d", more ? s_cTopics : 0);
    Buf_Str(&path, offset);
    if (find && *find)
    {
        Buf_Str(&path, "&filter%5Bq%5D=");
        Buf_Url(&path, find);
    }
    if (!path.Failed)
        Ask(more ? ASK_MORE : ASK_LIST, "GET", path.Data, NULL);
    free(find);
    free(path.Data);
}

static void DrawTopic(const DRAWITEMSTRUCT *item)
{
    HDC hdc = item->hDC;
    RECT rc = item->rcItem;
    UINT state = ((item->itemState & ODS_SELECTED) ? PAWUI_CHOSEN : 0) | ((item->itemState & ODS_FOCUS) ? PAWUI_FOCUS : 0);
    HBRUSH face = CreateSolidBrush(s_Ui.Page);
    COLORREF words, under;

    FillRect(hdc, &rc, face);
    DeleteObject(face);
    if (item->itemID == (UINT)-1)
        return;
    rc.bottom = rc.top + PawUi_Scale(&s_Ui, 50);    /* the last one on the page may be cut off, not squeezed */
    InflateRect(&rc, -PawUi_Scale(&s_Ui, 4), -PawUi_Scale(&s_Ui, 1));
    PawUi_Row(&s_Ui, hdc, &rc, state);
    InflateRect(&rc, -PawUi_Scale(&s_Ui, 12), -PawUi_Scale(&s_Ui, 5));
    words = (state & PAWUI_CHOSEN) ? PawUi_RowText(&s_Ui, state) : s_Ui.Text;
    under = (state & PAWUI_CHOSEN) ? words : s_Ui.Dim;
    if ((INT)item->itemID >= s_cTopics)
    {
        PawUi_Text(&s_Ui, hdc, s_Ui.Bold, (state & PAWUI_CHOSEN) ? words : s_Ui.Accent, CStr(IDS_MORE), &rc, 0);
        return;
    }
    const TOPIC *t = &s_Topics[item->itemID];
    RECT top = rc, bottom = rc, side;
    top.bottom = bottom.top = (rc.top + rc.bottom) / 2;
    side = bottom;
    side.left = side.right - PawUi_Scale(&s_Ui, 170);
    bottom.right = side.left;
    if (t->Solved)
    {
        RECT mark = top;
        mark.left = mark.right - PawUi_Scale(&s_Ui, 80);
        top.right = mark.left;
        PawUi_Text(&s_Ui, hdc, s_Ui.Bold, (state & PAWUI_CHOSEN) ? words : s_Ui.Accent, CStr(IDS_SOLVED), &mark, DT_RIGHT | DT_SINGLELINE | DT_VCENTER);
    }
    PawUi_Text(&s_Ui, hdc, s_Ui.Bold, words, t->Title, &top, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    PawUi_Text(&s_Ui, hdc, s_Ui.Font, under, t->Under, &bottom, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    PawUi_Text(&s_Ui, hdc, s_Ui.Font, under, t->Room, &side, DT_RIGHT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

/***** the views *****/

/* What is on which page. Label n stands in front of a field. */
static const struct { INT Id; UINT Views; } s_Where[] =
{
#define V(x) (1 << (x))
    { IDC_ACCOUNT, V(AT_LIST) | V(AT_READ) },
    { IDC_FIND, V(AT_LIST) }, { IDC_ASK, V(AT_LIST) }, { IDC_LIST, V(AT_LIST) },
    { IDC_BACK, V(AT_READ) }, { IDC_REPLY, V(AT_READ) }, { IDC_PAGE, V(AT_READ) },
    { IDC_LABEL + 0, V(AT_WRITE) }, { IDC_TOPIC, V(AT_WRITE) },
    { IDC_LABEL + 1, V(AT_WRITE) }, { IDC_TITLE, V(AT_WRITE) },
    { IDC_LABEL + 2, V(AT_WRITE) }, { IDC_WORDS, V(AT_WRITE) },
    { IDC_LABEL + 3, V(AT_SIGNIN) | V(AT_JOIN) }, { IDC_NAME, V(AT_SIGNIN) | V(AT_JOIN) },
    { IDC_LABEL + 4, V(AT_JOIN) }, { IDC_MAIL, V(AT_JOIN) },
    { IDC_LABEL + 5, V(AT_SIGNIN) | V(AT_JOIN) }, { IDC_PASSWORD, V(AT_SIGNIN) | V(AT_JOIN) },
    { IDC_ADULT, V(AT_JOIN) }, { IDC_RULES, V(AT_JOIN) },
    { IDC_SEND, V(AT_WRITE) }, { IDC_SIGNIN, V(AT_SIGNIN) }, { IDC_JOIN, V(AT_SIGNIN) | V(AT_JOIN) },
    { IDC_FORGOT, V(AT_SIGNIN) }, { IDC_CANCEL, V(AT_WRITE) | V(AT_SIGNIN) | V(AT_JOIN) },
    { IDC_AGAIN, V(AT_CLOSED) }, { IDC_CONTACT, V(AT_CLOSED) }, { IDC_WEBPAGE, V(AT_CLOSED) },
};

static INT LineHeight()
{
    TEXTMETRICW tm = { 0 };
    HDC hdc = GetDC(s_hwnd);
    HGDIOBJ old = SelectObject(hdc, s_Ui.Font);
    GetTextMetricsW(hdc, &tm);
    SelectObject(hdc, old);
    ReleaseDC(s_hwnd, hdc);
    return tm.tmHeight + 2;
}

static INT ButtonWidth(INT id)
{
    WCHAR text[200];
    SIZE size = { 0 };
    HDC hdc = GetDC(s_hwnd);
    HGDIOBJ old = SelectObject(hdc, s_Ui.Bold);
    GetDlgItemTextW(s_hwnd, id, text, _countof(text));
    GetTextExtentPoint32W(hdc, text, lstrlenW(text), &size);
    SelectObject(hdc, old);
    ReleaseDC(s_hwnd, hdc);
    return max((INT)size.cx + PawUi_Scale(&s_Ui, 28), PawUi_Scale(&s_Ui, 90));
}

/* Where people write or read gets a box with round corners, drawn by the window around the control */
static const INT s_Boxed[] = { IDC_FIND, IDC_LIST, IDC_PAGE, IDC_TITLE, IDC_WORDS, IDC_NAME, IDC_MAIL, IDC_PASSWORD };
static RECT s_Box[_countof(s_Boxed)];

static void Put(INT id, INT x, INT y, INT cx, INT cy)
{
    for (UINT i = 0; i < _countof(s_Boxed); i++)
    {
        if (s_Boxed[i] != id)
            continue;
        SetRect(&s_Box[i], x, y, x + cx, y + cy);
        const BOOL line = id != IDC_LIST && id != IDC_PAGE && id != IDC_WORDS;
        const INT side = PawUi_Scale(&s_Ui, id == IDC_LIST ? 4 : 8), high = line ? LineHeight() : cy - 2 * PawUi_Scale(&s_Ui, 5);
        x += side;
        cx -= line ? 2 * side : side + PawUi_Scale(&s_Ui, 4);   /* the scroll bar stays near the edge */
        y += (cy - high) / 2;
        cy = high;
    }
    SetWindowPos(GetDlgItem(s_hwnd, id), NULL, x, y, cx, cy, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

/* A row of buttons from the left */
static void PutButtons(const INT *ids, INT x, INT y)
{
    for (; *ids; ids++)
    {
        const INT width = ButtonWidth(*ids);
        Put(*ids, x, y, width, PawUi_Scale(&s_Ui, 30));
        x += width + PawUi_Scale(&s_Ui, 8);
    }
}

static void Arrange()
{
#define S(x) PawUi_Scale(&s_Ui, x)
    RECT rc;
    GetClientRect(s_hwnd, &rc);
    const INT left = S(EDGE), right = rc.right - S(EDGE), wide = max(right - left, 50), foot = rc.bottom - S(40);
    INT y, width, status = foot + S(4);

    width = ButtonWidth(IDC_ACCOUNT);
    Put(IDC_ACCOUNT, right - width, S(16), width, S(30));
    switch (s_View)
    {
        case AT_LIST:
            width = ButtonWidth(IDC_ASK);
            Put(IDC_ASK, right - width, S(78), width, S(30));
            Put(IDC_FIND, left, S(78), max(right - width - S(12) - left, 50), S(30));
            Put(IDC_LIST, left, S(120), wide, max(foot - S(120), 20));
            break;
        case AT_READ:
        {
            static const INT ids[] = { IDC_BACK, IDC_REPLY, 0 };
            PutButtons(ids, left, S(62));
            Put(IDC_PAGE, left, S(104), wide, max(foot - S(104), 20));
            break;
        }
        case AT_WRITE:
        {
            static const INT ids[] = { IDC_SEND, IDC_CANCEL, 0 };
            y = S(80);
            if (!s_Topic[0])
            {
                Put(IDC_LABEL + 0, left, y, wide, S(20));
                Put(IDC_TOPIC, left, y + S(20), min(wide, S(300)), S(260));
                Put(IDC_LABEL + 1, left, y + S(56), wide, S(20));
                Put(IDC_TITLE, left, y + S(76), wide, S(30));
                y += S(116);
            }
            Put(IDC_LABEL + 2, left, y, wide, S(20));
            Put(IDC_WORDS, left, y + S(20), wide, max(foot - S(42) - y - S(20), 30));
            PutButtons(ids, left, foot - S(34));
            break;
        }
        case AT_SIGNIN:
        case AT_JOIN:
        {
            static const INT in[] = { IDC_SIGNIN, IDC_CANCEL, IDC_FORGOT, 0 }, join[] = { IDC_JOIN, IDC_CANCEL, 0 };
            const INT field = min(wide, S(320));
            y = S(90);
            for (INT i = 3; i <= 5; i++)
            {
                if (i == 4 && s_View == AT_SIGNIN)
                    continue;
                Put(IDC_LABEL + i, left, y, wide, S(20));
                Put(IDC_NAME + i - 3, left, y + S(20), field, S(30));
                y += S(60);
            }
            if (s_View == AT_JOIN)
            {
                Put(IDC_ADULT, left, y, wide, S(24));
                width = ButtonWidth(IDC_RULES);
                Put(IDC_RULES, left, y + S(30), width, S(30));
                y += S(76);
            }
            PutButtons(s_View == AT_JOIN ? join : in, left, y + S(6));
            if (s_View == AT_SIGNIN)
                Put(IDC_JOIN, left, y + S(96), ButtonWidth(IDC_JOIN), S(30));
            status = min(status, y + S(46));
            break;
        }
        case AT_CLOSED:
        {
            static const INT ids[] = { IDC_AGAIN, IDC_CONTACT, IDC_WEBPAGE, 0 };
            PutButtons(ids, left, S(110));
            break;
        }
    }
    Put(IDC_LABEL + 9, left, status, wide, S(34));
    RedrawWindow(s_hwnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
#undef S
}

static void SetAccountText()
{
    SetDlgItemTextW(s_hwnd, IDC_ACCOUNT, s_Token[0] ? CStr(IDS_SIGNOUT, s_Name) : CStr(IDS_SIGNIN));
}

static void Show(INT view)
{
    static const INT first[] = { IDC_LIST, IDC_PAGE, IDC_TOPIC, IDC_NAME, IDC_NAME, IDC_AGAIN };
    s_View = view;
    SetDlgItemTextW(s_hwnd, IDC_LABEL + 2, CStr(s_Topic[0] ? IDS_YOURANSWER : IDS_WORDS));
    SetDlgItemTextW(s_hwnd, IDC_LABEL + 3, CStr(view == AT_JOIN ? IDS_NAME : IDS_NAMEORMAIL));
    SetDlgItemTextW(s_hwnd, IDC_JOIN, CStr(view == AT_JOIN ? IDS_MAKE : IDS_JOIN));
    SetAccountText();
    for (UINT i = 0; i < _countof(s_Where); i++)
    {
        BOOL there = (s_Where[i].Views & (1 << view)) != 0;
        if (view == AT_WRITE && s_Topic[0] && (s_Where[i].Id == IDC_TOPIC || s_Where[i].Id == IDC_TITLE ||
                                                 s_Where[i].Id == IDC_LABEL || s_Where[i].Id == IDC_LABEL + 1))
            there = FALSE;
        if (s_Where[i].Id == IDC_ACCOUNT && s_Rules.On)
            there = FALSE;
        if (s_Where[i].Id == IDC_REPLY && s_Locked && !s_MorePosts)
            there = FALSE;
        ShowWindow(GetDlgItem(s_hwnd, s_Where[i].Id), there ? SW_SHOW : SW_HIDE);
    }
    if (!s_Rules.On && view != AT_JOIN)
        SetDlgItemTextW(s_hwnd, IDC_PASSWORD, L"");
    Arrange();
    SetFocus(GetDlgItem(s_hwnd, view == AT_WRITE && s_Topic[0] ? IDC_WORDS : first[view]));
}

static void Open(const char *id, LPCWSTR title)
{
    char path[200];
    StringCbCopyA(s_Topic, sizeof(s_Topic), id);
    StringCchCopyW(s_TopicTitle, _countof(s_TopicTitle), title);
    s_Page.Size = 0;
    s_Shown = 0;
    s_MorePosts = s_Locked = FALSE;
    ShowPage(FALSE);
    SetDlgItemTextW(s_hwnd, IDC_REPLY, CStr(IDS_REPLY));
    Show(AT_READ);
    StringCbPrintfA(path, sizeof(path), "/api/posts?include=user,discussion&sort=number&page%%5Blimit%%5D=%d&filter%%5Bdiscussion%%5D=%s", PER_TOPIC, s_Topic);
    Ask(ASK_READ, "GET", path, NULL);
}

static void ReadOn()
{
    char path[200];
    StringCbPrintfA(path, sizeof(path), "/api/posts?include=user,discussion&sort=number&page%%5Blimit%%5D=%d&page%%5Boffset%%5D=%d&filter%%5Bdiscussion%%5D=%s",
                    PER_TOPIC, s_Shown, s_Topic);
    Ask(ASK_READMORE, "GET", path, NULL);
}

/* An answer if a question is open, a new question if not */
static void StartWriting()
{
    if (!s_Token[0])
    {
        s_Before = s_View;
        s_WantWrite = TRUE;
        Show(AT_SIGNIN);
        Status(L"");
        return;
    }
    Show(AT_WRITE);
    Status(L"");
    if (!s_Topic[0] && SendDlgItemMessageW(s_hwnd, IDC_TOPIC, CB_GETCOUNT, 0, 0) <= 0)
        Ask(ASK_TOPICS, "GET", "/api/tags", NULL);
}

/* From signing in to where the person was. The page is asked for again, the rules may have been in it. */
static void GoBack()
{
    if (s_Before == AT_READ && s_Topic[0])
    {
        WCHAR title[220];
        char id[16];
        StringCchCopyW(title, _countof(title), s_TopicTitle);
        StringCbCopyA(id, sizeof(id), s_Topic);
        Open(id, title);
    }
    else
        Show(AT_LIST);
}

static BOOL MayLeave()
{
    if (s_View != AT_WRITE)
        return TRUE;
    if (GetWindowTextLengthW(GetDlgItem(s_hwnd, IDC_WORDS)) || (!s_Topic[0] && GetWindowTextLengthW(GetDlgItem(s_hwnd, IDC_TITLE))))
    {
        if (MessageBoxW(s_hwnd, CStr(IDS_LOSE), CStr(IDS_TITLE), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES)
            return FALSE;
    }
    SetDlgItemTextW(s_hwnd, IDC_WORDS, L"");
    SetDlgItemTextW(s_hwnd, IDC_TITLE, L"");
    return TRUE;
}

static void Send()
{
    TEXTBUF body = { 0 };
    char *words = FieldText(IDC_WORDS), *title = FieldText(IDC_TITLE);
    const INT room = (INT)SendDlgItemMessageW(s_hwnd, IDC_TOPIC, CB_GETCURSEL, 0, 0);
    const char *const blank = " \t\r\n";

    if (!words || !title || !words[strspn(words, blank)] || (!s_Topic[0] && (!title[strspn(title, blank)] || room < 0)))
        Status(CStr(IDS_FILLIN), TRUE);
    else
    {
        if (s_Topic[0])
        {
            Buf_Str(&body, "{\"data\":{\"type\":\"posts\",\"attributes\":{\"content\":");
            Buf_Json(&body, words);
            Buf_Str(&body, "},\"relationships\":{\"discussion\":{\"data\":{\"type\":\"discussions\",\"id\":");
            Buf_Json(&body, s_Topic);
            Buf_Str(&body, "}}}}}");
        }
        else
        {
            Buf_Str(&body, "{\"data\":{\"type\":\"discussions\",\"attributes\":{\"title\":");
            Buf_Json(&body, title);
            Buf_Str(&body, ",\"content\":");
            Buf_Json(&body, words);
            Buf_Str(&body, "},\"relationships\":{\"tags\":{\"data\":[{\"type\":\"tags\",\"id\":");
            Buf_Json(&body, s_Rooms[room]);
            Buf_Str(&body, "}]}}}}");
        }
        if (body.Failed)
            free(body.Data);
        else
            Ask(ASK_SEND, "POST", s_Topic[0] ? "/api/posts" : "/api/discussions", body.Data);
    }
    free(words);
    free(title);
}

static void SignBody(TEXTBUF *body, const char *name, const char *password)
{
    Buf_Str(body, "{\"remember\":true,\"identification\":");
    Buf_Json(body, name);
    Buf_Str(body, ",\"password\":");
    Buf_Json(body, password);
    Buf_Str(body, "}");
}

static void Sign(BOOL join)
{
    TEXTBUF body = { 0 };
    char *name = FieldText(IDC_NAME), *password = FieldText(IDC_PASSWORD), *mail = FieldText(IDC_MAIL);
    WCHAR wide[64];

    GetDlgItemTextW(s_hwnd, IDC_NAME, wide, _countof(wide));
    if (!name || !password || !mail || !*name || !*password || (join && !*mail))
        Status(CStr(IDS_FILLIN), TRUE);
    else if (join && !IsDlgButtonChecked(s_hwnd, IDC_ADULT))
        Status(CStr(IDS_ADULTFIRST), TRUE);
    else
    {
        if (join)
        {
            Buf_Str(&body, "{\"data\":{\"type\":\"users\",\"attributes\":{\"username\":");
            Buf_Json(&body, name);
            Buf_Str(&body, ",\"email\":");
            Buf_Json(&body, mail);
            Buf_Str(&body, ",\"password\":");
            Buf_Json(&body, password);
            Buf_Str(&body, "}}}");
            Buf_Add(&body, "", 1);
        }
        SignBody(&body, name, password);
        if (body.Failed)
            free(body.Data);
        else
            Ask(join ? ASK_JOIN : ASK_SIGNIN, "POST", "/api/token", body.Data, wide);
    }
    Forget(name);
    Forget(password);
    free(mail);
}

static void SignOut()
{
    s_Token[0] = 0;
    s_Name[0] = 0;
    SaveAccount();
}

static void SignedIn(const char *key, LPCWSTR name)
{
    StringCbCopyA(s_Token, sizeof(s_Token), key);
    StringCchCopyW(s_Name, _countof(s_Name), name);
    SaveAccount();
    SetDlgItemTextW(s_hwnd, IDC_PASSWORD, L"");
}

/* What went wrong, in words. The forum's own words if it is about a field. */
static void Explain(const JOB *job)
{
    WCHAR text[400];
    const INT status = job->Answer.Status;
    const char *code = Js_Text(job->Answer.Answer, "errors.0.code");
    UINT id = IDS_TROUBLE;

    if (status == NET_OFFLINE)
        id = IDS_OFFLINE;
    else if (status == 422)
    {
        Wide(Js_Text(job->Answer.Answer, "errors.0.detail"), text, _countof(text));
        if (text[0])
        {
            Status(text, TRUE);
            return;
        }
    }
    else if (status == 429)
        id = IDS_SLOWDOWN;
    else if (status == 401 && job->What == ASK_SIGNIN)
        id = IDS_WRONGPASSWORD;
    else if (status == 401 || (status == 400 && !strcmp(code, "csrf_token_mismatch")))
    {
        /* the key has run out, or the account was closed. What was typed stays. */
        SignOut();
        SetAccountText();
        id = IDS_SIGNINAGAIN;
    }
    else if (status == 403)
        id = IDS_NOTALLOWED;
    Status(CStr(id), TRUE);
}

static void OnAnswer(JOB *job)
{
    const JS *answer = job->Answer.Answer;
    const INT status = job->Answer.Status;
    const BOOL good = status >= 200 && status < 300;

    if (job->Turn != s_Turn[KindOf(job->What)])
        return;
    if (KindOf(job->What))
        SetBusy(FALSE);

    switch (job->What)
    {
        case ASK_LIST:
        case ASK_MORE:
            if (!good || !answer)
            {
                if (job->What == ASK_LIST && !s_cTopics && s_View == AT_LIST)
                {
                    Show(AT_CLOSED);
                    Status(status == NET_OFFLINE ? CStr(IDS_OFFLINE) : L"", TRUE);
                }
                else
                    Explain(job);
                return;
            }
            if (job->What == ASK_LIST)
            {
                s_cTopics = 0;
                SendDlgItemMessageW(s_hwnd, IDC_LIST, LB_RESETCONTENT, 0, 0);
            }
            AddTopics(answer);
            Status(s_cTopics ? L"" : (LPCWSTR)CStr(s_Find[0] ? IDS_NOTFOUND : IDS_NOTHING));
            return;

        case ASK_READ:
        case ASK_READMORE:
            if (!good || !answer)
            {
                Explain(job);
                return;
            }
            AddPosts(answer);
            ShowPage(job->What == ASK_READMORE);
            SetDlgItemTextW(s_hwnd, IDC_REPLY, CStr(s_MorePosts ? IDS_MORE : IDS_REPLY));
            if (s_View == AT_READ)
                ShowWindow(GetDlgItem(s_hwnd, IDC_REPLY), s_Locked && !s_MorePosts ? SW_HIDE : SW_SHOW);
            Arrange();
            Status(L"");
            return;

        case ASK_TOPICS:
        {
            const JS *tag = Js_At(answer, "data");
            INT count = 0;
            if (!good || !answer)
            {
                Explain(job);
                return;
            }
            SendDlgItemMessageW(s_hwnd, IDC_TOPIC, CB_RESETCONTENT, 0, 0);
            for (tag = tag ? tag->First : NULL; tag && count < (INT)_countof(s_Rooms); tag = tag->Next)
            {
                WCHAR name[80];
                const JS *may = Js_At(tag, "attributes.canStartDiscussion"), *hidden = Js_At(tag, "attributes.isHidden");
                if (!may || may->Kind != JS_TRUE || (hidden && hidden->Kind == JS_TRUE) ||
                    FAILED(StringCbCopyA(s_Rooms[count], sizeof(s_Rooms[0]), Js_Text(tag, "id"))))
                    continue;
                Wide(Js_Text(tag, "attributes.name"), name, _countof(name));
                SendDlgItemMessageW(s_hwnd, IDC_TOPIC, CB_ADDSTRING, 0, (LPARAM)name);
                count++;
            }
            if (count)
            {
                SendDlgItemMessageW(s_hwnd, IDC_TOPIC, CB_SETCURSEL, 0, 0);
                Status(L"");
            }
            else
                Status(CStr(IDS_NOTALLOWED), TRUE);
            return;
        }

        case ASK_SIGNIN:
            if (!good || !*Js_Text(answer, "token"))
            {
                Explain(job);
                return;
            }
            SignedIn(Js_Text(answer, "token"), job->Name);
            break;

        case ASK_JOIN:
            if (status != 201 || !job->Key[0])
            {
                Explain(job);
                return;
            }
            SignedIn(job->Key, job->Name);
            break;

        case ASK_FORGOT:
            /* whether there is such an account is nobody's business */
            if (good || status == 404)
                Status(CStr(IDS_MAILSENT));
            else
                Explain(job);
            return;

        case ASK_SEND:
        {
            const JS *approved = Js_At(answer, "data.attributes.isApproved");
            const BOOL waiting = approved && approved->Kind == JS_FALSE;
            if (!good)
            {
                Explain(job);
                return;
            }
            SetDlgItemTextW(s_hwnd, IDC_WORDS, L"");
            SetDlgItemTextW(s_hwnd, IDC_TITLE, L"");
            if (s_View != AT_WRITE)
                return;
            if (!s_Topic[0])
            {
                WCHAR title[220];
                char id[16];
                Wide(Js_Text(answer, "data.attributes.title"), title, _countof(title));
                if (FAILED(StringCbCopyA(id, sizeof(id), Js_Text(answer, "data.id"))) || strspn(id, "0123456789") != strlen(id) || !*id)
                {
                    Show(AT_LIST);
                    GetList(FALSE);
                }
                else
                    Open(id, title);
            }
            else
            {
                WCHAR title[220];
                char id[16];
                StringCchCopyW(title, _countof(title), s_TopicTitle);
                StringCbCopyA(id, sizeof(id), s_Topic);
                Open(id, title);
            }
            if (waiting)
                MessageBoxW(s_hwnd, CStr(IDS_WAITING), CStr(IDS_TITLE), MB_OK | MB_ICONINFORMATION);
            return;
        }
    }

    /* signed in: on with what the person wanted to do */
    if (s_View == AT_SIGNIN || s_View == AT_JOIN)
    {
        GoBack();
        if (job->What == ASK_JOIN)
            MessageBoxW(s_hwnd, CStr(IDS_JOINED, s_Name), CStr(IDS_TITLE), MB_OK | MB_ICONINFORMATION);
        else if (s_WantWrite)
            StartWriting();
        else if (s_View == AT_LIST)
            Status(L"");
    }
    else
        SetAccountText();
}

/***** the window *****/

static void Go(LPCWSTR url)
{
    ShellExecuteW(s_hwnd, L"open", url, NULL, NULL, SW_SHOWNORMAL);
}

static void Search()
{
    WCHAR find[200];
    GetDlgItemTextW(s_hwnd, IDC_FIND, find, _countof(find));
    if (lstrcmpW(find, s_Find))
    {
        StringCchCopyW(s_Find, _countof(s_Find), find);
        GetList(FALSE);
    }
}

static void Leave()
{
    switch (s_View)
    {
        case AT_READ:
            if (s_Rules.On)
            {
                s_Rules.On = FALSE;
                StringCbCopyA(s_Topic, sizeof(s_Topic), s_Rules.Topic);
                StringCchCopyW(s_TopicTitle, _countof(s_TopicTitle), s_Rules.Title);
                ++s_Turn[0];
                Show(AT_JOIN);
                Status(L"");
                break;
            }
            s_Topic[0] = 0;
            Show(AT_LIST);
            GetList(FALSE);
            break;
        case AT_WRITE:
            if (s_Busy || !MayLeave())
                break;
            Show(s_Topic[0] ? AT_READ : AT_LIST);
            Status(L"");
            break;
        case AT_JOIN:
            Show(AT_SIGNIN);
            Status(L"");
            break;
        case AT_SIGNIN:
            GoBack();
            if (s_View == AT_LIST)
                Status(L"");
            break;
        default:
            break;
    }
}

static void OnCommand(INT id, INT code)
{
    switch (id)
    {
        case IDC_FIND:
            if (code == EN_CHANGE)
                SetTimer(s_hwnd, 1, 600, NULL);
            break;
        case IDC_LIST:
            if (code == LBN_DBLCLK)
                OnCommand(IDOK, 0);
            break;
        case IDC_ACCOUNT:
            if (s_Token[0])
            {
                SignOut();
                SetAccountText();
                Arrange();
                Status(L"");
            }
            else
            {
                s_Before = s_View;
                s_WantWrite = FALSE;
                Show(AT_SIGNIN);
                Status(L"");
            }
            break;
        case IDC_ASK:
            s_Topic[0] = 0;
            StartWriting();
            break;
        case IDC_REPLY:
            if (s_MorePosts)
                ReadOn();
            else
                StartWriting();
            break;
        case IDC_BACK:
        case IDC_CANCEL:
        case IDCANCEL:
            Leave();
            break;
        case IDC_SEND:
            if (!s_Busy)
                Send();
            break;
        case IDC_SIGNIN:
            if (!s_Busy)
                Sign(FALSE);
            break;
        case IDC_JOIN:
            if (s_View == AT_SIGNIN)
            {
                Show(AT_JOIN);
                Status(L"");
            }
            else if (!s_Busy)
                Sign(TRUE);
            break;
        case IDC_FORGOT:
        {
            char *mail = FieldText(IDC_NAME);
            if (!mail || !strchr(mail, '@'))
                Status(CStr(IDS_MAILADDRESS), TRUE);
            else
            {
                TEXTBUF body = { 0 };
                Buf_Str(&body, "{\"email\":");
                Buf_Json(&body, mail);
                Buf_Str(&body, "}");
                if (body.Failed)
                    free(body.Data);
                else
                    Ask(ASK_FORGOT, "POST", "/api/forgot", body.Data);
            }
            free(mail);
            break;
        }
        case IDC_RULES:
            s_Rules.On = TRUE;
            StringCbCopyA(s_Rules.Topic, sizeof(s_Rules.Topic), s_Topic);
            StringCchCopyW(s_Rules.Title, _countof(s_Rules.Title), s_TopicTitle);
            Open(RULES_TOPIC, CStr(IDS_RULESHEAD));
            break;
        case IDC_AGAIN:
            Show(AT_LIST);
            GetList(FALSE);
            break;
        case IDC_CONTACT:
            Go(URL_CONTACT);
            break;
        case IDC_WEBPAGE:
            Go(URL_GITHUB);
            break;
        case IDOK:          /* Enter */
        {
            /* On a button it presses that one, the window draws them itself and Windows wouldn't know */
            const HWND on = GetFocus();
            WCHAR kind[16] = L"";
            if (on && GetClassNameW(on, kind, _countof(kind)) && !lstrcmpiW(kind, WC_BUTTONW) && GetDlgCtrlID(on) != IDC_ADULT)
            {
                OnCommand(GetDlgCtrlID(on), BN_CLICKED);
                break;
            }
            if (s_View == AT_LIST && GetFocus() == GetDlgItem(s_hwnd, IDC_LIST))
            {
                const INT i = (INT)SendDlgItemMessageW(s_hwnd, IDC_LIST, LB_GETCURSEL, 0, 0);
                if (i >= 0 && i < s_cTopics)
                    Open(s_Topics[i].Id, s_Topics[i].Title);
                else if (i >= 0 && s_More)
                    GetList(TRUE);
            }
            else if (s_View == AT_LIST)
                Search();
            else if (s_View == AT_SIGNIN)
                OnCommand(IDC_SIGNIN, 0);
            else if (s_View == AT_JOIN)
                OnCommand(IDC_JOIN, 0);
            break;
        }
    }
}

/* One click opens a question, like everywhere on the web; the arrow keys only walk */
static LRESULT CALLBACK ListProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR)
{
    if (msg == WM_LBUTTONUP)
    {
        const LRESULT result = DefSubclassProc(hwnd, msg, wParam, lParam);
        const DWORD hit = (DWORD)SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam);
        if (!HIWORD(hit) && LOWORD(hit) == (WORD)SendMessageW(hwnd, LB_GETCURSEL, 0, 0))
            PostMessageW(s_hwnd, WM_COMMAND, IDOK, 0);
        return result;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

static HWND Make(LPCWSTR kind, UINT text, INT id, DWORD style, DWORD ex = 0)
{
    HWND hwnd = CreateWindowExW(ex, kind, text ? (LPCWSTR)CStr(text) : L"", WS_CHILD | style, 0, 0, 10, 10, s_hwnd, (HMENU)(INT_PTR)id, s_hInstance, NULL);
    return hwnd;
}

static void Fonts()
{
    PawUi_Load(&s_Ui, s_hwnd);
    for (HWND child = GetWindow(s_hwnd, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        SendMessageW(child, WM_SETFONT, (WPARAM)s_Ui.Font, TRUE);
    SendDlgItemMessageW(s_hwnd, IDC_LIST, LB_SETITEMHEIGHT, 0, PawUi_Scale(&s_Ui, 50));
}

/* In the order in which Tab goes through them */
static void MakeControls()
{
    const DWORD button = WS_TABSTOP | BS_OWNERDRAW, field = WS_TABSTOP | ES_AUTOHSCROLL;

    Make(L"EDIT", 0, IDC_FIND, field);
    Make(WC_BUTTONW, IDS_ASK, IDC_ASK, button);
    SetWindowSubclass(Make(L"LISTBOX", 0, IDC_LIST, WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT),
                      ListProc, 0, 0);
    Make(WC_BUTTONW, IDS_BACK, IDC_BACK, button);
    Make(WC_BUTTONW, IDS_REPLY, IDC_REPLY, button);
    Make(RICHEDIT_CLASS20W, 0, IDC_PAGE, WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL);
    Make(L"STATIC", IDS_TOPIC, IDC_LABEL + 0, 0);
    Make(L"COMBOBOX", 0, IDC_TOPIC, WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST);
    Make(L"STATIC", IDS_QUESTION, IDC_LABEL + 1, 0);
    Make(L"EDIT", 0, IDC_TITLE, field);
    Make(L"STATIC", IDS_WORDS, IDC_LABEL + 2, 0);
    Make(L"EDIT", 0, IDC_WORDS, WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN);
    Make(WC_BUTTONW, IDS_SEND, IDC_SEND, button);
    Make(L"STATIC", IDS_NAME, IDC_LABEL + 3, 0);
    Make(L"EDIT", 0, IDC_NAME, field);
    Make(L"STATIC", IDS_MAIL, IDC_LABEL + 4, 0);
    Make(L"EDIT", 0, IDC_MAIL, field);
    Make(L"STATIC", IDS_PASSWORD, IDC_LABEL + 5, 0);
    Make(L"EDIT", 0, IDC_PASSWORD, field | ES_PASSWORD);
    Make(WC_BUTTONW, IDS_ADULT, IDC_ADULT, WS_TABSTOP | BS_AUTOCHECKBOX);
    Make(WC_BUTTONW, IDS_RULES, IDC_RULES, button);
    Make(WC_BUTTONW, IDS_SIGNIN, IDC_SIGNIN, button);
    Make(WC_BUTTONW, IDS_JOIN, IDC_JOIN, button);
    Make(WC_BUTTONW, IDS_CANCEL, IDC_CANCEL, button);
    Make(WC_BUTTONW, IDS_FORGOT, IDC_FORGOT, button);
    Make(WC_BUTTONW, IDS_AGAIN, IDC_AGAIN, button);
    Make(WC_BUTTONW, IDS_CONTACT, IDC_CONTACT, button);
    Make(WC_BUTTONW, IDS_WEBPAGE, IDC_WEBPAGE, button);
    Make(WC_BUTTONW, IDS_SIGNIN, IDC_ACCOUNT, button);
    Make(L"STATIC", 0, IDC_LABEL + 9, WS_VISIBLE | SS_NOPREFIX);

    SendDlgItemMessageW(s_hwnd, IDC_FIND, EM_SETCUEBANNER, TRUE, (LPARAM)(LPCWSTR)CStr(IDS_FINDHINT));
    SendDlgItemMessageW(s_hwnd, IDC_TITLE, EM_LIMITTEXT, 190, 0);
    SendDlgItemMessageW(s_hwnd, IDC_WORDS, EM_LIMITTEXT, 30000, 0);
    SendDlgItemMessageW(s_hwnd, IDC_NAME, EM_LIMITTEXT, 60, 0);
    SendDlgItemMessageW(s_hwnd, IDC_PAGE, EM_SETEVENTMASK, 0, ENM_LINK);
    SendDlgItemMessageW(s_hwnd, IDC_PAGE, EM_EXLIMITTEXT, 0, 16 * 1024 * 1024);
}

static void Paint(HDC hdc)
{
    RECT rc, line;
    WCHAR title[240];
    UINT head = IDS_TITLE, sub = IDS_SUB;

    GetClientRect(s_hwnd, &rc);
    FillRect(hdc, &rc, s_Ui.FaceBrush);
    for (UINT i = 0; i < _countof(s_Boxed); i++)
    {
        if (GetWindowLongPtrW(GetDlgItem(s_hwnd, s_Boxed[i]), GWL_STYLE) & WS_VISIBLE)
            PawUi_RoundRect(hdc, &s_Box[i], PawUi_Scale(&s_Ui, 6), s_Ui.Page, s_Ui.Page, 256, s_Ui.Line, 256);
    }
    rc.left = PawUi_Scale(&s_Ui, EDGE);
    rc.right -= PawUi_Scale(&s_Ui, EDGE);
    switch (s_View)
    {
        case AT_WRITE: head = s_Topic[0] ? IDS_HEADANSWER : IDS_HEADASK; sub = IDS_ASKHINT; break;
        case AT_SIGNIN: head = IDS_HEADSIGNIN; sub = IDS_SIGNINWHY; break;
        case AT_JOIN: head = IDS_HEADJOIN; sub = IDS_JOINHINT; break;
        case AT_CLOSED: head = IDS_CLOSED; sub = IDS_CLOSEDSUB; break;
    }
    if (s_View == AT_READ)
    {
        StringCchCopyW(title, _countof(title), s_TopicTitle);
        sub = 0;
    }
    else
        StringCchCopyW(title, _countof(title), CStr(head));
    line = rc;
    line.top = PawUi_Scale(&s_Ui, 14);
    line.bottom = PawUi_Scale(&s_Ui, 46);
    if (s_View == AT_LIST || s_View == AT_READ)
        line.right -= ButtonWidth(IDC_ACCOUNT) + PawUi_Scale(&s_Ui, 12);
    PawUi_Text(&s_Ui, hdc, s_Ui.Title, s_Ui.Text, title, &line, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (sub)
    {
        line.right = rc.right;
        line.top = PawUi_Scale(&s_Ui, 48);
        line.bottom = PawUi_Scale(&s_Ui, 68);
        PawUi_Text(&s_Ui, hdc, s_Ui.Font, s_Ui.Dim, CStr(sub), &line, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

static LRESULT OnLink(const ENLINK *link)
{
    WCHAR url[2000];
    TEXTRANGEW range;
    if (link->msg != WM_LBUTTONUP || link->chrg.cpMax - link->chrg.cpMin >= (LONG)_countof(url))
        return 0;
    range.chrg = link->chrg;
    range.lpstrText = url;
    url[0] = 0;
    SendDlgItemMessageW(s_hwnd, IDC_PAGE, EM_GETTEXTRANGE, 0, (LPARAM)&range);
    /* only web pages, never programs or files, and only after a look at where it goes */
    if (!_wcsnicmp(url, L"https://", 8) || !_wcsnicmp(url, L"http://", 7))
    {
        WCHAR shown[300];
        StringCchCopyW(shown, _countof(shown), url);
        if (MessageBoxW(s_hwnd, CStr(IDS_LINK, shown), CStr(IDS_TITLE), MB_OKCANCEL | MB_ICONQUESTION) == IDOK)
            Go(url);
    }
    return 1;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
        case WM_CREATE:
            s_hwnd = hwnd;
            PawUi_Load(&s_Ui, hwnd);
            MakeControls();
            Fonts();
            return 0;

        case WM_THEMECHANGED:
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            Fonts();
            ShowPage(TRUE);
            Arrange();
            break;

        case WM_SIZE:
            if (s_View >= 0 && wParam != SIZE_MINIMIZED)
                Arrange();
            return 0;

        case WM_GETMINMAXINFO:
            if (s_Ui.Dpi)
            {
                ((MINMAXINFO *)lParam)->ptMinTrackSize.x = PawUi_Scale(&s_Ui, 560);
                ((MINMAXINFO *)lParam)->ptMinTrackSize.y = PawUi_Scale(&s_Ui, 440);
            }
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            Paint(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        {
            HBRUSH brush = PawUi_CtlColor(&s_Ui, (HDC)wParam);
            if (GetDlgCtrlID((HWND)lParam) == IDC_LABEL + 9)
                SetTextColor((HDC)wParam, s_StatusBad ? s_Ui.Text : s_Ui.Dim);
            return (LRESULT)brush;
        }

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            SetTextColor((HDC)wParam, s_Ui.Text);
            SetBkColor((HDC)wParam, s_Ui.Page);
            return (LRESULT)s_Ui.PageBrush;

        case WM_MEASUREITEM:
            ((MEASUREITEMSTRUCT *)lParam)->itemHeight = PawUi_Scale(&s_Ui, 50);
            return TRUE;

        case WM_DRAWITEM:
        {
            const DRAWITEMSTRUCT *item = (const DRAWITEMSTRUCT *)lParam;
            const UINT id = item->CtlID;
            if (id == IDC_LIST)
                DrawTopic(item);
            else
                PawUi_DrawItemButton(&s_Ui, item, id == IDC_ASK || id == IDC_REPLY || id == IDC_SEND || id == IDC_SIGNIN || id == IDC_AGAIN ||
                                                  (id == IDC_JOIN && s_View == AT_JOIN) ? PAWUI_DO : PAWUI_PLAIN);
            return TRUE;
        }

        case WM_TIMER:
            KillTimer(hwnd, 1);
            if (s_View == AT_LIST)
                Search();
            return 0;

        case WM_COMMAND:
            OnCommand(LOWORD(wParam), HIWORD(wParam));
            return 0;

        case WM_NOTIFY:
            if (((NMHDR *)lParam)->code == EN_LINK)
                return OnLink((const ENLINK *)lParam);
            break;

        case WM_ANSWER:
        {
            JOB *job = (JOB *)lParam;
            OnAnswer(job);
            SecureZeroMemory(job->Key, sizeof(job->Key));
            Js_Free(job->Answer.Answer);
            free(job->Body);
            free(job);
            return 0;
        }

        case WM_QUERYENDSESSION:
            return MayLeave();

        case WM_CLOSE:
            if (MayLeave())
                DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int show)
{
    WNDCLASSEXW wc = { sizeof(wc), 0, WndProc, 0, 0, hInstance };
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES };
    PAWUI ui = { 0 };
    HWND other;
    RECT rc, work;
    MSG msg;

    s_hInstance = hInstance;
    if ((other = FindWindowW(L"PawForum", NULL)))
    {
        ShowWindow(other, SW_SHOWNORMAL);
        SetForegroundWindow(other);
        return 0;
    }
    InitCommonControlsEx(&icc);
    LoadLibraryW(L"riched20.dll");
    LoadAccount();

    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_FORUM));
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"PawForum";
    RegisterClassExW(&wc);

    PawUi_Load(&ui, NULL);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    SetRect(&rc, 0, 0, PawUi_Scale(&ui, CX_WINDOW), PawUi_Scale(&ui, CY_WINDOW));
    PawUi_Free(&ui);
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    OffsetRect(&rc, -rc.left, -rc.top);
    rc.right = min(rc.right, work.right - work.left);
    rc.bottom = min(rc.bottom, work.bottom - work.top);
    CreateWindowExW(0, L"PawForum", CStr(IDS_TITLE), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                    work.left + (work.right - work.left - rc.right) / 2, work.top + (work.bottom - work.top - rc.bottom) / 2,
                    rc.right, rc.bottom, NULL, NULL, hInstance, NULL);
    if (!s_hwnd)
        return 1;
    Show(AT_LIST);
    ShowWindow(s_hwnd, show);
    UpdateWindow(s_hwnd);
    GetList(FALSE);

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        /* In the big box Tab goes on to the next button, like everywhere else */
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && msg.hwnd == GetDlgItem(s_hwnd, IDC_WORDS) && GetKeyState(VK_CONTROL) >= 0)
        {
            SetFocus(GetNextDlgTabItem(s_hwnd, msg.hwnd, GetKeyState(VK_SHIFT) < 0));
            continue;
        }
        if (!IsDialogMessageW(s_hwnd, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}
