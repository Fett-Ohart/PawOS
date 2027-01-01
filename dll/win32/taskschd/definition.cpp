/*
 * PROJECT:     PawOS Task Scheduler for programs (taskschd.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A task's description: about it, its settings, as whom it runs
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(taskschd);

class CRegistrationInfo : public CObject<IRegistrationInfo>
{
public:
    CRegistrationInfo(PTASKNODE Root) : CObject(Root, L"RegistrationInfo") { }

    TEXT_PROP(Description, L"Description")
    TEXT_PROP(Author, L"Author")
    TEXT_PROP(Version, L"Version")
    TEXT_PROP(Date, L"Date")
    TEXT_PROP(Documentation, L"Documentation")
    TEXT_PROP(URI, L"URI")
    TEXT_PROP(Source, L"Source")
    XML_PROP

    STDMETHOD(get_SecurityDescriptor)(VARIANT *Out)
    {
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        V_VT(Out) = VT_EMPTY;
        hr = GetText(L"SecurityDescriptor", &V_BSTR(Out));
        if (SUCCEEDED(hr) && V_BSTR(Out))
            V_VT(Out) = VT_BSTR;
        return hr;
    }
    STDMETHOD(put_SecurityDescriptor)(VARIANT In)
    {
        if (V_VT(&In) == VT_EMPTY || V_VT(&In) == VT_NULL)
            return PutText(L"SecurityDescriptor", NULL);
        return V_VT(&In) == VT_BSTR ? PutText(L"SecurityDescriptor", V_BSTR(&In)) : E_INVALIDARG;
    }
};

class CIdleSettings : public CObject<IIdleSettings>
{
public:
    CIdleSettings(PTASKNODE Root) : CObject(Root, L"Settings/IdleSettings") { }

    STDMETHOD(get_IdleDuration)(BSTR *Out) { return GetText(L"Duration", Out, L"PT10M"); }
    STDMETHOD(put_IdleDuration)(BSTR In) { return PutText(L"Duration", In); }
    STDMETHOD(get_WaitTimeout)(BSTR *Out) { return GetText(L"WaitTimeout", Out, L"PT1H"); }
    STDMETHOD(put_WaitTimeout)(BSTR In) { return PutText(L"WaitTimeout", In); }
    FLAG_PROP(StopOnIdleEnd, L"StopOnIdleEnd", TRUE)
    FLAG_PROP(RestartOnIdle, L"RestartOnIdle", FALSE)
};

class CNetworkSettings : public CObject<INetworkSettings>
{
public:
    CNetworkSettings(PTASKNODE Root) : CObject(Root, L"Settings/NetworkSettings") { }

    TEXT_PROP(Name, L"Name")
    TEXT_PROP(Id, L"Id")
};

static const WORDS g_Policies[] =
{
    { TASK_INSTANCES_PARALLEL, L"Parallel" },
    { TASK_INSTANCES_QUEUE, L"Queue" },
    { TASK_INSTANCES_IGNORE_NEW, L"IgnoreNew" },
    { TASK_INSTANCES_STOP_EXISTING, L"StopExisting" },
    { 0, NULL }
};

/* The version of the whole task says how old a Windows may read it */
static const WORDS g_Versions[] =
{
    { TASK_COMPATIBILITY_AT, L"1.0" },
    { TASK_COMPATIBILITY_V1, L"1.1" },
    { TASK_COMPATIBILITY_V2, L"1.2" },
    { TASK_COMPATIBILITY_V2_1, L"1.3" },
    { TASK_COMPATIBILITY_V2_2, L"1.4" },
    { TASK_COMPATIBILITY_V2_3, L"1.5" },
    { TASK_COMPATIBILITY_V2_4, L"1.6" },
    { 0, NULL }
};

class CTaskSettings : public CObject<ITaskSettings>
{
public:
    CTaskSettings(PTASKNODE Root) : CObject(Root, L"Settings") { }

    FLAG_PROP(AllowDemandStart, L"AllowStartOnDemand", TRUE)
    TEXT_PROP(RestartInterval, L"RestartOnFailure/Interval")
    WORD_PROP(MultipleInstances, TASK_INSTANCES_POLICY, L"MultipleInstancesPolicy", g_Policies,
              TASK_INSTANCES_IGNORE_NEW)
    FLAG_PROP(StopIfGoingOnBatteries, L"StopIfGoingOnBatteries", TRUE)
    FLAG_PROP(DisallowStartIfOnBatteries, L"DisallowStartIfOnBatteries", TRUE)
    FLAG_PROP(AllowHardTerminate, L"AllowHardTerminate", TRUE)
    FLAG_PROP(StartWhenAvailable, L"StartWhenAvailable", FALSE)
    FLAG_PROP(RunOnlyIfNetworkAvailable, L"RunOnlyIfNetworkAvailable", FALSE)
    FLAG_PROP(Enabled, L"Enabled", TRUE)
    TEXT_PROP(DeleteExpiredTaskAfter, L"DeleteExpiredTaskAfter")
    FLAG_PROP(Hidden, L"Hidden", FALSE)
    FLAG_PROP(RunOnlyIfIdle, L"RunOnlyIfIdle", FALSE)
    FLAG_PROP(WakeToRun, L"WakeToRun", FALSE)
    PART_PROP(IdleSettings, IIdleSettings, new CIdleSettings(m_Node))
    PART_PROP(NetworkSettings, INetworkSettings, new CNetworkSettings(m_Node))
    XML_PROP

    STDMETHOD(get_ExecutionTimeLimit)(BSTR *Out) { return GetText(L"ExecutionTimeLimit", Out, L"PT72H"); }
    STDMETHOD(put_ExecutionTimeLimit)(BSTR In) { return PutText(L"ExecutionTimeLimit", In); }

    STDMETHOD(get_RestartCount)(INT *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = TaskNode_GetInt(m_Node, L"Settings/RestartOnFailure/Count", 0);
        return S_OK;
    }
    STDMETHOD(put_RestartCount)(INT In)
    {
        /* Without either of the two, the whole piece has no meaning */
        if (!In)
            return PutText(L"RestartOnFailure/Count", NULL);
        return PutNumber(L"RestartOnFailure/Count", In, 0, 999);
    }
    STDMETHOD(get_Priority)(INT *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = TaskNode_GetInt(m_Node, L"Settings/Priority", 7);
        return S_OK;
    }
    STDMETHOD(put_Priority)(INT In) { return PutNumber(L"Priority", In, 0, 10); }

    STDMETHOD(get_Compatibility)(TASK_COMPATIBILITY *Out)
    {
        PCWSTR Version = TaskNode_GetAttr(m_Node, L"version");
        const WORDS *Word;

        if (!Out)
            return E_POINTER;
        *Out = TASK_COMPATIBILITY_V2;
        for (Word = g_Versions; Version && Word->Text; ++Word)
        {
            if (!wcscmp(Version, Word->Text))
                *Out = (TASK_COMPATIBILITY)Word->Value;
        }
        return S_OK;
    }
    STDMETHOD(put_Compatibility)(TASK_COMPATIBILITY In)
    {
        const WORDS *Word;

        for (Word = g_Versions; Word->Text; ++Word)
        {
            if (Word->Value == (LONG)In)
                return TaskNode_SetAttr(m_Node, L"version", Word->Text) ? S_OK : E_OUTOFMEMORY;
        }
        return E_INVALIDARG;
    }
};

static const WORDS g_LogonTypes[] =
{
    { TASK_LOGON_NONE, L"" },
    { TASK_LOGON_PASSWORD, L"Password" },
    { TASK_LOGON_S4U, L"S4U" },
    { TASK_LOGON_INTERACTIVE_TOKEN, L"InteractiveToken" },
    { TASK_LOGON_INTERACTIVE_TOKEN_OR_PASSWORD, L"InteractiveTokenOrPassword" },
    /* These two follow from the user or group and aren't written down */
    { TASK_LOGON_GROUP, L"" },
    { TASK_LOGON_SERVICE_ACCOUNT, L"" },
    { 0, NULL }
};

static const WORDS g_RunLevels[] =
{
    { TASK_RUNLEVEL_LUA, L"LeastPrivilege" },
    { TASK_RUNLEVEL_HIGHEST, L"HighestAvailable" },
    { 0, NULL }
};

class CPrincipal : public CObject<IPrincipal>
{
public:
    CPrincipal(PTASKNODE Root) : CObject(Root, L"Principals/Principal") { }

    STDMETHOD(get_Id)(BSTR *Out) { return GetAttr(L"id", Out); }
    STDMETHOD(put_Id)(BSTR In) { return PutAttr(L"id", In); }
    TEXT_PROP(DisplayName, L"DisplayName")
    TEXT_PROP(UserId, L"UserId")
    TEXT_PROP(GroupId, L"GroupId")
    WORD_PROP(RunLevel, TASK_RUNLEVEL_TYPE, L"RunLevel", g_RunLevels, TASK_RUNLEVEL_LUA)

    STDMETHOD(get_LogonType)(TASK_LOGON_TYPE *Out)
    {
        PCWSTR User;
        LONG Value;

        if (!Out)
            return E_POINTER;
        GetWord(L"LogonType", g_LogonTypes, &Value, TASK_LOGON_NONE);
        if (Value == TASK_LOGON_NONE)
        {
            User = TaskNode_Get(m_Node, L"Principals/Principal/UserId");
            if (TaskNode_Get(m_Node, L"Principals/Principal/GroupId"))
                Value = TASK_LOGON_GROUP;
            else if (User && (!wcscmp(User, L"S-1-5-18") || !wcscmp(User, L"S-1-5-19") || !wcscmp(User, L"S-1-5-20")))
                Value = TASK_LOGON_SERVICE_ACCOUNT;
        }
        *Out = (TASK_LOGON_TYPE)Value;
        return S_OK;
    }
    STDMETHOD(put_LogonType)(TASK_LOGON_TYPE In) { return PutWord(L"LogonType", g_LogonTypes, In); }
};

class CDefinition : public CObject<ITaskDefinition>
{
public:
    CDefinition(PTASKNODE Root) : CObject(Root), m_Triggers(NULL) { }
    ~CDefinition()
    {
        if (m_Triggers)
            m_Triggers->Release();
    }

    PART_PROP(RegistrationInfo, IRegistrationInfo, new CRegistrationInfo(m_Node))
    PART_PROP(Settings, ITaskSettings, new CTaskSettings(m_Node))
    PART_PROP(Principal, IPrincipal, new CPrincipal(m_Node))
    TEXT_PROP(Data, L"Data")

    /* Programs may compare the pointer, so it is always the same one */
    STDMETHOD(get_Triggers)(ITriggerCollection **Out)
    {
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (!m_Triggers)
        {
            hr = CreateTriggers(m_Node, &m_Triggers);
            if (FAILED(hr))
                return hr;
        }
        *Out = m_Triggers;
        m_Triggers->AddRef();
        return S_OK;
    }
    STDMETHOD(put_Triggers)(ITriggerCollection *In) { return PutPart(L"Triggers", In); }
    STDMETHOD(get_Actions)(IActionCollection **Out) { return Out ? CreateActions(m_Node, Out) : E_POINTER; }
    STDMETHOD(put_Actions)(IActionCollection *In) { return PutPart(L"Actions", In); }

    STDMETHOD(get_XmlText)(BSTR *Out) { return GetXml(Out); }
    STDMETHOD(put_XmlText)(BSTR In)
    {
        PTASKNODE Root;
        HRESULT hr;

        if (!In)
            return E_INVALIDARG;
        hr = TaskXml_Parse(In, &Root, NULL, NULL);
        if (FAILED(hr))
            return hr;
        hr = TaskXml_Check(Root);
        if (FAILED(hr))
        {
            TaskNode_Release(Root);
            return hr;
        }
        TaskNode_Release(m_Node);
        m_Node = Root;
        if (m_Triggers)
            m_Triggers->Release();
        m_Triggers = NULL;
        return S_OK;
    }

private:
    HRESULT PutPart(PCWSTR Name, IUnknown *In)
    {
        CPart Part(m_Node, Name);

        return Part.CopyFrom(In);
    }

    ITriggerCollection *m_Triggers;
};

HRESULT
CreateDefinition(PTASKNODE Root, ITaskDefinition **Out)
{
    if (!Root)
        return E_OUTOFMEMORY;
    return GiveOut<ITaskDefinition>(new CDefinition(Root), Out);
}
