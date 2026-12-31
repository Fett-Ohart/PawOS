/*
 * PROJECT:     PawOS scheduled tasks
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The tree of a task file: reading, changing, writing
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The service reads what any user hands it, so sizes and depth are limited, and there are no DTDs or
 * entities of one's own.
 */

#include "pawtasks_p.h"

#define MAX_DEPTH   24
#define MAX_NODES   20000

static const WCHAR g_Namespace[] = L"http://schemas.microsoft.com/windows/2004/02/mit/task";

/* The order the format asks for. A name that isn't here goes to the end. */
static const PCWSTR g_Order[] =
{
    /* Task */
    L"RegistrationInfo", L"Triggers", L"Principals", L"Settings", L"Data", L"Actions",
    /* a trigger */
    L"Repetition", L"StartBoundary", L"EndBoundary", L"ExecutionTimeLimit", L"Enabled",
    L"Subscription", L"UserId", L"LogonType", L"GroupId", L"DisplayName", L"RunLevel", L"StateChange", L"Delay",
    L"RandomDelay", L"ScheduleByDay", L"ScheduleByWeek", L"ScheduleByMonth", L"ScheduleByMonthDayOfWeek",
    /* inside a schedule */
    L"DaysInterval", L"WeeksInterval", L"DaysOfMonth", L"Weeks", L"DaysOfWeek", L"Months",
    /* a repetition, a restart */
    L"Interval", L"Duration", L"StopAtDurationEnd", L"Count",
    /* an action */
    L"Command", L"Arguments", L"WorkingDirectory", L"ClassId",
};

void *
TaskMem_Alloc(SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
}

void
TaskMem_Free(void *Memory)
{
    if (Memory)
        HeapFree(GetProcessHeap(), 0, Memory);
}

PWSTR
TaskMem_Dup(PCWSTR Text)
{
    SIZE_T Size;
    PWSTR Copy;

    if (!Text)
        return NULL;
    Size = (wcslen(Text) + 1) * sizeof(WCHAR);
    Copy = TaskMem_Alloc(Size);
    if (Copy)
        memcpy(Copy, Text, Size);
    return Copy;
}

static PTASKNODE
CreateNode(PCWSTR Name, SIZE_T Length)
{
    PTASKNODE Node = TaskMem_Alloc(FIELD_OFFSET(TASKNODE, Name[Length + 1]));

    if (Node)
    {
        Node->Ref = 1;
        memcpy(Node->Name, Name, Length * sizeof(WCHAR));
    }
    return Node;
}

PTASKNODE
TaskNode_Create(PCWSTR Name)
{
    return CreateNode(Name, wcslen(Name));
}

PTASKNODE
TaskNode_AddRef(PTASKNODE Node)
{
    if (Node)
        InterlockedIncrement(&Node->Ref);
    return Node;
}

static void
FreeAttrs(PTASKNODE Node)
{
    PTASKATTR Attr;

    while ((Attr = Node->Attr))
    {
        Node->Attr = Attr->Next;
        TaskMem_Free(Attr->Value);
        TaskMem_Free(Attr);
    }
}

void
TaskNode_Release(PTASKNODE Node)
{
    if (!Node || InterlockedDecrement(&Node->Ref))
        return;
    TaskNode_Clear(Node);
    FreeAttrs(Node);
    TaskMem_Free(Node);
}

void
TaskNode_Append(PTASKNODE Parent, PTASKNODE Node)
{
    PTASKNODE *Link = &Parent->Child;

    while (*Link)
        Link = &(*Link)->Next;
    Node->Next = NULL;
    Node->Parent = Parent;
    *Link = TaskNode_AddRef(Node);
}

static ULONG
Rank(PCWSTR Name)
{
    ULONG i;

    for (i = 0; i < _countof(g_Order); ++i)
    {
        if (!wcscmp(g_Order[i], Name))
            break;
    }
    return i;
}

void
TaskNode_Insert(PTASKNODE Parent, PTASKNODE Node)
{
    PTASKNODE *Link = &Parent->Child;
    ULONG Mine = Rank(Node->Name);

    while (*Link && Rank((*Link)->Name) <= Mine)
        Link = &(*Link)->Next;
    Node->Next = *Link;
    Node->Parent = Parent;
    *Link = TaskNode_AddRef(Node);
}

void
TaskNode_Remove(PTASKNODE Node)
{
    PTASKNODE *Link;

    if (!Node->Parent)
        return;
    for (Link = &Node->Parent->Child; *Link; Link = &(*Link)->Next)
    {
        if (*Link == Node)
        {
            *Link = Node->Next;
            Node->Next = Node->Parent = NULL;
            TaskNode_Release(Node);
            return;
        }
    }
}

void
TaskNode_Clear(PTASKNODE Node)
{
    PTASKNODE Child;

    while ((Child = Node->Child))
    {
        Node->Child = Child->Next;
        Child->Next = Child->Parent = NULL;
        TaskNode_Release(Child);
    }
    TaskMem_Free(Node->Text);
    Node->Text = NULL;
}

PTASKNODE
TaskNode_Clone(PTASKNODE Node)
{
    PTASKNODE Copy = TaskNode_Create(Node->Name), Child, ChildCopy;
    PTASKATTR Attr;

    if (!Copy)
        return NULL;
    Copy->Text = TaskMem_Dup(Node->Text);
    for (Attr = Node->Attr; Attr; Attr = Attr->Next)
        TaskNode_SetAttr(Copy, Attr->Name, Attr->Value);
    for (Child = Node->Child; Child; Child = Child->Next)
    {
        ChildCopy = TaskNode_Clone(Child);
        if (!ChildCopy)
        {
            TaskNode_Release(Copy);
            return NULL;
        }
        TaskNode_Append(Copy, ChildCopy);
        TaskNode_Release(ChildCopy);
    }
    return Copy;
}

static PTASKNODE
Walk(PTASKNODE Node, PCWSTR Path, BOOL Make)
{
    PTASKNODE Child;
    PCWSTR End;
    SIZE_T Length;

    while (Node && Path && *Path)
    {
        End = wcschr(Path, L'/');
        Length = End ? (SIZE_T)(End - Path) : wcslen(Path);
        for (Child = Node->Child; Child; Child = Child->Next)
        {
            if (!wcsncmp(Child->Name, Path, Length) && !Child->Name[Length])
                break;
        }
        if (!Child && Make)
        {
            Child = CreateNode(Path, Length);
            if (Child)
            {
                TaskNode_Insert(Node, Child);
                TaskNode_Release(Child);    /* the tree holds it now */
            }
        }
        Node = Child;
        Path = End ? End + 1 : NULL;
    }
    return Node;
}

PTASKNODE
TaskNode_Find(PTASKNODE Node, PCWSTR Path)
{
    return Walk(Node, Path, FALSE);
}

PTASKNODE
TaskNode_Make(PTASKNODE Node, PCWSTR Path)
{
    return Walk(Node, Path, TRUE);
}

PCWSTR
TaskNode_Get(PTASKNODE Node, PCWSTR Path)
{
    Node = TaskNode_Find(Node, Path);
    if (!Node)
        return NULL;
    return Node->Text ? Node->Text : L"";
}

BOOL
TaskNode_Set(PTASKNODE Node, PCWSTR Path, PCWSTR Value)
{
    PWSTR Copy;

    if (!Value)
    {
        Node = TaskNode_Find(Node, Path);
        if (Node)
            TaskNode_Remove(Node);
        return TRUE;
    }
    Copy = TaskMem_Dup(Value);
    if (!Copy)
        return FALSE;
    Node = TaskNode_Make(Node, Path);
    if (!Node)
    {
        TaskMem_Free(Copy);
        return FALSE;
    }
    TaskMem_Free(Node->Text);
    Node->Text = Copy;
    return TRUE;
}

BOOL
TaskNode_GetBool(PTASKNODE Node, PCWSTR Path, BOOL Default)
{
    PCWSTR Text = TaskNode_Get(Node, Path);

    if (!Text)
        return Default;
    if (!_wcsicmp(Text, L"true") || !wcscmp(Text, L"1"))
        return TRUE;
    if (!_wcsicmp(Text, L"false") || !wcscmp(Text, L"0"))
        return FALSE;
    return Default;
}

BOOL
TaskNode_SetBool(PTASKNODE Node, PCWSTR Path, BOOL Value)
{
    return TaskNode_Set(Node, Path, Value ? L"true" : L"false");
}

LONG
TaskNode_GetInt(PTASKNODE Node, PCWSTR Path, LONG Default)
{
    PCWSTR Text = TaskNode_Get(Node, Path);
    PWSTR End;
    LONG Value;

    if (!Text || !*Text)
        return Default;
    Value = wcstol(Text, &End, 10);
    return *End ? Default : Value;
}

BOOL
TaskNode_SetInt(PTASKNODE Node, PCWSTR Path, LONG Value)
{
    WCHAR Buffer[16];

    StringCchPrintfW(Buffer, _countof(Buffer), L"%ld", Value);
    return TaskNode_Set(Node, Path, Buffer);
}

PCWSTR
TaskNode_GetAttr(PTASKNODE Node, PCWSTR Name)
{
    PTASKATTR Attr;

    for (Attr = Node ? Node->Attr : NULL; Attr; Attr = Attr->Next)
    {
        if (!wcscmp(Attr->Name, Name))
            return Attr->Value;
    }
    return NULL;
}

BOOL
TaskNode_SetAttr(PTASKNODE Node, PCWSTR Name, PCWSTR Value)
{
    PTASKATTR *Link, Attr;
    PWSTR Copy = NULL;

    if (Value && !(Copy = TaskMem_Dup(Value)))
        return FALSE;
    for (Link = &Node->Attr; *Link; Link = &(*Link)->Next)
    {
        if (!wcscmp((*Link)->Name, Name))
            break;
    }
    Attr = *Link;
    if (!Value)
    {
        if (Attr)
        {
            *Link = Attr->Next;
            TaskMem_Free(Attr->Value);
            TaskMem_Free(Attr);
        }
        return TRUE;
    }
    if (!Attr)
    {
        Attr = TaskMem_Alloc(FIELD_OFFSET(TASKATTR, Name[wcslen(Name) + 1]));
        if (!Attr)
        {
            TaskMem_Free(Copy);
            return FALSE;
        }
        wcscpy(Attr->Name, Name);
        *Link = Attr;
    }
    TaskMem_Free(Attr->Value);
    Attr->Value = Copy;
    return TRUE;
}

/* Reading ********************************************************************/

typedef struct _READER
{
    PCWSTR Start;
    PCWSTR Pos;
    ULONG Nodes;
} READER;

static BOOL
IsSpace(WCHAR Char)
{
    return Char == L' ' || Char == L'\t' || Char == L'\r' || Char == L'\n';
}

static BOOL
IsName(WCHAR Char)
{
    return iswalnum(Char) || Char == L'_' || Char == L'-' || Char == L'.' || Char == L':' || Char >= 0x80;
}

static void
SkipSpace(READER *Reader)
{
    while (IsSpace(*Reader->Pos))
        ++Reader->Pos;
}

/* Copies text with its &amp; and so on resolved */
static PWSTR
Unescape(PCWSTR Text, SIZE_T Length)
{
    static const struct { PCWSTR Name; WCHAR Char; } Known[] =
        { { L"&lt;", L'<' }, { L"&gt;", L'>' }, { L"&amp;", L'&' }, { L"&quot;", L'"' }, { L"&apos;", L'\'' } };
    PCWSTR End = Text + Length;
    PWSTR Result = TaskMem_Alloc((Length + 1) * sizeof(WCHAR)), Out = Result, Stop;
    ULONG i, Code;

    if (!Result)
        return NULL;
    while (Text < End)
    {
        if (*Text != L'&')
        {
            if (*Text == L'\r' && Text + 1 < End && Text[1] == L'\n')
                ++Text;     /* XML turns both into one */
            *Out++ = *Text++;
            continue;
        }
        if (Text + 1 < End && Text[1] == L'#')
        {
            if (Text[2] == L'x')
                Code = wcstoul(Text + 3, &Stop, 16);
            else
                Code = wcstoul(Text + 2, &Stop, 10);
            if (*Stop != L';' || !Code || Code > 0x10FFFF)
                goto Bad;
            if (Code > 0xFFFF)
            {
                *Out++ = (WCHAR)(0xD7C0 + (Code >> 10));
                Code = 0xDC00 | (Code & 0x3FF);
            }
            *Out++ = (WCHAR)Code;
            Text = Stop + 1;
            continue;
        }
        for (i = 0; i < _countof(Known); ++i)
        {
            if (!wcsncmp(Text, Known[i].Name, wcslen(Known[i].Name)))
                break;
        }
        if (i == _countof(Known))
            goto Bad;
        *Out++ = Known[i].Char;
        Text += wcslen(Known[i].Name);
    }
    return Result;

Bad:
    TaskMem_Free(Result);
    return NULL;
}

/* Comments and <? ?>. FALSE if one doesn't end. */
static BOOL
SkipMisc(READER *Reader, BOOL *Skipped)
{
    PCWSTR End;

    *Skipped = TRUE;
    if (!wcsncmp(Reader->Pos, L"<!--", 4))
        End = wcsstr(Reader->Pos + 4, L"-->");
    else if (!wcsncmp(Reader->Pos, L"<?", 2))
        End = wcsstr(Reader->Pos + 2, L"?>");
    else
    {
        *Skipped = FALSE;
        return TRUE;
    }
    if (!End)
        return FALSE;
    Reader->Pos = End + (*End == L'-' ? 3 : 2);
    return TRUE;
}

static BOOL
AddText(PTASKNODE Node, PWSTR More)
{
    PWSTR Joined;
    SIZE_T Length;

    if (!More)
        return FALSE;
    if (!Node->Text)
    {
        Node->Text = More;
        return TRUE;
    }
    Length = wcslen(Node->Text) + wcslen(More) + 1;
    Joined = TaskMem_Alloc(Length * sizeof(WCHAR));
    if (Joined)
    {
        wcscpy(Joined, Node->Text);
        wcscat(Joined, More);
        TaskMem_Free(Node->Text);
        Node->Text = Joined;
    }
    TaskMem_Free(More);
    return Joined != NULL;
}

/* Spaces around a value, and between elements, mean nothing */
static void
Trim(PTASKNODE Node)
{
    PWSTR Start = Node->Text, End;

    if (!Start)
        return;
    while (IsSpace(*Start))
        ++Start;
    if (!*Start || Node->Child)
    {
        TaskMem_Free(Node->Text);
        Node->Text = NULL;
        return;
    }
    End = Start + wcslen(Start);
    while (IsSpace(End[-1]))
        --End;
    *End = 0;
    memmove(Node->Text, Start, (End - Start + 1) * sizeof(WCHAR));
}

static HRESULT
ReadElement(READER *Reader, ULONG Depth, PTASKNODE *Result)
{
    PTASKNODE Node, Child;
    PCWSTR Name, Start, Local;
    WCHAR AttrName[64];
    PWSTR Value;
    SIZE_T Length;
    BOOL Skipped;
    HRESULT hr = SCHED_E_MALFORMEDXML;

    *Result = NULL;
    if (Depth > MAX_DEPTH || ++Reader->Nodes > MAX_NODES)
        return SCHED_E_TOO_MANY_NODES;

    Name = ++Reader->Pos;
    while (IsName(*Reader->Pos))
        ++Reader->Pos;
    Length = Reader->Pos - Name;
    if (!Length)
        return hr;
    /* A prefix for the namespace is allowed, we don't need it */
    for (Local = Name; Local < Reader->Pos && *Local != L':'; ++Local);
    Local = Local < Reader->Pos ? Local + 1 : Name;
    Node = CreateNode(Local, Reader->Pos - Local);
    if (!Node)
        return E_OUTOFMEMORY;

    for (;;)
    {
        SkipSpace(Reader);
        if (*Reader->Pos == L'>' || *Reader->Pos == L'/')
            break;
        Start = Reader->Pos;
        while (IsName(*Reader->Pos))
            ++Reader->Pos;
        if (Reader->Pos == Start || Reader->Pos - Start >= (INT)_countof(AttrName))
            goto Fail;
        memcpy(AttrName, Start, (Reader->Pos - Start) * sizeof(WCHAR));
        AttrName[Reader->Pos - Start] = 0;
        SkipSpace(Reader);
        if (*Reader->Pos != L'=')
            goto Fail;
        ++Reader->Pos;
        SkipSpace(Reader);
        if (*Reader->Pos != L'"' && *Reader->Pos != L'\'')
            goto Fail;
        Start = Reader->Pos + 1;
        Local = wcschr(Start, *Reader->Pos);
        if (!Local)
            goto Fail;
        Value = Unescape(Start, Local - Start);
        if (!Value)
            goto Fail;
        TaskNode_SetAttr(Node, AttrName, Value);
        TaskMem_Free(Value);
        Reader->Pos = Local + 1;
    }

    if (*Reader->Pos == L'/')
    {
        if (Reader->Pos[1] != L'>')
            goto Fail;
        Reader->Pos += 2;
        *Result = Node;
        return S_OK;
    }
    ++Reader->Pos;

    for (;;)
    {
        if (!*Reader->Pos)
            goto Fail;
        if (*Reader->Pos != L'<')
        {
            Start = Reader->Pos;
            while (*Reader->Pos && *Reader->Pos != L'<')
                ++Reader->Pos;
            if (!AddText(Node, Unescape(Start, Reader->Pos - Start)))
                goto Fail;
            continue;
        }
        if (!SkipMisc(Reader, &Skipped))
            goto Fail;
        if (Skipped)
            continue;
        if (!wcsncmp(Reader->Pos, L"<![CDATA[", 9))
        {
            Start = Reader->Pos + 9;
            Local = wcsstr(Start, L"]]>");
            if (!Local)
                goto Fail;
            Value = TaskMem_Alloc((Local - Start + 1) * sizeof(WCHAR));
            if (Value)
                memcpy(Value, Start, (Local - Start) * sizeof(WCHAR));
            if (!AddText(Node, Value))
                goto Fail;
            Reader->Pos = Local + 3;
            continue;
        }
        if (Reader->Pos[1] == L'/')
        {
            Reader->Pos += 2;
            if (wcsncmp(Reader->Pos, Name, Length) || IsName(Reader->Pos[Length]))
                goto Fail;
            Reader->Pos += Length;
            SkipSpace(Reader);
            if (*Reader->Pos != L'>')
                goto Fail;
            ++Reader->Pos;
            break;
        }
        hr = ReadElement(Reader, Depth + 1, &Child);
        if (FAILED(hr))
            goto Fail;
        hr = SCHED_E_MALFORMEDXML;
        TaskNode_Append(Node, Child);
        TaskNode_Release(Child);
    }
    Trim(Node);
    *Result = Node;
    return S_OK;

Fail:
    TaskNode_Release(Node);
    return hr;
}

HRESULT
TaskXml_Parse(PCWSTR Xml, PTASKNODE *Root, DWORD *Line, DWORD *Column)
{
    READER Reader = { Xml, Xml, 0 };
    PCWSTR Pos;
    DWORD Lines = 1, Columns = 1;
    BOOL Skipped = TRUE;
    HRESULT hr = SCHED_E_MALFORMEDXML;

    *Root = NULL;
    if (*Reader.Pos == 0xFEFF)
        ++Reader.Pos;
    while (Skipped)
    {
        SkipSpace(&Reader);
        if (!SkipMisc(&Reader, &Skipped))
            goto Done;
    }
    if (*Reader.Pos != L'<')
        goto Done;
    hr = ReadElement(&Reader, 0, Root);
    if (FAILED(hr))
        goto Done;
    for (Skipped = TRUE; Skipped; )
    {
        SkipSpace(&Reader);
        if (!SkipMisc(&Reader, &Skipped))
            break;
    }
    if (*Reader.Pos)
    {
        TaskNode_Release(*Root);
        *Root = NULL;
        hr = SCHED_E_MALFORMEDXML;
    }

Done:
    for (Pos = Xml; Pos < Reader.Pos && *Pos; ++Pos)
    {
        ++Columns;
        if (*Pos == L'\n')
        {
            ++Lines;
            Columns = 1;
        }
    }
    if (Line)
        *Line = SUCCEEDED(hr) ? 0 : Lines;
    if (Column)
        *Column = SUCCEEDED(hr) ? 0 : Columns;
    return hr;
}

/* Writing ********************************************************************/

typedef struct _WRITER
{
    PWSTR Buffer;
    SIZE_T Length;
    SIZE_T Size;
    BOOL Failed;
} WRITER;

static void
Put(WRITER *Writer, PCWSTR Text, SIZE_T Length)
{
    PWSTR New;
    SIZE_T Size;

    if (Writer->Failed)
        return;
    if (Writer->Length + Length + 1 > Writer->Size)
    {
        Size = max(Writer->Size * 2, Writer->Length + Length + 1024);
        New = TaskMem_Alloc(Size * sizeof(WCHAR));
        if (!New)
        {
            Writer->Failed = TRUE;
            return;
        }
        if (Writer->Buffer)
            memcpy(New, Writer->Buffer, Writer->Length * sizeof(WCHAR));
        TaskMem_Free(Writer->Buffer);
        Writer->Buffer = New;
        Writer->Size = Size;
    }
    memcpy(Writer->Buffer + Writer->Length, Text, Length * sizeof(WCHAR));
    Writer->Length += Length;
    Writer->Buffer[Writer->Length] = 0;
}

static void
PutText(WRITER *Writer, PCWSTR Text)
{
    Put(Writer, Text, wcslen(Text));
}

static void
PutEscaped(WRITER *Writer, PCWSTR Text, BOOL Attribute)
{
    for (; *Text; ++Text)
    {
        if (*Text == L'<')
            PutText(Writer, L"&lt;");
        else if (*Text == L'>')
            PutText(Writer, L"&gt;");
        else if (*Text == L'&')
            PutText(Writer, L"&amp;");
        else if (*Text == L'"' && Attribute)
            PutText(Writer, L"&quot;");
        else if (*Text >= L' ' || *Text == L'\n' || *Text == L'\r' || *Text == L'\t')
            Put(Writer, Text, 1);
        /* other control characters can't be in XML */
    }
}

static void
Indent(WRITER *Writer, ULONG Depth)
{
    while (Depth--)
        PutText(Writer, L"  ");
}

static void
WriteNode(WRITER *Writer, PTASKNODE Node, ULONG Depth)
{
    PTASKNODE Child;
    PTASKATTR Attr;

    Indent(Writer, Depth);
    PutText(Writer, L"<");
    PutText(Writer, Node->Name);
    for (Attr = Node->Attr; Attr; Attr = Attr->Next)
    {
        PutText(Writer, L" ");
        PutText(Writer, Attr->Name);
        PutText(Writer, L"=\"");
        PutEscaped(Writer, Attr->Value, TRUE);
        PutText(Writer, L"\"");
    }
    if (!Node->Child && (!Node->Text || !*Node->Text))
    {
        PutText(Writer, L" />\r\n");
        return;
    }
    PutText(Writer, L">");
    if (Node->Child)
    {
        PutText(Writer, L"\r\n");
        for (Child = Node->Child; Child; Child = Child->Next)
            WriteNode(Writer, Child, Depth + 1);
        Indent(Writer, Depth);
    }
    else
    {
        PutEscaped(Writer, Node->Text, FALSE);
    }
    PutText(Writer, L"</");
    PutText(Writer, Node->Name);
    PutText(Writer, L">\r\n");
}

PWSTR
TaskXml_Write(PTASKNODE Root)
{
    WRITER Writer = { 0 };

    PutText(&Writer, L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>\r\n");
    WriteNode(&Writer, Root, 0);
    if (Writer.Failed)
    {
        TaskMem_Free(Writer.Buffer);
        return NULL;
    }
    return Writer.Buffer;
}

/* Tasks **********************************************************************/

PTASKNODE
TaskXml_New(void)
{
    PTASKNODE Root = TaskNode_Create(L"Task");

    if (!Root)
        return NULL;
    TaskNode_SetAttr(Root, L"version", L"1.2");
    TaskNode_SetAttr(Root, L"xmlns", g_Namespace);
    TaskNode_Make(Root, L"RegistrationInfo");
    TaskNode_Make(Root, L"Triggers");
    TaskNode_Make(Root, L"Settings");
    TaskNode_Make(Root, L"Actions");
    return Root;
}

HRESULT
TaskXml_Check(PTASKNODE Root)
{
    static const PCWSTR Bools[] =
    {
        L"Enabled", L"Hidden", L"AllowStartOnDemand", L"AllowHardTerminate", L"DisallowStartIfOnBatteries",
        L"StopIfGoingOnBatteries", L"StartWhenAvailable", L"RunOnlyIfNetworkAvailable", L"RunOnlyIfIdle", L"WakeToRun",
    };
    static const PCWSTR Spans[] =
        { L"ExecutionTimeLimit", L"DeleteExpiredTaskAfter", L"RestartOnFailure/Interval", L"IdleSettings/Duration" };
    PTASKNODE Node, Settings;
    TASKTRIGGER Trigger;
    PCWSTR Text, Namespace;
    ULONG i, Count, Seconds;
    BOOL HasEnd = FALSE;
    HRESULT hr;

    if (wcscmp(Root->Name, L"Task"))
        return SCHED_E_UNEXPECTEDNODE;
    Namespace = TaskNode_GetAttr(Root, L"xmlns");
    if (!Namespace || wcscmp(Namespace, g_Namespace))
        return SCHED_E_NAMESPACE;

    Count = 0;
    Node = TaskNode_Find(Root, L"Triggers");
    for (Node = Node ? Node->Child : NULL; Node; Node = Node->Next)
    {
        hr = TaskTrigger_Read(Node, &Trigger);
        if (FAILED(hr))
            return hr;
        if (Trigger.End != TASK_NEVER)
            HasEnd = TRUE;
        if (++Count > 48)
            return SCHED_E_TOO_MANY_NODES;
    }

    Node = TaskNode_Find(Root, L"Actions");
    if (!Node || !Node->Child)
        return SCHED_E_MISSINGNODE;
    Count = 0;
    for (Node = Node->Child; Node; Node = Node->Next)
    {
        if (!wcscmp(Node->Name, L"Exec"))
        {
            /* It may be empty: old programs save a task first and say what it starts later */
            if (!TaskNode_Find(Node, L"Command"))
                return SCHED_E_MISSINGNODE;
        }
        else if (wcscmp(Node->Name, L"ComHandler") && wcscmp(Node->Name, L"SendEmail") &&
                 wcscmp(Node->Name, L"ShowMessage"))
        {
            return SCHED_E_UNEXPECTEDNODE;
        }
        if (++Count > 32)
            return SCHED_E_TOO_MANY_NODES;
    }

    Settings = TaskNode_Find(Root, L"Settings");
    if (!Settings)
        return S_OK;
    for (i = 0; i < _countof(Bools); ++i)
    {
        /* Something that is neither yes nor no gives back whatever we ask for */
        if (TaskNode_Get(Settings, Bools[i]) &&
            TaskNode_GetBool(Settings, Bools[i], TRUE) != TaskNode_GetBool(Settings, Bools[i], FALSE))
        {
            return SCHED_E_INVALIDVALUE;
        }
    }
    for (i = 0; i < _countof(Spans); ++i)
    {
        Text = TaskNode_Get(Settings, Spans[i]);
        if (Text && !TaskSpan_Parse(Text, &Seconds))
            return SCHED_E_INVALIDVALUE;
    }
    /* A task that deletes itself needs an end to delete itself after */
    if (TaskNode_Get(Settings, L"DeleteExpiredTaskAfter") && !HasEnd)
        return SCHED_E_MISSINGNODE;
    if (TaskNode_GetInt(Settings, L"Priority", 7) < 0 || TaskNode_GetInt(Settings, L"Priority", 7) > 10)
        return SCHED_E_INVALIDVALUE;
    return S_OK;
}
