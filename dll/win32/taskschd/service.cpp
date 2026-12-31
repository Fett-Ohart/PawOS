/*
 * PROJECT:     PawOS Task Scheduler for programs (taskschd.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The service, its folders, and the tasks in them
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(taskschd);

#define MAX_TASK_PATH 260

/* UTC to what Visual Basic calls a date */
static HRESULT
DateOut(ULONGLONG Utc, DATE *Out)
{
    SYSTEMTIME Time;

    *Out = 0;
    if (!Utc)
        return S_OK;
    TaskTime_ToSystem(TaskTime_FromUtc(Utc), &Time);
    return SystemTimeToVariantTime(&Time, Out) ? S_OK : E_FAIL;
}

/* A text a program may leave out. The result belongs to Holder. */
static HRESULT
TextFrom(const VARIANT *In, VARIANT *Holder, PCWSTR *Out)
{
    HRESULT hr;

    *Out = NULL;
    VariantInit(Holder);
    if (V_VT(In) == VT_EMPTY || V_VT(In) == VT_NULL || V_VT(In) == VT_ERROR)
        return S_OK;
    hr = VariantCopyInd(Holder, (VARIANT *)In);
    if (SUCCEEDED(hr) && V_VT(Holder) != VT_NULL && V_VT(Holder) != VT_EMPTY)
    {
        hr = VariantChangeType(Holder, Holder, 0, VT_BSTR);
        if (SUCCEEDED(hr))
            *Out = V_BSTR(Holder);
    }
    if (FAILED(hr))
        VariantClear(Holder);
    return SUCCEEDED(hr) ? S_OK : E_INVALIDARG;
}

/* A name in a folder, with or without a "\" in front */
static HRESULT
JoinPath(PCWSTR Folder, PCWSTR Name, WCHAR (&Path)[MAX_TASK_PATH])
{
    if (!wcscmp(Folder, L"\\"))
        Folder = L"";
    if (Name && wcschr(Name, L'/'))
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    if (!Name || !*Name || (!*Folder && !wcscmp(Name, L"\\")))
        return StringCchCopyW(Path, _countof(Path), *Folder ? Folder : L"\\");
    if (FAILED(StringCchPrintfW(Path, _countof(Path), *Name == L'\\' ? L"%s%s" : L"%s\\%s", Folder, Name)))
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    return S_OK;
}

static PCWSTR
NameOf(PCWSTR Path)
{
    PCWSTR Slash = wcsrchr(Path, L'\\');

    return Slash && Slash[1] ? Slash + 1 : Path;
}

/* Lists as the service gave them. They don't change any more. ****************/

template<class ICollection, class IItem>
class CList : public CObject<ICollection>
{
public:
    CList(ULONG Room) : m_Count(0)
    {
        m_Room = Room;
        m_Items = (IItem **)TaskMem_Alloc((Room + 1) * sizeof(*m_Items));
    }
    ~CList()
    {
        while (m_Count)
            m_Items[--m_Count]->Release();
        TaskMem_Free(m_Items);
    }
    /* Takes over the reference */
    void Add(IItem *Item)
    {
        if (Item && m_Items && m_Count < m_Room)
            m_Items[m_Count++] = Item;
        else if (Item)
            Item->Release();
    }

    STDMETHOD(get_Count)(LONG *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = m_Count;
        return S_OK;
    }
    /* A number, from 1, or a name */
    STDMETHOD(get_Item)(VARIANT Index, IItem **Out)
    {
        VARIANT Number;
        ULONG i;
        BSTR Name;
        BOOL Same;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        VariantInit(&Number);
        if (V_VT(&Index) == VT_BSTR)
        {
            for (i = 0; i < m_Count; ++i)
            {
                if (FAILED(m_Items[i]->get_Name(&Name)))
                    continue;
                Same = V_BSTR(&Index) && !_wcsicmp(Name, V_BSTR(&Index));
                SysFreeString(Name);
                if (Same)
                    break;
            }
        }
        else
        {
            if (FAILED(VariantChangeType(&Number, &Index, 0, VT_I4)))
                return E_INVALIDARG;
            i = V_I4(&Number) - 1;
        }
        if (i >= m_Count)
            return E_INVALIDARG;
        *Out = m_Items[i];
        m_Items[i]->AddRef();
        return S_OK;
    }
    STDMETHOD(get__NewEnum)(IUnknown **Out)
    {
        IDispatch **Items;
        ULONG i;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        Items = (IDispatch **)TaskMem_Alloc((m_Count + 1) * sizeof(*Items));
        if (!Items)
            return E_OUTOFMEMORY;
        for (i = 0; i < m_Count; ++i)
        {
            Items[i] = m_Items[i];
            Items[i]->AddRef();
        }
        return CreateEnum(Items, m_Count, Out);
    }

private:
    IItem **m_Items;
    ULONG m_Count, m_Room;
};

typedef CList<IRunningTaskCollection, IRunningTask> CRunningTasks;
typedef CList<IRegisteredTaskCollection, IRegisteredTask> CRegisteredTasks;
typedef CList<ITaskFolderCollection, ITaskFolder> CFolders;

/* A run of a task ************************************************************/

class CRunningTask : public CObject<IRunningTask>
{
public:
    CRunningTask(PCWSTR Path, const GUID *Id, DWORD Pid, PCWSTR Action) : m_Id(*Id), m_Pid(Pid), m_State(TASK_STATE_RUNNING)
    {
        StringCchCopyW(m_Path, _countof(m_Path), Path);
        m_Action = TaskMem_Dup(Action ? Action : L"");
    }
    ~CRunningTask() { TaskMem_Free(m_Action); }

    STDMETHOD(get_Name)(BSTR *Out) { return TextOut(NameOf(m_Path), Out); }
    STDMETHOD(get_Path)(BSTR *Out) { return TextOut(m_Path, Out); }
    STDMETHOD(get_InstanceGuid)(BSTR *Out)
    {
        WCHAR Text[40];

        StringFromGUID2(m_Id, Text, _countof(Text));
        return TextOut(Text, Out);
    }
    STDMETHOD(get_State)(TASK_STATE *Out)
    {
        if (!Out)
            return E_POINTER;
        Refresh();
        *Out = m_State;
        return S_OK;
    }
    STDMETHOD(get_CurrentAction)(BSTR *Out) { return TextOut(m_Action, Out); }
    STDMETHOD(get_EnginePID)(DWORD *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = m_Pid;
        return m_Pid ? S_OK : SCHED_E_TASK_NOT_RUNNING;
    }
    STDMETHOD(Stop)() { return TaskCall_Stop(NULL, &m_Id); }
    STDMETHOD(Refresh)()
    {
        DWORD Count, i;
        TS_RUN *Runs;
        HRESULT hr = TaskCall_EnumRuns(m_Path, TRUE, &Count, &Runs);

        if (FAILED(hr))
            return hr;
        m_State = TASK_STATE_READY;
        m_Pid = 0;
        for (i = 0; i < Count; ++i)
        {
            if (!IsEqualGUID(Runs[i].Id, m_Id))
                continue;
            m_State = TASK_STATE_RUNNING;
            m_Pid = Runs[i].Pid;
            if (wcscmp(m_Action, Runs[i].Action))
            {
                TaskMem_Free(m_Action);
                m_Action = TaskMem_Dup(Runs[i].Action);
            }
        }
        TaskCall_FreeRuns(Count, Runs);
        return m_State == TASK_STATE_RUNNING ? S_OK : SCHED_E_TASK_NOT_RUNNING;
    }

private:
    WCHAR m_Path[MAX_TASK_PATH];
    GUID m_Id;
    DWORD m_Pid;
    TASK_STATE m_State;
    PWSTR m_Action;
};

/* Of one task, or all */
static HRESULT
ListRuns(PCWSTR Path, BOOL Hidden, IRunningTaskCollection **Out)
{
    CRunningTasks *List;
    DWORD Count, i;
    TS_RUN *Runs;
    HRESULT hr;

    if (!Out)
        return E_POINTER;
    *Out = NULL;
    hr = TaskCall_EnumRuns(Path, Hidden, &Count, &Runs);
    if (FAILED(hr))
        return hr;
    List = new CRunningTasks(Count);
    for (i = 0; List && i < Count; ++i)
        List->Add(new CRunningTask(Runs[i].Path, &Runs[i].Id, Runs[i].Pid, Runs[i].Action));
    TaskCall_FreeRuns(Count, Runs);
    return GiveOut<IRunningTaskCollection>(List, Out);
}

/* A task the service has *****************************************************/

class CRegisteredTask : public CObject<IRegisteredTask>
{
public:
    CRegisteredTask(PCWSTR Path) { StringCchCopyW(m_Path, _countof(m_Path), Path); }

    STDMETHOD(get_Name)(BSTR *Out) { return TextOut(NameOf(m_Path), Out); }
    STDMETHOD(get_Path)(BSTR *Out) { return TextOut(m_Path, Out); }
    STDMETHOD(get_State)(TASK_STATE *Out)
    {
        TS_INFO Info;
        HRESULT hr = GetInfo(Out, &Info);

        if (SUCCEEDED(hr))
            *Out = (TASK_STATE)Info.State;
        return hr;
    }
    STDMETHOD(get_Enabled)(VARIANT_BOOL *Out)
    {
        TS_INFO Info;
        HRESULT hr = GetInfo(Out, &Info);

        if (SUCCEEDED(hr))
            *Out = Info.Enabled ? VARIANT_TRUE : VARIANT_FALSE;
        return hr;
    }
    STDMETHOD(put_Enabled)(VARIANT_BOOL In) { return TaskCall_Enable(m_Path, In != VARIANT_FALSE); }
    STDMETHOD(get_LastRunTime)(DATE *Out)
    {
        TS_INFO Info;
        HRESULT hr = GetInfo(Out, &Info);

        if (SUCCEEDED(hr))
            hr = DateOut(Info.LastRun, Out);
        return hr == S_OK && !Info.LastRun ? SCHED_S_TASK_HAS_NOT_RUN : hr;
    }
    STDMETHOD(get_LastTaskResult)(LONG *Out)
    {
        TS_INFO Info;
        HRESULT hr = GetInfo(Out, &Info);

        if (SUCCEEDED(hr))
            *Out = Info.LastRun ? Info.LastResult : SCHED_S_TASK_HAS_NOT_RUN;
        return hr;
    }
    STDMETHOD(get_NumberOfMissedRuns)(LONG *Out)
    {
        TS_INFO Info;
        HRESULT hr = GetInfo(Out, &Info);

        if (SUCCEEDED(hr))
            *Out = Info.Missed;
        return hr;
    }
    STDMETHOD(get_NextRunTime)(DATE *Out)
    {
        TS_INFO Info;
        HRESULT hr = GetInfo(Out, &Info);

        return SUCCEEDED(hr) ? DateOut(Info.NextRun, Out) : hr;
    }
    STDMETHOD(get_Definition)(ITaskDefinition **Out)
    {
        PTASKNODE Root;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        hr = Load(&Root);
        if (FAILED(hr))
            return hr;
        hr = CreateDefinition(Root, Out);
        TaskNode_Release(Root);
        return hr;
    }
    STDMETHOD(get_Xml)(BSTR *Out)
    {
        PWSTR Text;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        hr = TaskCall_GetXml(m_Path, &Text);
        if (FAILED(hr))
            return hr;
        hr = TextOut(Text, Out);
        TaskCall_Free(Text);
        return hr;
    }
    STDMETHOD(Run)(VARIANT Params, IRunningTask **Out) { return RunEx(Params, 0, 0, NULL, Out); }
    STDMETHOD(RunEx)(VARIANT Params, LONG Flags, LONG Session, BSTR User, IRunningTask **Out)
    {
        PCWSTR Argument = NULL;
        VARIANT Holder;
        TS_RUN *Runs;
        DWORD Count, i, Pid = 0;
        GUID Id;
        LONG First;
        HRESULT hr = S_OK;

        TRACE("%s flags %lx session %ld user %s\n", debugstr_w(m_Path), Flags, Session, debugstr_w(User));
        if (Out)
            *Out = NULL;
        VariantInit(&Holder);
        if (V_VT(&Params) == (VT_ARRAY | VT_BSTR))
        {
            /* $(Arg0). The others have no place in the calls to the service yet. */
            V_VT(&Holder) = VT_BSTR;
            if (V_ARRAY(&Params) && SUCCEEDED(SafeArrayGetLBound(V_ARRAY(&Params), 1, &First)))
                SafeArrayGetElement(V_ARRAY(&Params), &First, &V_BSTR(&Holder));
            Argument = V_BSTR(&Holder);
        }
        else
        {
            hr = TextFrom(&Params, &Holder, &Argument);
        }
        if (SUCCEEDED(hr))
            hr = TaskCall_Run(m_Path, Argument, Flags & TASK_RUN_IGNORE_CONSTRAINTS ? TS_RUN_IGNORE_CONSTRAINTS : 0, &Id);
        VariantClear(&Holder);
        if (hr != S_OK || !Out)
            return hr;
        if (SUCCEEDED(TaskCall_EnumRuns(m_Path, TRUE, &Count, &Runs)))
        {
            for (i = 0; i < Count; ++i)
            {
                if (IsEqualGUID(Runs[i].Id, Id))
                    Pid = Runs[i].Pid;
            }
            TaskCall_FreeRuns(Count, Runs);
        }
        return GiveOut<IRunningTask>(new CRunningTask(m_Path, &Id, Pid, NULL), Out);
    }
    STDMETHOD(GetInstances)(LONG, IRunningTaskCollection **Out) { return ListRuns(m_Path, TRUE, Out); }
    STDMETHOD(Stop)(LONG) { return TaskCall_Stop(m_Path, NULL); }

    STDMETHOD(GetRunTimes)(const LPSYSTEMTIME Start, const LPSYSTEMTIME End, DWORD *Count, LPSYSTEMTIME *Out)
    {
        TASKTIME Time, Last;
        LPSYSTEMTIME Times;
        PTASKNODE Root;
        DWORD Room, i;
        HRESULT hr;

        if (!Count || !Out)
            return E_POINTER;
        *Out = NULL;
        Room = *Count && *Count < 1000 ? *Count : 1000;
        *Count = 0;
        Time = Start ? TaskTime_FromSystem(Start) : TaskTime_Now();
        Last = End ? TaskTime_FromSystem(End) : ~(TASKTIME)0;
        hr = Load(&Root);
        if (FAILED(hr))
            return hr;
        Times = (LPSYSTEMTIME)CoTaskMemAlloc(Room * sizeof(*Times));
        if (Times && Time)
            --Time;     /* a run right at the start counts */
        for (i = 0; Times && i < Room; ++i)
        {
            Time = Task_Next(Root, Time);
            if (Time == TASK_NEVER || Time > Last)
                break;
            TaskTime_ToSystem(Time, &Times[i]);
        }
        TaskNode_Release(Root);
        if (!Times)
            return E_OUTOFMEMORY;
        if (!i)
        {
            CoTaskMemFree(Times);
            return S_FALSE;
        }
        *Count = i;
        *Out = Times;
        return S_OK;
    }

    /* Rights aren't kept for each task: it belongs to whoever set it up, and to the administrators */
    STDMETHOD(GetSecurityDescriptor)(LONG, BSTR *Out)
    {
        WCHAR Text[512];
        TS_INFO Info;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        hr = TaskCall_GetInfo(m_Path, &Info);
        if (FAILED(hr))
            return hr;
        StringCchPrintfW(Text, _countof(Text), L"O:%sG:BAD:(A;;FA;;;BA)(A;;FA;;;SY)(A;;FA;;;%s)", Info.Owner, Info.Owner);
        TaskCall_Free(Info.Owner);
        return TextOut(Text, Out);
    }
    STDMETHOD(SetSecurityDescriptor)(BSTR Text, LONG Flags)
    {
        /* Stricter than asked, and setups that call this must go on */
        FIXME("%s %s %lx: not kept\n", debugstr_w(m_Path), debugstr_w(Text), Flags);
        return Text ? S_OK : E_INVALIDARG;
    }

private:
    HRESULT GetInfo(void *Out, TS_INFO *Info)
    {
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        hr = TaskCall_GetInfo(m_Path, Info);
        if (SUCCEEDED(hr))
            TaskCall_Free(Info->Owner);
        return hr;
    }
    HRESULT Load(PTASKNODE *Root)
    {
        PWSTR Text;
        HRESULT hr = TaskCall_GetXml(m_Path, &Text);

        if (FAILED(hr))
            return hr;
        hr = TaskXml_Parse(Text, Root, NULL, NULL);
        TaskCall_Free(Text);
        return hr;
    }

    WCHAR m_Path[MAX_TASK_PATH];
};

/* A folder of tasks **********************************************************/

class CFolder : public CObject<ITaskFolder>
{
public:
    CFolder(PCWSTR Path, BOOL Bare = FALSE) : m_Bare(Bare)
    {
        StringCchCopyW(m_Path, _countof(m_Path), Path);
    }

    STDMETHOD(get_Name)(BSTR *Out) { return TextOut(NameOf(m_Path), Out); }
    /* Windows leaves out the first backslash when whoever opened the folder did */
    STDMETHOD(get_Path)(BSTR *Out) { return TextOut(m_Bare && m_Path[1] ? m_Path + 1 : m_Path, Out); }

    static HRESULT Open(PCWSTR Parent, PCWSTR Name, BOOL Bare, ITaskFolder **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        TS_NAME *Names;
        DWORD Count;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        hr = JoinPath(Parent, Name, Path);
        if (SUCCEEDED(hr))
            hr = TaskCall_Enum(Path, FALSE, TRUE, &Count, &Names);
        if (FAILED(hr))
            return hr;
        TaskCall_FreeNames(Count, Names);
        return GiveOut<ITaskFolder>(new CFolder(Path, Bare), Out);
    }
    STDMETHOD(GetFolder)(BSTR Name, ITaskFolder **Out) 
    {
        if (!Name)
        {
            if (Out)
                *Out = NULL;
            return E_INVALIDARG;
        }
        return Open(m_Path, Name, m_Path[1] ? m_Bare : *Name && *Name != L'\\', Out);
    }

    STDMETHOD(GetFolders)(LONG Flags, ITaskFolderCollection **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        CFolders *List;
        TS_NAME *Names;
        DWORD Count, i;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (Flags)
            return E_INVALIDARG;
        hr = TaskCall_Enum(m_Path, TRUE, TRUE, &Count, &Names);
        if (FAILED(hr))
            return hr;
        List = new CFolders(Count);
        for (i = 0; List && i < Count; ++i)
        {
            if (SUCCEEDED(JoinPath(m_Path, Names[i].Name, Path)))
                List->Add(new CFolder(Path));
        }
        TaskCall_FreeNames(Count, Names);
        return GiveOut<ITaskFolderCollection>(List, Out);
    }
    STDMETHOD(CreateFolder)(BSTR Name, VARIANT, ITaskFolder **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        HRESULT hr;

        if (Out)
            *Out = NULL;
        if (!Name || !*Name || !wcscmp(Name, L"\\"))
            return E_INVALIDARG;
        hr = JoinPath(m_Path, Name, Path);
        if (SUCCEEDED(hr))
            hr = TaskCall_CreateFolder(Path);
        if (FAILED(hr) || !Out)
            return hr;
        return GiveOut<ITaskFolder>(new CFolder(Path), Out);
    }
    STDMETHOD(DeleteFolder)(BSTR Name, LONG) { return Delete(Name, TRUE); }
    STDMETHOD(DeleteTask)(BSTR Name, LONG) { return Delete(Name, FALSE); }

    STDMETHOD(GetTask)(BSTR Name, IRegisteredTask **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        TS_INFO Info;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!Name)
            return E_INVALIDARG;
        hr = JoinPath(m_Path, Name, Path);
        if (SUCCEEDED(hr))
            hr = TaskCall_GetInfo(Path, &Info);
        if (FAILED(hr))
            return hr;
        TaskCall_Free(Info.Owner);
        return GiveOut<IRegisteredTask>(new CRegisteredTask(Path), Out);
    }
    STDMETHOD(GetTasks)(LONG Flags, IRegisteredTaskCollection **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        CRegisteredTasks *List;
        TS_NAME *Names;
        DWORD Count, i;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        hr = TaskCall_Enum(m_Path, FALSE, (Flags & TASK_ENUM_HIDDEN) != 0, &Count, &Names);
        if (FAILED(hr))
            return hr;
        List = new CRegisteredTasks(Count);
        for (i = 0; List && i < Count; ++i)
        {
            if (SUCCEEDED(JoinPath(m_Path, Names[i].Name, Path)))
                List->Add(new CRegisteredTask(Path));
        }
        TaskCall_FreeNames(Count, Names);
        return GiveOut<IRegisteredTaskCollection>(List, Out);
    }

    STDMETHOD(RegisterTask)(BSTR Name, BSTR Xml, LONG Flags, VARIANT User, VARIANT Password,
                            TASK_LOGON_TYPE LogonType, VARIANT, IRegisteredTask **Out)
    {
        WCHAR Path[MAX_TASK_PATH];
        VARIANT UserHolder, PasswordHolder;
        PCWSTR UserText, PasswordText;
        PWSTR Actual;
        HRESULT hr;

        if (Out)
            *Out = NULL;
        if (!Xml)
            return HRESULT_FROM_WIN32(RPC_X_NULL_REF_POINTER);
        if (Name && *Name)
        {
            hr = JoinPath(m_Path, Name, Path);
            if (FAILED(hr))
                return hr;
        }
        else if (wcscmp(m_Path, L"\\"))
        {
            return E_INVALIDARG;
        }
        else
        {
            *Path = 0;      /* the service makes up a name */
        }
        hr = TextFrom(&User, &UserHolder, &UserText);
        if (FAILED(hr))
            return hr;
        hr = TextFrom(&Password, &PasswordHolder, &PasswordText);
        if (SUCCEEDED(hr))
        {
            hr = TaskCall_Register(*Path ? Path : NULL, Xml, Flags, LogonType, UserText, PasswordText, &Actual,
                                   NULL, NULL);
            if (V_VT(&PasswordHolder) == VT_BSTR && V_BSTR(&PasswordHolder))
                SecureZeroMemory(V_BSTR(&PasswordHolder), SysStringByteLen(V_BSTR(&PasswordHolder)));
            VariantClear(&PasswordHolder);
        }
        VariantClear(&UserHolder);
        if (FAILED(hr))
            return hr;
        if (Out && !(Flags & TASK_VALIDATE_ONLY) && Actual)
            hr = GiveOut<IRegisteredTask>(new CRegisteredTask(Actual), Out);
        TaskCall_Free(Actual);
        return hr;
    }
    STDMETHOD(RegisterTaskDefinition)(BSTR Name, ITaskDefinition *Definition, LONG Flags, VARIANT User,
                                      VARIANT Password, TASK_LOGON_TYPE LogonType, VARIANT Sddl,
                                      IRegisteredTask **Out)
    {
        BSTR Xml;
        HRESULT hr;

        if (Out)
            *Out = NULL;
        if (!Definition)
            return HRESULT_FROM_WIN32(RPC_X_NULL_REF_POINTER);
        hr = Definition->get_XmlText(&Xml);
        if (FAILED(hr))
            return hr;
        hr = RegisterTask(Name, Xml, Flags, User, Password, LogonType, Sddl, Out);
        SysFreeString(Xml);
        return hr;
    }
    STDMETHOD(GetSecurityDescriptor)(LONG, BSTR *Out)
    {
        return TextOut(L"O:BAG:SYD:(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)(A;OICI;0x1301bf;;;AU)", Out);
    }
    STDMETHOD(SetSecurityDescriptor)(BSTR Text, LONG Flags)
    {
        FIXME("%s %s %lx: not kept\n", debugstr_w(m_Path), debugstr_w(Text), Flags);
        return Text ? S_OK : E_INVALIDARG;
    }

private:
    HRESULT Delete(PCWSTR Name, BOOL Folder)
    {
        WCHAR Path[MAX_TASK_PATH];
        HRESULT hr;

        if (!Name || !*Name)
            return Folder ? E_INVALIDARG : HRESULT_FROM_WIN32(ERROR_DIR_NOT_EMPTY);
        hr = JoinPath(m_Path, Name, Path);
        return SUCCEEDED(hr) ? TaskCall_Delete(Path, Folder) : hr;
    }

    WCHAR m_Path[MAX_TASK_PATH];
    BOOL m_Bare;
};

/* Where programs start *******************************************************/

class CService : public CObject<ITaskService>
{
public:
    CService() : m_Connected(FALSE) { }

    STDMETHOD(GetFolder)(BSTR Path, ITaskFolder **Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return m_Connected ? CFolder::Open(L"\\", Path, Path && *Path && *Path != L'\\', Out) : E_NOT_CONNECTED;
    }
    STDMETHOD(GetRunningTasks)(LONG Flags, IRunningTaskCollection **Out)
    {
        return m_Connected ? ListRuns(NULL, (Flags & TASK_ENUM_HIDDEN) != 0, Out) : E_NOT_CONNECTED;
    }
    STDMETHOD(NewTask)(DWORD Flags, ITaskDefinition **Out)
    {
        PTASKNODE Root;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (Flags)
            return E_INVALIDARG;
        Root = TaskXml_New();
        hr = CreateDefinition(Root, Out);
        TaskNode_Release(Root);
        return hr;
    }
    STDMETHOD(Connect)(VARIANT Server, VARIANT, VARIANT, VARIANT)
    {
        WCHAR Name[MAX_COMPUTERNAME_LENGTH + 1];
        DWORD Size = _countof(Name), Count;
        VARIANT Holder;
        TS_NAME *Names;
        PCWSTR Text;
        HRESULT hr = TextFrom(&Server, &Holder, &Text);

        if (FAILED(hr))
            return hr;
        /* Tasks on other PCs aren't supported */
        if (Text && *Text && GetComputerNameW(Name, &Size))
        {
            if (Text[0] == L'\\' && Text[1] == L'\\')
                Text += 2;
            if (_wcsicmp(Text, Name) && _wcsicmp(Text, L"localhost") && wcscmp(Text, L".") && wcscmp(Text, L"127.0.0.1"))
                hr = HRESULT_FROM_WIN32(ERROR_BAD_NETPATH);
        }
        VariantClear(&Holder);
        if (FAILED(hr))
            return hr;
        hr = TaskCall_Enum(L"\\", TRUE, TRUE, &Count, &Names);
        if (FAILED(hr))
            return hr;
        TaskCall_FreeNames(Count, Names);
        m_Connected = TRUE;
        return S_OK;
    }
    STDMETHOD(get_Connected)(VARIANT_BOOL *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = m_Connected ? VARIANT_TRUE : VARIANT_FALSE;
        return S_OK;
    }
    STDMETHOD(get_TargetServer)(BSTR *Out)
    {
        WCHAR Name[MAX_COMPUTERNAME_LENGTH + 1];
        DWORD Size = _countof(Name);

        if (!Out)
            return E_POINTER;
        if (!m_Connected)
            return E_NOT_CONNECTED;
        return GetComputerNameW(Name, &Size) ? TextOut(Name, Out) : HRESULT_FROM_WIN32(GetLastError());
    }
    STDMETHOD(get_ConnectedUser)(BSTR *Out)
    {
        WCHAR Name[256];
        DWORD Size = _countof(Name);

        if (!Out)
            return E_POINTER;
        if (!m_Connected)
            return E_NOT_CONNECTED;
        return GetUserNameW(Name, &Size) ? TextOut(Name, Out) : HRESULT_FROM_WIN32(GetLastError());
    }
    STDMETHOD(get_ConnectedDomain)(BSTR *Out)
    {
        WCHAR Name[256];

        if (!Out)
            return E_POINTER;
        if (!m_Connected)
            return E_NOT_CONNECTED;
        if (GetEnvironmentVariableW(L"USERDOMAIN", Name, _countof(Name)) - 1 < _countof(Name) - 1)
            return TextOut(Name, Out);
        return get_TargetServer(Out);
    }
    STDMETHOD(get_HighestVersion)(DWORD *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = MAKELONG(4, 1);
        return S_OK;
    }

private:
    BOOL m_Connected;
};

HRESULT
CreateService(REFIID riid, void **Out)
{
    CService *Service = new CService();
    HRESULT hr;

    if (!Service)
        return E_OUTOFMEMORY;
    hr = Service->QueryInterface(riid, Out);
    Service->Release();
    return hr;
}
