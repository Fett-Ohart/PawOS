/*
 * PROJECT:     PawOS Task Scheduler for programs (taskschd.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What starts a task
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(taskschd);

class CRepetition : public CObject<IRepetitionPattern>
{
public:
    CRepetition(PTASKNODE Trigger) : CObject(Trigger, L"Repetition") { }

    TEXT_PROP(Interval, L"Interval")
    TEXT_PROP(Duration, L"Duration")
    FLAG_PROP(StopAtDurationEnd, L"StopAtDurationEnd", FALSE)
};

/* The values an event trigger picks out of the event */

class CValue : public CObject<ITaskNamedValuePair>
{
public:
    CValue(PTASKNODE Node) : CObject(Node) { }

    STDMETHOD(get_Name)(BSTR *Out) { return GetAttr(L"name", Out); }
    STDMETHOD(put_Name)(BSTR In) { return PutAttr(L"name", In); }
    TEXT_PROP(Value, L"")
};

class CValues : public CNodes<ITaskNamedValueCollection, ITaskNamedValuePair>
{
public:
    CValues(PTASKNODE Trigger) : CNodes(Trigger, L"ValueQueries") { }

    HRESULT Wrap(PTASKNODE Node, ITaskNamedValuePair **Out) { return GiveOut<ITaskNamedValuePair>(new CValue(Node), Out); }

    STDMETHOD(get_Item)(VARIANT Index, ITaskNamedValuePair **Out)
    {
        LONG Number;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        hr = IndexFrom(&Index, &Number);
        return SUCCEEDED(hr) ? CNodes::get_Item(Number, Out) : hr;
    }
    STDMETHOD(Create)(BSTR Name, BSTR Value, ITaskNamedValuePair **Out)
    {
        PTASKNODE Parent = Make(), Node;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        Node = TaskNode_Create(L"Value");
        if (!Parent || !Node || !TaskNode_SetAttr(Node, L"name", Name ? Name : L"") ||
            !TaskNode_Set(Node, NULL, Value ? Value : L""))
        {
            TaskNode_Release(Node);
            return E_OUTOFMEMORY;
        }
        TaskNode_Append(Parent, Node);
        hr = Wrap(Node, Out);
        TaskNode_Release(Node);
        return hr;
    }
    STDMETHOD(Remove)(LONG Index)
    {
        VARIANT Number;

        V_VT(&Number) = VT_I4;
        V_I4(&Number) = Index;
        return CNodes::Remove(Number);
    }
};

template<class I>
class CTrigger : public CObject<I>
{
public:
    CTrigger(PTASKNODE Node, TASK_TRIGGER_TYPE2 Type) : CObject<I>(Node), m_Type(Type) { }

    BOOL Is(REFIID riid) { return IsEqualIID(riid, IID_ITrigger); }

    STDMETHOD(get_Type)(TASK_TRIGGER_TYPE2 *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = m_Type;
        return S_OK;
    }
    STDMETHOD(get_Id)(BSTR *Out) { return this->GetAttr(L"id", Out); }
    STDMETHOD(put_Id)(BSTR In) { return this->PutAttr(L"id", In); }
    STDMETHOD(get_ExecutionTimeLimit)(BSTR *Out) { return this->GetText(L"ExecutionTimeLimit", Out); }
    STDMETHOD(put_ExecutionTimeLimit)(BSTR In) { return this->PutText(L"ExecutionTimeLimit", In); }
    STDMETHOD(get_StartBoundary)(BSTR *Out) { return this->GetText(L"StartBoundary", Out); }
    STDMETHOD(put_StartBoundary)(BSTR In) { return this->PutText(L"StartBoundary", In); }
    STDMETHOD(get_EndBoundary)(BSTR *Out) { return this->GetText(L"EndBoundary", Out); }
    STDMETHOD(put_EndBoundary)(BSTR In) { return this->PutText(L"EndBoundary", In); }
    STDMETHOD(get_Enabled)(VARIANT_BOOL *Out) { return this->GetFlag(L"Enabled", Out, TRUE); }
    STDMETHOD(put_Enabled)(VARIANT_BOOL In) { return this->PutFlag(L"Enabled", In); }
    PART_PROP(Repetition, IRepetitionPattern, new CRepetition(this->m_Node))

protected:
    /* Days, weeks and months. Times that aren't valid (yet) don't matter here. */
    void Load(PTASKTRIGGER Trigger)
    {
        PTASKNODE Part, Copy, Node = TaskNode_Create(this->m_Node->Name);

        for (Part = this->m_Node->Child; Node && Part; Part = Part->Next)
        {
            if (!wcsncmp(Part->Name, L"ScheduleBy", 10) && (Copy = TaskNode_Clone(Part)))
            {
                TaskNode_Append(Node, Copy);
                TaskNode_Release(Copy);
            }
        }
        if (Node)
            TaskNode_Set(Node, L"StartBoundary", L"2000-01-01T00:00:00");
        if (!Node || FAILED(TaskTrigger_Read(Node, Trigger)))
        {
            ZeroMemory(Trigger, sizeof(*Trigger));
            Trigger->Every = 1;
            Trigger->When = m_Type == TASK_TRIGGER_DAILY ? TaskWhenDaily :
                            m_Type == TASK_TRIGGER_WEEKLY ? TaskWhenWeekly :
                            m_Type == TASK_TRIGGER_MONTHLY ? TaskWhenMonthly : TaskWhenMonthlyWeekday;
        }
        TaskNode_Release(Node);
    }
    HRESULT Store(const TASKTRIGGER *Trigger)
    {
        PTASKNODE New = TaskTrigger_Write(Trigger), Part, Old;

        for (Part = New ? New->Child : NULL; Part && wcsncmp(Part->Name, L"ScheduleBy", 10); Part = Part->Next);
        if (!Part)
        {
            TaskNode_Release(New);
            return E_OUTOFMEMORY;
        }
        Old = TaskNode_Find(this->m_Node, Part->Name);
        if (Old)
            TaskNode_Remove(Old);
        TaskNode_AddRef(Part);
        TaskNode_Remove(Part);
        TaskNode_Insert(this->m_Node, Part);
        TaskNode_Release(Part);
        TaskNode_Release(New);
        return S_OK;
    }

private:
    TASK_TRIGGER_TYPE2 m_Type;
};

/* A number or a set of bits out of TASKTRIGGER */
#define CALENDAR_PROP(Name, Type, Field, Good) \
    STDMETHOD(get_##Name)(Type *Out) \
    { \
        TASKTRIGGER Trigger; \
        if (!Out) \
            return E_POINTER; \
        Load(&Trigger); \
        *Out = (Type)Trigger.Field; \
        return S_OK; \
    } \
    STDMETHOD(put_##Name)(Type In) \
    { \
        TASKTRIGGER Trigger; \
        if (!(Good)) \
            return E_INVALIDARG; \
        Load(&Trigger); \
        Trigger.Field = In; \
        return Store(&Trigger); \
    }

/* One bit of a set that has its own function */
#define CALENDAR_BIT(Name, Field, Bit) \
    STDMETHOD(get_##Name)(VARIANT_BOOL *Out) \
    { \
        TASKTRIGGER Trigger; \
        if (!Out) \
            return E_POINTER; \
        Load(&Trigger); \
        *Out = (Trigger.Field & Bit) ? VARIANT_TRUE : VARIANT_FALSE; \
        return S_OK; \
    } \
    STDMETHOD(put_##Name)(VARIANT_BOOL In) \
    { \
        TASKTRIGGER Trigger; \
        Load(&Trigger); \
        if (In) \
            Trigger.Field |= Bit; \
        else \
            Trigger.Field &= ~Bit; \
        return Store(&Trigger); \
    }

class CTimeTrigger : public CTrigger<ITimeTrigger>
{
public:
    CTimeTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_TIME) { }

    TEXT_PROP(RandomDelay, L"RandomDelay")
};

class CDailyTrigger : public CTrigger<IDailyTrigger>
{
public:
    CDailyTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_DAILY) { }

    CALENDAR_PROP(DaysInterval, short, Every, In >= 1 && In <= 365)
    TEXT_PROP(RandomDelay, L"RandomDelay")
};

class CWeeklyTrigger : public CTrigger<IWeeklyTrigger>
{
public:
    CWeeklyTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_WEEKLY) { }

    CALENDAR_PROP(DaysOfWeek, short, Weekdays, !(In & ~0x7F))
    CALENDAR_PROP(WeeksInterval, short, Every, In >= 1 && In <= 52)
    TEXT_PROP(RandomDelay, L"RandomDelay")
};

class CMonthlyTrigger : public CTrigger<IMonthlyTrigger>
{
public:
    CMonthlyTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_MONTHLY) { }

    CALENDAR_PROP(DaysOfMonth, LONG, Days, TRUE)
    CALENDAR_PROP(MonthsOfYear, short, Months, !(In & ~TASK_ALL_MONTHS))
    CALENDAR_BIT(RunOnLastDayOfMonth, Days, TASK_DAY_LAST)
    TEXT_PROP(RandomDelay, L"RandomDelay")
};

class CMonthlyDOWTrigger : public CTrigger<IMonthlyDOWTrigger>
{
public:
    CMonthlyDOWTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_MONTHLYDOW) { }

    CALENDAR_PROP(DaysOfWeek, short, Weekdays, !(In & ~0x7F))
    CALENDAR_PROP(WeeksOfMonth, short, Weeks, !(In & ~0x1F))
    CALENDAR_PROP(MonthsOfYear, short, Months, !(In & ~TASK_ALL_MONTHS))
    CALENDAR_BIT(RunOnLastWeekOfMonth, Weeks, TASK_WEEK_LAST)
    TEXT_PROP(RandomDelay, L"RandomDelay")
};

class CIdleTrigger : public CTrigger<IIdleTrigger>
{
public:
    CIdleTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_IDLE) { }
};

class CLogonTrigger : public CTrigger<ILogonTrigger>
{
public:
    CLogonTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_LOGON) { }

    TEXT_PROP(Delay, L"Delay")
    TEXT_PROP(UserId, L"UserId")
};

class CBootTrigger : public CTrigger<IBootTrigger>
{
public:
    CBootTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_BOOT) { }

    TEXT_PROP(Delay, L"Delay")
};

class CRegistrationTrigger : public CTrigger<IRegistrationTrigger>
{
public:
    CRegistrationTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_REGISTRATION) { }

    TEXT_PROP(Delay, L"Delay")
};

static const WORDS g_SessionChanges[] =
{
    { TASK_CONSOLE_CONNECT, L"ConsoleConnect" },
    { TASK_CONSOLE_DISCONNECT, L"ConsoleDisconnect" },
    { TASK_REMOTE_CONNECT, L"RemoteConnect" },
    { TASK_REMOTE_DISCONNECT, L"RemoteDisconnect" },
    { TASK_SESSION_LOCK, L"SessionLock" },
    { TASK_SESSION_UNLOCK, L"SessionUnlock" },
    { 0, NULL }
};

class CSessionTrigger : public CTrigger<ISessionStateChangeTrigger>
{
public:
    CSessionTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_SESSION_STATE_CHANGE) { }

    TEXT_PROP(Delay, L"Delay")
    TEXT_PROP(UserId, L"UserId")
    WORD_PROP(StateChange, TASK_SESSION_STATE_CHANGE_TYPE, L"StateChange", g_SessionChanges, 0)
};

class CEventTrigger : public CTrigger<IEventTrigger>
{
public:
    CEventTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_EVENT) { }

    TEXT_PROP(Subscription, L"Subscription")
    TEXT_PROP(Delay, L"Delay")
    PART_PROP(ValueQueries, ITaskNamedValueCollection, new CValues(m_Node))
};

/* A kind PawOS doesn't know. Shows what all kinds have. */
class COtherTrigger : public CTrigger<ITrigger>
{
public:
    COtherTrigger(PTASKNODE Node) : CTrigger(Node, TASK_TRIGGER_CUSTOM_TRIGGER_01) { }
};

class CTriggers : public CNodes<ITriggerCollection, ITrigger>
{
public:
    CTriggers(PTASKNODE Root) : CNodes(Root, L"Triggers") { }

    HRESULT Wrap(PTASKNODE Node, ITrigger **Out)
    {
        PCWSTR Name = Node->Name;

        if (!wcscmp(Name, L"CalendarTrigger"))
        {
            if (TaskNode_Find(Node, L"ScheduleByWeek"))
                return GiveOut<ITrigger>(new CWeeklyTrigger(Node), Out);
            if (TaskNode_Find(Node, L"ScheduleByMonth"))
                return GiveOut<ITrigger>(new CMonthlyTrigger(Node), Out);
            if (TaskNode_Find(Node, L"ScheduleByMonthDayOfWeek"))
                return GiveOut<ITrigger>(new CMonthlyDOWTrigger(Node), Out);
            return GiveOut<ITrigger>(new CDailyTrigger(Node), Out);
        }
        if (!wcscmp(Name, L"TimeTrigger"))
            return GiveOut<ITrigger>(new CTimeTrigger(Node), Out);
        if (!wcscmp(Name, L"BootTrigger"))
            return GiveOut<ITrigger>(new CBootTrigger(Node), Out);
        if (!wcscmp(Name, L"LogonTrigger"))
            return GiveOut<ITrigger>(new CLogonTrigger(Node), Out);
        if (!wcscmp(Name, L"IdleTrigger"))
            return GiveOut<ITrigger>(new CIdleTrigger(Node), Out);
        if (!wcscmp(Name, L"RegistrationTrigger"))
            return GiveOut<ITrigger>(new CRegistrationTrigger(Node), Out);
        if (!wcscmp(Name, L"SessionStateChangeTrigger"))
            return GiveOut<ITrigger>(new CSessionTrigger(Node), Out);
        if (!wcscmp(Name, L"EventTrigger"))
            return GiveOut<ITrigger>(new CEventTrigger(Node), Out);
        return GiveOut<ITrigger>(new COtherTrigger(Node), Out);
    }

    STDMETHOD(Create)(TASK_TRIGGER_TYPE2 Type, ITrigger **Out)
    {
        static const struct
        {
            TASK_TRIGGER_TYPE2 Type;
            TASKWHEN When;
        } Kinds[] =
        {
            { TASK_TRIGGER_EVENT, TaskWhenEvent },
            { TASK_TRIGGER_TIME, TaskWhenOnce },
            { TASK_TRIGGER_DAILY, TaskWhenDaily },
            { TASK_TRIGGER_WEEKLY, TaskWhenWeekly },
            { TASK_TRIGGER_MONTHLY, TaskWhenMonthly },
            { TASK_TRIGGER_MONTHLYDOW, TaskWhenMonthlyWeekday },
            { TASK_TRIGGER_IDLE, TaskWhenIdle },
            { TASK_TRIGGER_REGISTRATION, TaskWhenRegistered },
            { TASK_TRIGGER_BOOT, TaskWhenBoot },
            { TASK_TRIGGER_LOGON, TaskWhenLogon },
            { TASK_TRIGGER_SESSION_STATE_CHANGE, TaskWhenSession },
        };
        PTASKNODE Parent, Node;
        TASKTRIGGER Trigger;
        ULONG i;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        for (i = 0; i < _countof(Kinds) && Kinds[i].Type != Type; ++i);
        if (i == _countof(Kinds))
            return E_INVALIDARG;
        ZeroMemory(&Trigger, sizeof(Trigger));
        Trigger.When = Kinds[i].When;
        Trigger.Enabled = TRUE;
        Trigger.Every = 1;
        Trigger.Months = TASK_ALL_MONTHS;
        Parent = Make();
        Node = TaskTrigger_Write(&Trigger);
        if (!Parent || !Node)
        {
            TaskNode_Release(Node);
            return E_OUTOFMEMORY;
        }
        TaskNode_Append(Parent, Node);
        hr = Wrap(Node, Out);
        TaskNode_Release(Node);
        return hr;
    }
};

HRESULT
CreateTriggers(PTASKNODE Root, ITriggerCollection **Out)
{
    return GiveOut<ITriggerCollection>(new CTriggers(Root), Out);
}
