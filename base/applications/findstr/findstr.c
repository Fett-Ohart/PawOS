/*
 * PROJECT:     PawOS findstr
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Prints the lines of files that contain a string or fit a pattern
 *
 * Answers like Windows' findstr: 0 = found, 1 = not found, 2 = something was wrong. Batch files live off that.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>

#include "resource.h"
#include "match.h"

typedef struct _WHAT
{
    struct _WHAT *Next;
    int Flags;
    char Text[1];
} WHAT;

static WHAT *g_What, **g_LastWhat = &g_What;
static int g_Flags, g_ForcePattern, g_ForcePlain, g_KindKnown, g_Pattern;
static BOOL g_Not, g_Numbers, g_NamesOnly, g_Offsets, g_Deep, g_SkipBinary, g_ShowNames;
static BOOL g_Found;

static void Say(UINT Id, const char *Name)
{
    char Text[2048];

    if (LoadStringA(NULL, Id, Text, sizeof(Text)))
        fprintf(stderr, Text, Name);
}

static void AddWhat(const char *Text, size_t Length, BOOL Plain)
{
    WHAT *New;

    if (!Length)
        return;
    New = calloc(1, sizeof(WHAT) + Length);
    if (!New)
        return;
    memcpy(New->Text, Text, Length);
    if (g_ForcePattern)
        New->Flags = MATCH_PATTERN;
    else if (!g_ForcePlain && !Plain)
    {
        /* The first string decides for all of them */
        if (!g_KindKnown)
        {
            g_KindKnown = TRUE;
            g_Pattern = LooksLikePattern(New->Text);
        }
        New->Flags = g_Pattern ? MATCH_PATTERN : 0;
    }
    if (!(New->Flags & MATCH_PATTERN))
        PlainString(New->Text);
    *g_LastWhat = New;
    g_LastWhat = &New->Next;
}

/* One line of any length, without its end; NULL at the end of the file */
static char *ReadLine(FILE *File, size_t *Length, size_t *Raw)
{
    static char *Line;
    static size_t Room;
    size_t n = 0;
    int c;

    while ((c = getc(File)) != EOF)
    {
        if (n + 1 >= Room)
        {
            char *More = realloc(Line, Room ? Room * 2 : 4096);
            if (!More)
                break;
            Line = More;
            Room = Room ? Room * 2 : 4096;
        }
        Line[n++] = (char)c;
        if (c == '\n')
            break;
    }
    if (!n)
        return NULL;
    *Raw = n;
    if (Line[n - 1] == '\n')
        n--;
    if (n && Line[n - 1] == '\r')
        n--;
    *Length = n;
    return Line;
}

static void Search(FILE *File, const char *Name)
{
    size_t Length, Raw;
    ULONGLONG Offset = 0;
    ULONG Number = 0;
    char *Line;
    WHAT *What;
    BOOL Hit;

    if (g_SkipBinary)
    {
        while ((Line = ReadLine(File, &Length, &Raw)))
        {
            for (; Length; --Length, ++Line)
            {
                if ((unsigned char)*Line < ' ' && *Line != '\t' && *Line != '\b' && *Line != '\f' && *Line != 0x1B)
                    return;
            }
        }
        rewind(File);
    }
    for (; (Line = ReadLine(File, &Length, &Raw)); Offset += Raw)
    {
        Number++;
        Hit = FALSE;
        for (What = g_What; What && !Hit; What = What->Next)
            Hit = MatchLine(What->Text, Line, Length, What->Flags | g_Flags);
        if (Hit == g_Not)
            continue;
        g_Found = TRUE;
        if (g_NamesOnly)
        {
            printf("%s\n", Name);
            return;
        }
        if (g_ShowNames)
            printf("%s:", Name);
        if (g_Numbers)
            printf("%lu:", Number);
        if (g_Offsets)
            printf("%I64u:", Offset);
        fwrite(Line, 1, Length, stdout);
        putchar('\n');
    }
}

static void SearchFile(const char *Path)
{
    FILE *File = fopen(Path, "rb");

    if (!File)
    {
        Say(IDS_CANNOT_OPEN, Path);
        return;
    }
    Search(File, Path);
    fclose(File);
}

/* Mask: may have wildcards. FALSE if nothing had that name */
static BOOL SearchFiles(const char *Folder, const char *Mask)
{
    WIN32_FIND_DATAA Data;
    char Path[MAX_PATH];
    HANDLE hFind;
    BOOL Any = FALSE;

    _snprintf(Path, sizeof(Path), "%s%s", Folder, Mask);
    Path[sizeof(Path) - 1] = 0;
    hFind = FindFirstFileA(Path, &Data);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            Any = TRUE;
            _snprintf(Path, sizeof(Path), "%s%s", Folder, Data.cFileName);
            Path[sizeof(Path) - 1] = 0;
            SearchFile(Path);
        } while (FindNextFileA(hFind, &Data));
        FindClose(hFind);
    }
    if (!g_Deep)
        return Any;
    _snprintf(Path, sizeof(Path), "%s*", Folder);
    Path[sizeof(Path) - 1] = 0;
    hFind = FindFirstFileA(Path, &Data);
    if (hFind == INVALID_HANDLE_VALUE)
        return Any;
    do
    {
        if (!(Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !strcmp(Data.cFileName, ".") || !strcmp(Data.cFileName, ".."))
            continue;
        if (_snprintf(Path, sizeof(Path), "%s%s\\", Folder, Data.cFileName) < (int)sizeof(Path) - 1)
            Any |= SearchFiles(Path, Mask);
    } while (FindNextFileA(hFind, &Data));
    FindClose(hFind);
    return Any;
}

static void SearchName(const char *Name)
{
    char Folder[MAX_PATH];
    const char *Mask = Name, *p;

    for (p = Name; *p; ++p)
    {
        if (*p == '\\' || *p == '/' || *p == ':')
            Mask = p + 1;
    }
    if (Mask - Name >= MAX_PATH)
        return;
    memcpy(Folder, Name, Mask - Name);
    Folder[Mask - Name] = 0;
    if (!SearchFiles(Folder, Mask))
    {
        /* Pipes and devices have no folder entry */
        FILE *File = strpbrk(Name, "*?") ? NULL : fopen(Name, "rb");
        if (File)
        {
            Search(File, Name);
            fclose(File);
            return;
        }
        Say(IDS_CANNOT_OPEN, Name);
    }
}

/* /G: and /F: a list in a file, one entry in each line; "/" is the keyboard or pipe */
static BOOL FromFile(const char *Path, BOOL Names)
{
    FILE *File = strcmp(Path, "/") ? fopen(Path, "rb") : stdin;
    size_t Length, Raw;
    char *Line, *Copy;

    if (!File)
    {
        Say(IDS_CANNOT_OPEN, Path);
        return FALSE;
    }
    while ((Line = ReadLine(File, &Length, &Raw)))
    {
        if (!Names)
        {
            AddWhat(Line, Length, FALSE);
        }
        else if (Length && (Copy = malloc(Length + 1)))
        {
            /* The line's memory is used again while searching */
            memcpy(Copy, Line, Length);
            Copy[Length] = 0;
            SearchName(Copy);
            free(Copy);
        }
    }
    if (File != stdin)
        fclose(File);
    return TRUE;
}

static int Usage(int Code)
{
    char Text[2048];

    if (LoadStringA(NULL, IDS_USAGE, Text, sizeof(Text)))
        fputs(Text, Code ? stderr : stdout);
    return Code;
}

int main(int argc, char **argv)
{
    const char *List = NULL, *Strings = NULL, *p, *q;
    int i, Files;
    BOOL AnyString = FALSE;

    _setmode(_fileno(stdin), _O_BINARY);

    /* The kind of string has to be known before the first one is taken */
    for (Files = 1; Files < argc && (argv[Files][0] == '/' || argv[Files][0] == '-') && argv[Files][1]; ++Files)
    {
        p = argv[Files] + 1;
        if (!p[1] || p[1] != ':')
        {
            for (; *p; ++p)
            {
                switch (tolower((unsigned char)*p))
                {
                    case 'b': g_Flags |= MATCH_AT_START; break;
                    case 'e': g_Flags |= MATCH_AT_END; break;
                    case 'i': g_Flags |= MATCH_IGNORE_CASE; break;
                    case 'x': g_Flags |= MATCH_AT_START | MATCH_AT_END; break;
                    case 'l': g_ForcePlain = TRUE; break;
                    case 'r': g_ForcePattern = TRUE; break;
                    case 's': g_Deep = TRUE; break;
                    case 'v': g_Not = TRUE; break;
                    case 'n': g_Numbers = TRUE; break;
                    case 'm': g_NamesOnly = TRUE; break;
                    case 'o':
                        if (!_stricmp(p, "offline") || !_stricmp(p, "off"))
                            p += strlen(p) - 1;
                        else
                            g_Offsets = TRUE;
                        break;
                    case 'p': g_SkipBinary = TRUE; break;
                    case '?': return Usage(0);
                    default: return Usage(2);
                }
            }
        }
        else if (!strchr("cCgGfFaAqQ", *p))
        {
            return Usage(2);
        }
    }
    for (i = 1; i < Files; ++i)
    {
        p = argv[i] + 1;
        if (p[1] != ':')
            continue;
        switch (tolower((unsigned char)*p))
        {
            case 'c': AddWhat(p + 2, strlen(p + 2), TRUE); AnyString = TRUE; break;
            case 'g': if (!FromFile(p + 2, FALSE)) return 2; AnyString = TRUE; break;
            case 'f': List = p + 2; break;
        }
    }
    if (!AnyString)
    {
        if (Files >= argc)
            return Usage(2);
        Strings = argv[Files++];
        for (p = Strings; *p; p = q)
        {
            while (*p == ' ')
                p++;
            for (q = p; *q && *q != ' '; ++q)
                ;
            AddWhat(p, q - p, FALSE);
        }
    }

    g_ShowNames = g_Deep || List || argc - Files > 1 || (Files < argc && strpbrk(argv[Files], "*?"));
    if (List)
    {
        if (!FromFile(List, TRUE))
            return 2;
    }
    else if (Files >= argc)
    {
        Search(stdin, "(stdin)");
    }
    for (i = Files; i < argc; ++i)
        SearchName(argv[i]);
    fflush(stdout);
    return g_Found ? 0 : 1;
}
