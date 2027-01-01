/*
 * PROJECT:     PawOS Task Scheduler for programs (taskschd.dll)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What a task does
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(taskschd);

template<class I, TASK_ACTION_TYPE Type>
class CAction : public CObject<I>
{
public:
    CAction(PTASKNODE Node) : CObject<I>(Node) { }

    BOOL Is(REFIID riid) { return IsEqualIID(riid, IID_IAction); }

    STDMETHOD(get_Id)(BSTR *Out) { return this->GetAttr(L"id", Out); }
    STDMETHOD(put_Id)(BSTR In) { return this->PutAttr(L"id", In); }
    STDMETHOD(get_Type)(TASK_ACTION_TYPE *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = Type;
        return S_OK;
    }
};

class CExecAction : public CAction<IExecAction, TASK_ACTION_EXEC>
{
public:
    CExecAction(PTASKNODE Node) : CAction(Node) { }

    TEXT_PROP(Path, L"Command")
    TEXT_PROP(Arguments, L"Arguments")
    TEXT_PROP(WorkingDirectory, L"WorkingDirectory")
};

/* The other three are kept, but PawOS doesn't carry them out */

class CComAction : public CAction<IComHandlerAction, TASK_ACTION_COM_HANDLER>
{
public:
    CComAction(PTASKNODE Node) : CAction(Node) { }

    TEXT_PROP(ClassId, L"ClassId")
    TEXT_PROP(Data, L"Data")
};

class CEmailAction : public CAction<IEmailAction, TASK_ACTION_SEND_EMAIL>
{
public:
    CEmailAction(PTASKNODE Node) : CAction(Node) { }

    TEXT_PROP(Server, L"Server")
    TEXT_PROP(Subject, L"Subject")
    TEXT_PROP(To, L"To")
    TEXT_PROP(Cc, L"Cc")
    TEXT_PROP(Bcc, L"Bcc")
    TEXT_PROP(ReplyTo, L"ReplyTo")
    TEXT_PROP(From, L"From")
    TEXT_PROP(Body, L"Body")

    STDMETHOD(get_HeaderFields)(ITaskNamedValueCollection **Out) { FIXME("(%p)\n", Out); return E_NOTIMPL; }
    STDMETHOD(put_HeaderFields)(ITaskNamedValueCollection *In) { FIXME("(%p)\n", In); return E_NOTIMPL; }
    STDMETHOD(get_Attachments)(SAFEARRAY **Out) { FIXME("(%p)\n", Out); return E_NOTIMPL; }
    STDMETHOD(put_Attachments)(SAFEARRAY *In) { FIXME("(%p)\n", In); return E_NOTIMPL; }
};

class CMessageAction : public CAction<IShowMessageAction, TASK_ACTION_SHOW_MESSAGE>
{
public:
    CMessageAction(PTASKNODE Node) : CAction(Node) { }

    TEXT_PROP(Title, L"Title")
    TEXT_PROP(MessageBody, L"Body")
};

class CActions : public CNodes<IActionCollection, IAction>
{
public:
    CActions(PTASKNODE Root) : CNodes(Root, L"Actions") { }

    HRESULT Wrap(PTASKNODE Node, IAction **Out)
    {
        if (!wcscmp(Node->Name, L"Exec"))
            return GiveOut<IAction>(new CExecAction(Node), Out);
        if (!wcscmp(Node->Name, L"ComHandler"))
            return GiveOut<IAction>(new CComAction(Node), Out);
        if (!wcscmp(Node->Name, L"SendEmail"))
            return GiveOut<IAction>(new CEmailAction(Node), Out);
        if (!wcscmp(Node->Name, L"ShowMessage"))
            return GiveOut<IAction>(new CMessageAction(Node), Out);
        return SCHED_E_UNEXPECTEDNODE;
    }

    XML_PROP
    STDMETHOD(get_Context)(BSTR *Out) { return GetAttr(L"Context", Out); }
    STDMETHOD(put_Context)(BSTR In) { return PutAttr(L"Context", In); }

    STDMETHOD(Create)(TASK_ACTION_TYPE Type, IAction **Out)
    {
        PTASKNODE Parent, Node;
        PCWSTR Name;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        switch (Type)
        {
            case TASK_ACTION_EXEC: Name = L"Exec"; break;
            case TASK_ACTION_COM_HANDLER: Name = L"ComHandler"; break;
            case TASK_ACTION_SEND_EMAIL: Name = L"SendEmail"; break;
            case TASK_ACTION_SHOW_MESSAGE: Name = L"ShowMessage"; break;
            default: return E_INVALIDARG;
        }
        Parent = Make();
        Node = TaskNode_Create(Name);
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
CreateActions(PTASKNODE Root, IActionCollection **Out)
{
    return GiveOut<IActionCollection>(new CActions(Root), Out);
}
