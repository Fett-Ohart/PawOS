/*
 * PROJECT:     PawOS task service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tasks and folders on file
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * The registry has the last word, in a key that only the system and administrators can open. The files in
 * system32\Tasks are copies for people and programs that look for them there, as in newer Windows.
 */

#include "precomp.h"

#include <ntsecapi.h>

WINE_DEFAULT_DEBUG_CHANNEL(schedsvc);

static const WCHAR g_Key[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule";
static const WCHAR g_Tree[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Schedule\\TaskCache\\Tree";

LIST_ENTRY g_Tasks;

static LONG
OpenTree(PCWSTR Path, BOOL Create, HKEY *Key)
{
    SECURITY_ATTRIBUTES Security = { sizeof(Security) };
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    WCHAR Name[_countof(g_Tree) + MAX_TASK_PATH + 1];
    LONG Error;

    StringCchCopyW(Name, _countof(Name), g_Tree);
    if (Path[0] && Path[1])
        StringCchCatW(Name, _countof(Name), Path);
    if (!Create)
        return RegOpenKeyExW(HKEY_LOCAL_MACHINE, Name, 0, KEY_ALL_ACCESS, Key);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)",
                                                              SDDL_REVISION_1, &Descriptor, NULL))
    {
        return GetLastError();
    }
    Security.lpSecurityDescriptor = Descriptor;
    Error = RegCreateKeyExW(HKEY_LOCAL_MACHINE, Name, 0, NULL, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS,
                            &Security, Key, NULL);
    LocalFree(Descriptor);
    return Error;
}

/* \Name or \Folder\Name, with nothing in it that a file name can't have */
BOOL
IsGoodPath(PCWSTR Path)
{
    PCWSTR Part, Pos;

    if (*Path != L'\\' || wcslen(Path) > MAX_TASK_PATH)
        return FALSE;
    for (Part = Path + 1; ; Part = Pos + 1)
    {
        for (Pos = Part; *Pos && *Pos != L'\\'; ++Pos)
        {
            if (*Pos < L' ' || wcschr(L"/:*?\"<>|", *Pos))
                return FALSE;
        }
        if (Pos == Part || Pos[-1] == L'.' || Pos[-1] == L' ' || *Part == L' ')
            return FALSE;
        if (!*Pos)
            return TRUE;
    }
}

PTASK
FindTask(PCWSTR Path)
{
    PLIST_ENTRY Entry;
    PTASK Task;

    for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Entry->Flink)
    {
        Task = CONTAINING_RECORD(Entry, TASK, Entry);
        if (!_wcsicmp(Task->Path, Path))
            return Task;
    }
    return NULL;
}

static void
FilePath(PCWSTR Path, PWSTR Buffer, ULONG Size)
{
    GetSystemDirectoryW(Buffer, Size);
    StringCchCatW(Buffer, Size, L"\\Tasks");
    StringCchCatW(Buffer, Size, Path);
}

/* The copy. It may fail, nothing depends on it. */
static void
WriteCopy(PCWSTR Path, PCWSTR Xml)
{
    static const WCHAR Bom = 0xFEFF;
    WCHAR Name[MAX_PATH + MAX_TASK_PATH];
    PWSTR Slash;
    HANDLE File;
    DWORD Written;

    FilePath(Path, Name, _countof(Name));
    for (Slash = wcsstr(Name, L"\\Tasks\\"); Slash; Slash = wcschr(Slash + 1, L'\\'))
    {
        *Slash = 0;
        CreateDirectoryW(Name, NULL);
        *Slash = L'\\';
    }
    File = CreateFileW(Name, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    WriteFile(File, &Bom, sizeof(Bom), &Written, NULL);
    WriteFile(File, Xml, (DWORD)(wcslen(Xml) * sizeof(WCHAR)), &Written, NULL);
    CloseHandle(File);
}

static void
SetText(HKEY Key, PCWSTR Name, PCWSTR Text, LONG *Error)
{
    if (*Error == ERROR_SUCCESS)
        *Error = RegSetValueExW(Key, Name, 0, REG_SZ, (const BYTE *)Text, (DWORD)((wcslen(Text) + 1) * sizeof(WCHAR)));
}

static PWSTR
GetText(HKEY Key, PCWSTR Name)
{
    DWORD Size = 0, Type;
    PWSTR Text;

    if (RegQueryValueExW(Key, Name, NULL, &Type, NULL, &Size) != ERROR_SUCCESS || Type != REG_SZ)
        return NULL;
    Text = TaskMem_Alloc(Size + sizeof(WCHAR));
    if (Text && RegQueryValueExW(Key, Name, NULL, NULL, (PBYTE)Text, &Size) != ERROR_SUCCESS)
    {
        TaskMem_Free(Text);
        Text = NULL;
    }
    return Text;
}

static void
GetNumber(HKEY Key, PCWSTR Name, void *Number, DWORD Size)
{
    DWORD Got = Size;

    if (RegQueryValueExW(Key, Name, NULL, NULL, Number, &Got) != ERROR_SUCCESS || Got != Size)
        ZeroMemory(Number, Size);
}

static void
PutState(HKEY Key, PTASK Task)
{
    RegSetValueExW(Key, L"Registered", 0, REG_QWORD, (PBYTE)&Task->Registered, sizeof(Task->Registered));
    RegSetValueExW(Key, L"LastRun", 0, REG_QWORD, (PBYTE)&Task->LastRun, sizeof(Task->LastRun));
    RegSetValueExW(Key, L"LastResult", 0, REG_DWORD, (PBYTE)&Task->LastResult, sizeof(Task->LastResult));
    RegSetValueExW(Key, L"Missed", 0, REG_DWORD, (PBYTE)&Task->Missed, sizeof(Task->Missed));
}

void
SaveTaskState(PTASK Task)
{
    HKEY Key;

    if (OpenTree(Task->Path, FALSE, &Key) != ERROR_SUCCESS)
        return;
    PutState(Key, Task);
    RegCloseKey(Key);
}

HRESULT
SaveTask(PTASK Task)
{
    PWSTR Xml = TaskXml_Write(Task->Root);
    LONG Error;
    HKEY Key;

    if (!Xml)
        return E_OUTOFMEMORY;
    Error = OpenTree(Task->Path, TRUE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        PutState(Key, Task);
        SetText(Key, L"Owner", Task->Owner, &Error);
        SetText(Key, L"Xml", Xml, &Error);
        RegCloseKey(Key);
    }
    if (Error == ERROR_SUCCESS)
        WriteCopy(Task->Path, Xml);
    else
        ERR("Saving %S failed (Error %ld)\n", Task->Path, Error);
    TaskMem_Free(Xml);
    return HRESULT_FROM_WIN32(Error);
}

static void
FreeTask(PTASK Task)
{
    TaskNode_Release(Task->Root);
    TaskMem_Free(Task->Triggers);
    TaskMem_Free(Task);
}

/* New, or in place of the one with that name. Takes a reference of its own to the tree. */
HRESULT
StoreTask(PCWSTR Path, PTASKNODE Root, PCWSTR Owner, PTASK *Result)
{
    PTASK Task = FindTask(Path);
    PTASKNODE Old = NULL;
    PLIST_ENTRY Entry;
    ULONG Count = 0;
    FILETIME Now;
    HRESULT hr;

    *Result = NULL;
    if (!Task)
    {
        for (Entry = g_Tasks.Flink; Entry != &g_Tasks; Entry = Entry->Flink)
            ++Count;
        if (Count >= MAX_TASKS)
            return SCHED_E_SERVICE_TOO_BUSY;
        Task = TaskMem_Alloc(sizeof(*Task));
        if (!Task)
            return E_OUTOFMEMORY;
        StringCchCopyW(Task->Path, _countof(Task->Path), Path);
        StringCchCopyW(Task->Owner, _countof(Task->Owner), Owner);
        Task->LastResult = SCHED_S_TASK_HAS_NOT_RUN;
        InsertTailList(&g_Tasks, &Task->Entry);
    }
    else
    {
        Old = Task->Root;
    }
    Task->Root = TaskNode_AddRef(Root);
    GetSystemTimeAsFileTime(&Now);
    Task->Registered = ((ULONGLONG)Now.dwHighDateTime << 32) | Now.dwLowDateTime;
    hr = SaveTask(Task);
    if (FAILED(hr))
    {
        TaskNode_Release(Root);
        Task->Root = Old;
        if (!Old)
        {
            RemoveEntryList(&Task->Entry);
            FreeTask(Task);
        }
        return hr;
    }
    TaskNode_Release(Old);
    Task->Retries = 0;
    Task->RetryAt = Task->WaitUntil = TASK_NEVER;
    Task->Queued = FALSE;
    ResetTriggers(Task);
    *Result = Task;
    return S_OK;
}

HRESULT
DeleteTask(PTASK Task)
{
    WCHAR Name[MAX_PATH + MAX_TASK_PATH];
    PWSTR Slash;
    HKEY Key;
    LONG Error;

    /* The key of a task has no keys below it */
    StringCchCopyW(Name, _countof(Name), Task->Path);
    Slash = wcsrchr(Name, L'\\');
    *Slash = 0;
    Error = OpenTree(Name, FALSE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegDeleteKeyW(Key, Slash + 1);
        RegCloseKey(Key);
    }
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);
    FilePath(Task->Path, Name, _countof(Name));
    DeleteFileW(Name);
    ForgetTask(Task);
    RemoveEntryList(&Task->Entry);
    FreeTask(Task);
    return S_OK;
}

static void
LoadTask(HKEY Key, PCWSTR Path, PCWSTR Xml)
{
    PTASKNODE Root;
    PWSTR Owner;
    PTASK Task;

    if (FAILED(TaskXml_Parse(Xml, &Root, NULL, NULL)))
    {
        ERR("%S can't be read\n", Path);
        return;
    }
    Owner = GetText(Key, L"Owner");
    Task = TaskMem_Alloc(sizeof(*Task));
    if (!Task || !Owner || FAILED(TaskXml_Check(Root)))
    {
        TaskMem_Free(Task);
        TaskMem_Free(Owner);
        TaskNode_Release(Root);
        return;
    }
    StringCchCopyW(Task->Path, _countof(Task->Path), Path);
    StringCchCopyW(Task->Owner, _countof(Task->Owner), Owner);
    TaskMem_Free(Owner);
    Task->Root = Root;
    GetNumber(Key, L"Registered", &Task->Registered, sizeof(Task->Registered));
    GetNumber(Key, L"LastRun", &Task->LastRun, sizeof(Task->LastRun));
    GetNumber(Key, L"LastResult", &Task->LastResult, sizeof(Task->LastResult));
    GetNumber(Key, L"Missed", &Task->Missed, sizeof(Task->Missed));
    InsertTailList(&g_Tasks, &Task->Entry);
    ResetTriggers(Task);
}

static void
LoadFolder(HKEY Key, PWSTR Path, ULONG Depth)
{
    WCHAR Name[MAX_TASK_PATH + 1];
    SIZE_T Length = wcslen(Path);
    DWORD i, Size;
    PWSTR Xml;
    HKEY Child;

    for (i = 0; ; ++i)
    {
        Size = _countof(Name);
        if (RegEnumKeyExW(Key, i, Name, &Size, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        if (Length + 1 + Size > MAX_TASK_PATH || Depth > 32)
            continue;
        if (RegOpenKeyExW(Key, Name, 0, KEY_READ, &Child) != ERROR_SUCCESS)
            continue;
        Path[Length] = L'\\';
        wcscpy(Path + Length + 1, Name);
        Xml = GetText(Child, L"Xml");
        if (Xml)
            LoadTask(Child, Path, Xml);
        else
            LoadFolder(Child, Path, Depth + 1);
        TaskMem_Free(Xml);
        Path[Length] = 0;
        RegCloseKey(Child);
    }
}

HRESULT
LoadTasks(void)
{
    WCHAR Path[MAX_TASK_PATH + 1] = L"";
    LONG Error;
    HKEY Key;

    Error = OpenTree(L"\\", TRUE, &Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);
    LoadFolder(Key, Path, 0);
    RegCloseKey(Key);
    return S_OK;
}

/* Folders ********************************************************************/

BOOL
FolderExists(PCWSTR Path)
{
    HKEY Key;

    if (FindTask(Path) || OpenTree(Path, FALSE, &Key) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(Key);
    return TRUE;
}

HRESULT
CreateFolder(PCWSTR Path)
{
    WCHAR Part[MAX_TASK_PATH + 1];
    PWSTR Slash;
    LONG Error;
    HKEY Key;

    /* From the top down, so that every level gets its lock. A task can't have something inside. */
    StringCchCopyW(Part, _countof(Part), Path);
    Slash = Part;
    do
    {
        Slash = wcschr(Slash + 1, L'\\');
        if (Slash)
            *Slash = 0;
        if (FindTask(Part))
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        Error = OpenTree(Part, TRUE, &Key);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        RegCloseKey(Key);
        if (Slash)
            *Slash = L'\\';
    } while (Slash);
    return S_OK;
}

HRESULT
DeleteFolder(PCWSTR Path)
{
    WCHAR Name[MAX_PATH + MAX_TASK_PATH];
    DWORD Children;
    PWSTR Slash;
    LONG Error;
    HKEY Key;

    if (!FolderExists(Path) || !Path[1])
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    Error = OpenTree(Path, FALSE, &Key);
    if (Error != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(Error);
    Error = RegQueryInfoKeyW(Key, NULL, NULL, NULL, &Children, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    RegCloseKey(Key);
    if (Error == ERROR_SUCCESS && Children)
        return HRESULT_FROM_WIN32(ERROR_DIR_NOT_EMPTY);
    StringCchCopyW(Name, _countof(Name), Path);
    Slash = wcsrchr(Name, L'\\');
    *Slash = 0;
    Error = OpenTree(Name, FALSE, &Key);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegDeleteKeyW(Key, Slash + 1);
        RegCloseKey(Key);
    }
    if (Error == ERROR_SUCCESS)
    {
        FilePath(Path, Name, _countof(Name));
        RemoveDirectoryW(Name);
    }
    return HRESULT_FROM_WIN32(Error);
}

HRESULT
EnumFolders(PCWSTR Path, DWORD *Count, PTS_NAME *Names)
{
    WCHAR Name[MAX_TASK_PATH + 1], Full[2 * MAX_TASK_PATH + 2];
    DWORD Children = 0, i, Size;
    HKEY Key;

    *Count = 0;
    *Names = NULL;
    if (!FolderExists(Path) || OpenTree(Path, FALSE, &Key) != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    RegQueryInfoKeyW(Key, NULL, NULL, NULL, &Children, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    if (Children)
        *Names = midl_user_allocate(Children * sizeof(TS_NAME));
    for (i = 0; *Names && i < Children; ++i)
    {
        Size = _countof(Name);
        if (RegEnumKeyExW(Key, i, Name, &Size, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        StringCchPrintfW(Full, _countof(Full), L"%s\\%s", Path[1] ? Path : L"", Name);
        if (FindTask(Full))
            continue;
        (*Names)[*Count].Name = RpcDup(Name);
        if ((*Names)[*Count].Name)
            ++*Count;
    }
    RegCloseKey(Key);
    return S_OK;
}

/* A key that is gone after a restart tells a restart from the service being started again */
BOOL
IsFirstStartSinceBoot(void)
{
    WCHAR Name[_countof(g_Key) + 16];
    DWORD Disposition = REG_OPENED_EXISTING_KEY;
    HKEY Key;

    StringCchPrintfW(Name, _countof(Name), L"%s\\SinceBoot", g_Key);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, Name, 0, NULL, REG_OPTION_VOLATILE, KEY_READ, NULL, &Key,
                        &Disposition) == ERROR_SUCCESS)
    {
        RegCloseKey(Key);
    }
    return Disposition == REG_CREATED_NEW_KEY;
}

/* Passwords, for tasks that run while their user isn't there. The system keeps them with its own. */

static LSA_HANDLE
OpenSecrets(void)
{
    LSA_OBJECT_ATTRIBUTES Attributes = { sizeof(Attributes) };
    LSA_HANDLE Policy;

    if (LsaOpenPolicy(NULL, &Attributes, POLICY_CREATE_SECRET | POLICY_GET_PRIVATE_INFORMATION, &Policy) < 0)
        return NULL;
    return Policy;
}

static void
SecretName(PCWSTR Sid, PWSTR Buffer, ULONG Size, PLSA_UNICODE_STRING Name)
{
    StringCchPrintfW(Buffer, Size, L"L$PawTask_%s", Sid);
    Name->Buffer = Buffer;
    Name->Length = (USHORT)(wcslen(Buffer) * sizeof(WCHAR));
    Name->MaximumLength = Name->Length + sizeof(WCHAR);
}

HRESULT
StorePassword(PCWSTR Sid, PCWSTR Password)
{
    LSA_HANDLE Policy = OpenSecrets();
    LSA_UNICODE_STRING Name, Value;
    WCHAR Buffer[256];
    NTSTATUS Status;

    if (!Policy)
        return SCHED_E_NO_SECURITY_SERVICES;
    SecretName(Sid, Buffer, _countof(Buffer), &Name);
    Value.Buffer = (PWSTR)Password;
    Value.Length = (USHORT)(wcslen(Password) * sizeof(WCHAR));
    Value.MaximumLength = Value.Length + sizeof(WCHAR);
    Status = LsaStorePrivateData(Policy, &Name, &Value);
    LsaClose(Policy);
    return Status < 0 ? HRESULT_FROM_WIN32(LsaNtStatusToWinError(Status)) : S_OK;
}

/* Free with TaskMem_Free, after wiping it */
PWSTR
GetPassword(PCWSTR Sid)
{
    LSA_HANDLE Policy = OpenSecrets();
    PLSA_UNICODE_STRING Value = NULL;
    LSA_UNICODE_STRING Name;
    WCHAR Buffer[256];
    PWSTR Password = NULL;

    if (!Policy)
        return NULL;
    SecretName(Sid, Buffer, _countof(Buffer), &Name);
    if (LsaRetrievePrivateData(Policy, &Name, &Value) >= 0 && Value)
    {
        Password = TaskMem_Alloc(Value->Length + sizeof(WCHAR));
        if (Password)
            memcpy(Password, Value->Buffer, Value->Length);
        SecureZeroMemory(Value->Buffer, Value->Length);
        LsaFreeMemory(Value);
    }
    LsaClose(Policy);
    return Password;
}
