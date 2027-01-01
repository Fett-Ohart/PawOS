/*
 * PROJECT:     PawOS Windows.Data
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows.Data.Xml.Dom, the way programs made for Windows 10 read and write XML
 * COPYRIGHT:   Copyright 2027 Rune Paw Games
 *
 * msxml6 does the work, this only gives it the newer faces. The order of the functions and the
 * numbers of the interfaces are from Wine's windows.data.xml.dom.idl.
 *
 * Every question for a node gives a new object around the same node. Two of them for one node
 * are equal in what they do, not in their address, so IndexOf finds nothing for now. GetXml puts
 * line breaks between elements, as Wine's msxml does.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <objbase.h>
#include <oleauto.h>
#include <winstring.h>
#include <initguid.h>
#include <activation.h>
#include <msxml2.h>
#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(msxml);

static LONG Objects;

#define CLASS_PREFIX L"Windows.Data.Xml.Dom."

static const GUID CLSID_Document60 = { 0x88d96a05, 0xf192, 0x11d4, { 0xa6, 0x5f, 0x00, 0x40, 0x96, 0x32, 0x51, 0xe5 } };

#define NUMBER(Name, a, b, c, ...) static const GUID Name = { a, b, c, { __VA_ARGS__ } }
NUMBER(ID_Attribute, 0xac144aa4, 0xb4f1, 0x4db6, 0xb2, 0x06, 0x8a, 0x22, 0xc3, 0x08, 0xdb, 0x0a);
NUMBER(ID_CDataSection, 0x4d04b46f, 0xc8bd, 0x45b4, 0x88, 0x99, 0x04, 0x00, 0xd7, 0xc2, 0xc6, 0x0f);
NUMBER(ID_CharacterData, 0x132e42ab, 0x4e36, 0x4df6, 0xb1, 0xc8, 0x0c, 0xe6, 0x2f, 0xd8, 0x8b, 0x26);
NUMBER(ID_Comment, 0xbca474d5, 0xb61f, 0x4611, 0x9c, 0xac, 0x2e, 0x92, 0xe3, 0x47, 0x6d, 0x47);
NUMBER(ID_Document, 0xf7f3a506, 0x1e87, 0x42d6, 0xbc, 0xfb, 0xb8, 0xc8, 0x09, 0xfa, 0x54, 0x94);
NUMBER(ID_DocumentFragment, 0xe2ea6a96, 0x0c21, 0x44a5, 0x8b, 0xc9, 0x9e, 0x4a, 0x26, 0x27, 0x08, 0xec);
NUMBER(ID_DocumentIO, 0x6cd0e74e, 0xee65, 0x4489, 0x9e, 0xbf, 0xca, 0x43, 0xe8, 0x7b, 0xa6, 0x37);
NUMBER(ID_Element, 0x2dfb8a1f, 0x6b10, 0x4ef8, 0x9f, 0x83, 0xef, 0xcc, 0xe8, 0xfa, 0xec, 0x37);
NUMBER(ID_EntityReference, 0x2e2f47bc, 0xc3d0, 0x4ccf, 0xbb, 0x86, 0x0a, 0xb8, 0xc3, 0x6a, 0x61, 0xcf);
NUMBER(ID_LoadSettings, 0x58aa07a8, 0xfed6, 0x46f7, 0xb4, 0xc5, 0xfb, 0x1b, 0xa7, 0x21, 0x08, 0xd6);
NUMBER(ID_NamedNodeMap, 0xb3a69eb0, 0xaab0, 0x4b82, 0xa6, 0xfa, 0xb1, 0x45, 0x3f, 0x7c, 0x02, 0x1b);
NUMBER(ID_Node, 0x1c741d59, 0x2122, 0x47d5, 0xa8, 0x56, 0x83, 0xf3, 0xd4, 0x21, 0x48, 0x75);
NUMBER(ID_NodeList, 0x8c60ad77, 0x83a4, 0x4ec1, 0x9c, 0x54, 0x7b, 0xa4, 0x29, 0xe1, 0x3d, 0xa6);
NUMBER(ID_NodeSelector, 0x63dbba8b, 0xd0db, 0x4fe1, 0xb7, 0x45, 0xf9, 0x43, 0x3a, 0xfd, 0xc2, 0x5b);
NUMBER(ID_NodeSerializer, 0x5cc5b382, 0xe6dd, 0x4991, 0xab, 0xef, 0x06, 0xd8, 0xd2, 0xe7, 0xbd, 0x0c);
NUMBER(ID_ProcessingInstruction, 0x2707fd1e, 0x1e92, 0x4ece, 0xb6, 0xf4, 0x26, 0xf0, 0x69, 0x07, 0x8d, 0xdc);
NUMBER(ID_Text, 0xf931a4cb, 0x308d, 0x4760, 0xa1, 0xd5, 0x43, 0xb6, 0x74, 0x50, 0xac, 0x7e);
NUMBER(ID_IterableOfNodes, 0xf1146ffc, 0x8c92, 0x56e8, 0x93, 0xf1, 0x71, 0x1f, 0x86, 0x72, 0x26, 0x33);
NUMBER(ID_IteratorOfNodes, 0x3833a35e, 0x2c61, 0x56bd, 0xb0, 0x93, 0x36, 0x94, 0x16, 0x5f, 0x88, 0x98);
NUMBER(ID_ViewOfNodes, 0x139d959e, 0xe7b5, 0x5cb6, 0xa5, 0x96, 0x4b, 0x54, 0x44, 0x78, 0xda, 0x9b);
NUMBER(ID_PropertyValue, 0x4bd682dd, 0x7554, 0x40e9, 0x9a, 0x9b, 0x82, 0x65, 0x4e, 0xde, 0x7e, 0x62);
NUMBER(ID_ReferenceOfString, 0xfd416dfb, 0x2a07, 0x52eb, 0xaa, 0xe3, 0xdf, 0xce, 0x14, 0x11, 0x6c, 0x05);
/* Only known here: gives the node inside one of our own objects */
NUMBER(ID_InnerNode, 0x7b0d3c11, 0x52de, 0x4f0a, 0x9d, 0x61, 0x50, 0x61, 0x77, 0x4f, 0x53, 0x31);

/* INTERFACES ****************************************************************/

#define CALL virtual HRESULT STDMETHODCALLTYPE

struct IRtNode : IInspectable
{
    CALL get_NodeValue(IInspectable **) = 0;
    CALL put_NodeValue(IInspectable *) = 0;
    CALL get_NodeType(INT *) = 0;
    CALL get_NodeName(HSTRING *) = 0;
    CALL get_ParentNode(IRtNode **) = 0;
    CALL get_ChildNodes(IInspectable **) = 0;
    CALL get_FirstChild(IRtNode **) = 0;
    CALL get_LastChild(IRtNode **) = 0;
    CALL get_PreviousSibling(IRtNode **) = 0;
    CALL get_NextSibling(IRtNode **) = 0;
    CALL get_Attributes(IInspectable **) = 0;
    CALL HasChildNodes(boolean *) = 0;
    CALL get_OwnerDocument(IInspectable **) = 0;
    CALL InsertBefore(IRtNode *, IRtNode *, IRtNode **) = 0;
    CALL ReplaceChild(IRtNode *, IRtNode *, IRtNode **) = 0;
    CALL RemoveChild(IRtNode *, IRtNode **) = 0;
    CALL AppendChild(IRtNode *, IRtNode **) = 0;
    CALL CloneNode(boolean, IRtNode **) = 0;
    CALL get_NamespaceUri(IInspectable **) = 0;
    CALL get_LocalName(IInspectable **) = 0;
    CALL get_Prefix(IInspectable **) = 0;
    CALL Normalize() = 0;
    CALL put_Prefix(IInspectable *) = 0;
};

struct IRtSelector : IInspectable
{
    CALL SelectSingleNode(HSTRING, IRtNode **) = 0;
    CALL SelectNodes(HSTRING, IInspectable **) = 0;
    CALL SelectSingleNodeNS(HSTRING, IInspectable *, IRtNode **) = 0;
    CALL SelectNodesNS(HSTRING, IInspectable *, IInspectable **) = 0;
};

struct IRtSerializer : IInspectable
{
    CALL GetXml(HSTRING *) = 0;
    CALL get_InnerText(HSTRING *) = 0;
    CALL put_InnerText(HSTRING) = 0;
};

struct IRtDocument : IInspectable
{
    CALL get_Doctype(IInspectable **) = 0;
    CALL get_Implementation(IInspectable **) = 0;
    CALL get_DocumentElement(IInspectable **) = 0;
    CALL CreateElement(HSTRING, IInspectable **) = 0;
    CALL CreateDocumentFragment(IInspectable **) = 0;
    CALL CreateTextNode(HSTRING, IInspectable **) = 0;
    CALL CreateComment(HSTRING, IInspectable **) = 0;
    CALL CreateProcessingInstruction(HSTRING, HSTRING, IInspectable **) = 0;
    CALL CreateAttribute(HSTRING, IInspectable **) = 0;
    CALL CreateEntityReference(HSTRING, IInspectable **) = 0;
    CALL GetElementsByTagName(HSTRING, IInspectable **) = 0;
    CALL CreateCDataSection(HSTRING, IInspectable **) = 0;
    CALL get_DocumentUri(HSTRING *) = 0;
    CALL CreateAttributeNS(IInspectable *, HSTRING, IInspectable **) = 0;
    CALL CreateElementNS(IInspectable *, HSTRING, IInspectable **) = 0;
    CALL GetElementById(HSTRING, IInspectable **) = 0;
    CALL ImportNode(IRtNode *, boolean, IRtNode **) = 0;
};

struct IRtDocumentIO : IInspectable
{
    CALL LoadXml(HSTRING) = 0;
    CALL LoadXmlWithSettings(HSTRING, IInspectable *) = 0;
    CALL SaveToFileAsync(IInspectable *, IInspectable **) = 0;
};

struct IRtElement : IInspectable
{
    CALL get_TagName(HSTRING *) = 0;
    CALL GetAttribute(HSTRING, HSTRING *) = 0;
    CALL SetAttribute(HSTRING, HSTRING) = 0;
    CALL RemoveAttribute(HSTRING) = 0;
    CALL GetAttributeNode(HSTRING, IInspectable **) = 0;
    CALL SetAttributeNode(IInspectable *, IInspectable **) = 0;
    CALL RemoveAttributeNode(IInspectable *, IInspectable **) = 0;
    CALL GetElementsByTagName(HSTRING, IInspectable **) = 0;
    CALL SetAttributeNS(IInspectable *, HSTRING, HSTRING) = 0;
    CALL GetAttributeNS(IInspectable *, HSTRING, HSTRING *) = 0;
    CALL RemoveAttributeNS(IInspectable *, HSTRING) = 0;
    CALL SetAttributeNodeNS(IInspectable *, IInspectable **) = 0;
    CALL GetAttributeNodeNS(IInspectable *, HSTRING, IInspectable **) = 0;
};

struct IRtAttribute : IInspectable
{
    CALL get_Name(HSTRING *) = 0;
    CALL get_Specified(boolean *) = 0;
    CALL get_Value(HSTRING *) = 0;
    CALL put_Value(HSTRING) = 0;
};

struct IRtCharacterData : IInspectable
{
    CALL get_Data(HSTRING *) = 0;
    CALL put_Data(HSTRING) = 0;
    CALL get_Length(UINT32 *) = 0;
    CALL SubstringData(UINT32, UINT32, HSTRING *) = 0;
    CALL AppendData(HSTRING) = 0;
    CALL InsertData(UINT32, HSTRING) = 0;
    CALL DeleteData(UINT32, UINT32) = 0;
    CALL ReplaceData(UINT32, UINT32, HSTRING) = 0;
};

struct IRtText : IInspectable
{
    CALL SplitText(UINT32, IInspectable **) = 0;
};

struct IRtInstruction : IInspectable
{
    CALL get_Target(HSTRING *) = 0;
    CALL get_Data(HSTRING *) = 0;
    CALL put_Data(HSTRING) = 0;
};

/* For comments, CDATA sections, fragments and entity references: they add no function of their own */
struct IRtNothing : IInspectable
{
};

struct IRtNodeList : IInspectable
{
    CALL get_Length(UINT32 *) = 0;
    CALL Item(UINT32, IRtNode **) = 0;
};

struct IRtNodeMap : IInspectable
{
    CALL get_Length(UINT32 *) = 0;
    CALL Item(UINT32, IRtNode **) = 0;
    CALL GetNamedItem(HSTRING, IRtNode **) = 0;
    CALL SetNamedItem(IRtNode *, IRtNode **) = 0;
    CALL RemoveNamedItem(HSTRING, IRtNode **) = 0;
    CALL GetNamedItemNS(IInspectable *, HSTRING, IRtNode **) = 0;
    CALL RemoveNamedItemNS(IInspectable *, HSTRING, IRtNode **) = 0;
    CALL SetNamedItemNS(IRtNode *, IRtNode **) = 0;
};

struct IRtView : IInspectable
{
    CALL GetAt(UINT32, IRtNode **) = 0;
    CALL get_Size(UINT32 *) = 0;
    CALL IndexOf(IRtNode *, UINT32 *, boolean *) = 0;
    CALL GetMany(UINT32, UINT32, IRtNode **, UINT32 *) = 0;
};

struct IRtIterable : IInspectable
{
    CALL First(IInspectable **) = 0;
};

struct IRtIterator : IInspectable
{
    CALL get_Current(IRtNode **) = 0;
    CALL get_HasCurrent(boolean *) = 0;
    CALL MoveNext(boolean *) = 0;
    CALL GetMany(UINT32, IRtNode **, UINT32 *) = 0;
};

struct IRtPropertyValue : IInspectable
{
    CALL get_Type(INT *) = 0;
    CALL get_IsNumericScalar(boolean *) = 0;
    CALL GetUInt8(void *) = 0;
    CALL GetInt16(void *) = 0;
    CALL GetUInt16(void *) = 0;
    CALL GetInt32(void *) = 0;
    CALL GetUInt32(void *) = 0;
    CALL GetInt64(void *) = 0;
    CALL GetUInt64(void *) = 0;
    CALL GetSingle(void *) = 0;
    CALL GetDouble(void *) = 0;
    CALL GetChar16(void *) = 0;
    CALL GetBoolean(void *) = 0;
    CALL GetString(HSTRING *) = 0;
    CALL GetGuid(void *) = 0;
    CALL GetDateTime(void *) = 0;
    CALL GetTimeSpan(void *) = 0;
    CALL GetPoint(void *) = 0;
    CALL GetSize(void *) = 0;
    CALL GetRect(void *) = 0;
    CALL GetUInt8Array(UINT32 *, void **) = 0;
    CALL GetInt16Array(UINT32 *, void **) = 0;
    CALL GetUInt16Array(UINT32 *, void **) = 0;
    CALL GetInt32Array(UINT32 *, void **) = 0;
    CALL GetUInt32Array(UINT32 *, void **) = 0;
    CALL GetInt64Array(UINT32 *, void **) = 0;
    CALL GetUInt64Array(UINT32 *, void **) = 0;
    CALL GetSingleArray(UINT32 *, void **) = 0;
    CALL GetDoubleArray(UINT32 *, void **) = 0;
    CALL GetChar16Array(UINT32 *, void **) = 0;
    CALL GetBooleanArray(UINT32 *, void **) = 0;
    CALL GetStringArray(UINT32 *, void **) = 0;
    CALL GetInspectableArray(UINT32 *, void **) = 0;
    CALL GetGuidArray(UINT32 *, void **) = 0;
    CALL GetDateTimeArray(UINT32 *, void **) = 0;
    CALL GetTimeSpanArray(UINT32 *, void **) = 0;
    CALL GetPointArray(UINT32 *, void **) = 0;
    CALL GetSizeArray(UINT32 *, void **) = 0;
    CALL GetRectArray(UINT32 *, void **) = 0;
};

struct IRtReference : IInspectable
{
    CALL get_Value(HSTRING *) = 0;
};

/* HELPERS *******************************************************************/

struct Object
{
    LONG References = 1;

    Object() { InterlockedIncrement(&Objects); }
    virtual ~Object() { InterlockedDecrement(&Objects); }

    /* No memory gives NULL, no exception */
    static void *operator new(size_t Size) noexcept { return malloc(Size); }
    static void operator delete(void *Memory) { free(Memory); }
};

/* What every WinRT object answers. Find() says which interfaces the class has. */
#define INSPECTABLE(Name) \
    INSPECTABLE_QUERY \
    INSPECTABLE_REST(Name)

#define INSPECTABLE_QUERY \
    STDMETHODIMP QueryInterface(REFIID Id, void **Out) override \
    { \
        if (!Out) \
            return E_POINTER; \
        *Out = Find(Id); \
        if (!*Out) \
        { \
            TRACE("%s not here\n", debugstr_guid(&Id)); \
            return E_NOINTERFACE; \
        } \
        InterlockedIncrement(&References); \
        return S_OK; \
    }

#define INSPECTABLE_REST(Name) \
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&References); } \
    STDMETHODIMP_(ULONG) Release() override \
    { \
        ULONG Left = InterlockedDecrement(&References); \
        if (!Left) \
            delete this; \
        return Left; \
    } \
    STDMETHODIMP GetIids(ULONG *Count, IID **Ids) override \
    { \
        *Count = 0; \
        *Ids = NULL; \
        return S_OK; \
    } \
    STDMETHODIMP GetRuntimeClassName(HSTRING *Class) override { return MakeString(Name, Class); } \
    STDMETHODIMP GetTrustLevel(TrustLevel *Level) override \
    { \
        *Level = BaseTrust; \
        return S_OK; \
    }

static BOOL Is(REFIID Id, REFIID Other)
{
    return IsEqualGUID(Id, Other);
}

static BOOL IsBasic(REFIID Id)
{
    return Is(Id, IID_IUnknown) || Is(Id, IID_IInspectable) || Is(Id, IID_IAgileObject);
}

static HRESULT MakeString(PCWSTR Text, HSTRING *Out)
{
    return WindowsCreateString(Text, Text ? wcslen(Text) : 0, Out);
}

/* Hands on a BSTR (and frees it) */
static HRESULT GiveString(HRESULT hr, BSTR Text, HSTRING *Out)
{
    if (!Out)
        hr = E_POINTER;
    else if (SUCCEEDED(hr))
        hr = WindowsCreateString(Text, SysStringLen(Text), Out);
    SysFreeString(Text);
    return hr;
}

struct Bstr
{
    BSTR Text;

    Bstr(HSTRING From)
    {
        UINT32 Length;
        PCWSTR Buffer = WindowsGetStringRawBuffer(From, &Length);
        Text = SysAllocStringLen(Buffer, Length);
    }
    Bstr(PCWSTR From) { Text = SysAllocString(From); }
    ~Bstr() { SysFreeString(Text); }
    operator BSTR() const { return Text; }
};

template<class T> struct Ptr
{
    T *p = NULL;

    Ptr() {}
    Ptr(const Ptr &) = delete;
    ~Ptr()
    {
        if (p)
            p->Release();
    }
    T **operator&() { return &p; }
    T *operator->() const { return p; }
    operator T *() const { return p; }
};

/* Text where WinRT wants an object: node values, prefixes and so on */
class StringObject : public Object, public IRtPropertyValue, public IRtReference
{
    HSTRING Text;

    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, ID_PropertyValue))
            return static_cast<IRtPropertyValue *>(this);
        if (Is(Id, ID_ReferenceOfString))
            return static_cast<IRtReference *>(this);
        return NULL;
    }

public:
    StringObject(HSTRING From) : Text(From) {}
    ~StringObject() { WindowsDeleteString(Text); }
    INSPECTABLE(L"Windows.Foundation.IReference`1<String>")

    STDMETHODIMP get_Type(INT *Type) override
    {
        *Type = 12; /* PropertyType_String */
        return S_OK;
    }
    STDMETHODIMP get_IsNumericScalar(boolean *Value) override
    {
        *Value = FALSE;
        return S_OK;
    }
    STDMETHODIMP GetString(HSTRING *Value) override { return WindowsDuplicateString(Text, Value); }
    STDMETHODIMP get_Value(HSTRING *Value) override { return WindowsDuplicateString(Text, Value); }

    STDMETHODIMP GetUInt8(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetInt16(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetUInt16(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetInt32(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetUInt32(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetInt64(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetUInt64(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetSingle(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetDouble(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetChar16(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetBoolean(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetGuid(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetDateTime(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetTimeSpan(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetPoint(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetSize(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetRect(void *) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetUInt8Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetInt16Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetUInt16Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetInt32Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetUInt32Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetInt64Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetUInt64Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetSingleArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetDoubleArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetChar16Array(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetBooleanArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetStringArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetInspectableArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetGuidArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetDateTimeArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetTimeSpanArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetPointArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetSizeArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
    STDMETHODIMP GetRectArray(UINT32 *, void **) override { return TYPE_E_TYPEMISMATCH; }
};

static HRESULT GiveStringObject(HRESULT hr, BSTR Text, IInspectable **Out)
{
    HSTRING String = NULL;

    if (!Out)
    {
        SysFreeString(Text);
        return E_POINTER;
    }
    *Out = NULL;
    if (FAILED(hr) || !Text)
    {
        SysFreeString(Text);
        return FAILED(hr) ? hr : S_OK;
    }
    hr = GiveString(hr, Text, &String);
    if (FAILED(hr))
        return hr;
    StringObject *Box = new StringObject(String);
    if (!Box)
    {
        WindowsDeleteString(String);
        return E_OUTOFMEMORY;
    }
    *Out = static_cast<IRtPropertyValue *>(Box);
    return S_OK;
}

/* The text in such an object, also one made by the program. No object is no text. */
static HRESULT TextOf(IInspectable *Value, BSTR *Text)
{
    Ptr<IRtPropertyValue> Property;
    HSTRING String = NULL;
    HRESULT hr;

    *Text = NULL;
    if (!Value)
        return S_OK;
    hr = Value->QueryInterface(ID_PropertyValue, (void **)&Property);
    if (SUCCEEDED(hr))
        hr = Property->GetString(&String);
    if (SUCCEEDED(hr))
    {
        *Text = SysAllocStringLen(WindowsGetStringRawBuffer(String, NULL), WindowsGetStringLen(String));
        WindowsDeleteString(String);
        if (!*Text)
            hr = E_OUTOFMEMORY;
    }
    return hr;
}

static HRESULT InnerOf(IUnknown *Node, IXMLDOMNode **Inner)
{
    *Inner = NULL;
    if (!Node)
        return E_INVALIDARG;
    return Node->QueryInterface(ID_InnerNode, (void **)Inner);
}

static HRESULT Wrap(HRESULT hr, IXMLDOMNode *Inner, REFIID Id, void **Out);

static HRESULT WrapNode(HRESULT hr, IXMLDOMNode *Inner, IRtNode **Out)
{
    return Wrap(hr, Inner, ID_Node, (void **)Out);
}

/* LISTS *********************************************************************/

class Iterator : public Object, public IRtIterator
{
    IRtView *View;
    UINT32 Index = 0;

    void *Find(REFIID Id)
    {
        return IsBasic(Id) || Is(Id, ID_IteratorOfNodes) ? static_cast<IRtIterator *>(this) : NULL;
    }

public:
    Iterator(IRtView *Of) : View(Of) { View->AddRef(); }
    ~Iterator() { View->Release(); }
    INSPECTABLE(L"Windows.Foundation.Collections.IIterator`1<Windows.Data.Xml.Dom.IXmlNode>")

    STDMETHODIMP get_Current(IRtNode **Node) override { return View->GetAt(Index, Node); }
    STDMETHODIMP get_HasCurrent(boolean *Has) override
    {
        UINT32 Size = 0;
        HRESULT hr = View->get_Size(&Size);
        *Has = Index < Size;
        return hr;
    }
    STDMETHODIMP MoveNext(boolean *Has) override
    {
        HRESULT hr = get_HasCurrent(Has);
        if (*Has)
        {
            Index++;
            hr = get_HasCurrent(Has);
        }
        return hr;
    }
    STDMETHODIMP GetMany(UINT32 Size, IRtNode **Nodes, UINT32 *Count) override
    {
        HRESULT hr = View->GetMany(Index, Size, Nodes, Count);
        if (SUCCEEDED(hr))
            Index += *Count;
        return hr;
    }
};

/* IXmlNodeList or IXmlNamedNodeMap, whichever Map says */
class List : public Object, public IRtNodeList, public IRtNodeMap, public IRtView, public IRtIterable
{
    IXMLDOMNodeList *Nodes;
    IXMLDOMNamedNodeMap *Map;

    void *Find(REFIID Id)
    {
        if (Map && (IsBasic(Id) || Is(Id, ID_NamedNodeMap)))
            return static_cast<IRtNodeMap *>(this);
        if (!Map && (IsBasic(Id) || Is(Id, ID_NodeList)))
            return static_cast<IRtNodeList *>(this);
        if (Is(Id, ID_ViewOfNodes))
            return static_cast<IRtView *>(this);
        if (Is(Id, ID_IterableOfNodes))
            return static_cast<IRtIterable *>(this);
        return NULL;
    }

public:
    List(IXMLDOMNodeList *TheNodes, IXMLDOMNamedNodeMap *TheMap) : Nodes(TheNodes), Map(TheMap) {}
    ~List()
    {
        if (Nodes)
            Nodes->Release();
        if (Map)
            Map->Release();
    }
    INSPECTABLE(Map ? CLASS_PREFIX L"XmlNamedNodeMap" : CLASS_PREFIX L"XmlNodeList")

    STDMETHODIMP get_Length(UINT32 *Length) override
    {
        LONG Count = 0;
        HRESULT hr = Map ? Map->get_length(&Count) : Nodes->get_length(&Count);
        *Length = Count;
        return hr;
    }
    STDMETHODIMP get_Size(UINT32 *Size) override { return get_Length(Size); }
    /* Past the end: Item gives nothing, GetAt an error */
    STDMETHODIMP Item(UINT32 Index, IRtNode **Node) override
    {
        IXMLDOMNode *Inner = NULL;
        HRESULT hr = Map ? Map->get_item(Index, &Inner) : Nodes->get_item(Index, &Inner);
        return WrapNode(hr, Inner, Node);
    }
    STDMETHODIMP GetAt(UINT32 Index, IRtNode **Node) override
    {
        HRESULT hr = Item(Index, Node);
        return hr == S_OK && !*Node ? E_BOUNDS : hr;
    }
    STDMETHODIMP IndexOf(IRtNode *Node, UINT32 *Index, boolean *Found) override
    {
        Ptr<IXMLDOMNode> Inner;
        Ptr<IUnknown> Wanted;
        UINT32 Size = 0;

        *Index = 0;
        *Found = FALSE;
        if (FAILED(InnerOf(Node, &Inner)) || FAILED(Inner->QueryInterface(IID_IUnknown, (void **)&Wanted)))
            return S_OK;
        get_Length(&Size);
        for (UINT32 i = 0; i < Size && !*Found; i++)
        {
            Ptr<IXMLDOMNode> One;
            Ptr<IUnknown> Same;
            if ((Map ? Map->get_item(i, &One) : Nodes->get_item(i, &One)) == S_OK && One.p &&
                SUCCEEDED(One->QueryInterface(IID_IUnknown, (void **)&Same)) && Same.p == Wanted.p)
            {
                *Index = i;
                *Found = TRUE;
            }
        }
        return S_OK;
    }
    STDMETHODIMP GetMany(UINT32 Start, UINT32 Size, IRtNode **Out, UINT32 *Count) override
    {
        HRESULT hr = S_OK;
        *Count = 0;
        while (*Count < Size)
        {
            IRtNode *Node = NULL;
            hr = Item(Start + *Count, &Node);
            if (FAILED(hr) || !Node)
                break;
            Out[(*Count)++] = Node;
        }
        return hr;
    }
    STDMETHODIMP First(IInspectable **Out) override
    {
        *Out = new Iterator(this);
        return *Out ? S_OK : E_OUTOFMEMORY;
    }

    STDMETHODIMP GetNamedItem(HSTRING Name, IRtNode **Node) override
    {
        IXMLDOMNode *Inner = NULL;
        HRESULT hr = Map->getNamedItem(Bstr(Name), &Inner);
        return WrapNode(hr, Inner, Node);
    }
    STDMETHODIMP SetNamedItem(IRtNode *Node, IRtNode **Previous) override
    {
        Ptr<IXMLDOMNode> New, Name;
        IXMLDOMNode *Old = NULL;
        BSTR Text = NULL;
        HRESULT hr = InnerOf(Node, &New);

        *Previous = NULL;
        if (SUCCEEDED(hr))
            hr = New->get_nodeName(&Text);
        if (SUCCEEDED(hr))
            hr = Map->getNamedItem(Text, &Old);
        SysFreeString(Text);
        if (SUCCEEDED(hr))
            hr = Map->setNamedItem(New, &Name);
        return WrapNode(hr, Old, Previous);
    }
    STDMETHODIMP RemoveNamedItem(HSTRING Name, IRtNode **Previous) override
    {
        IXMLDOMNode *Old = NULL;
        HRESULT hr = Map->removeNamedItem(Bstr(Name), &Old);
        return WrapNode(hr, Old, Previous);
    }
    STDMETHODIMP GetNamedItemNS(IInspectable *Namespace, HSTRING Name, IRtNode **Node) override
    {
        IXMLDOMNode *Inner = NULL;
        BSTR Uri;
        HRESULT hr = TextOf(Namespace, &Uri);
        if (SUCCEEDED(hr))
            hr = Map->getQualifiedItem(Bstr(Name), Uri, &Inner);
        SysFreeString(Uri);
        return WrapNode(hr, Inner, Node);
    }
    STDMETHODIMP RemoveNamedItemNS(IInspectable *Namespace, HSTRING Name, IRtNode **Previous) override
    {
        IXMLDOMNode *Old = NULL;
        BSTR Uri;
        HRESULT hr = TextOf(Namespace, &Uri);
        if (SUCCEEDED(hr))
            hr = Map->removeQualifiedItem(Bstr(Name), Uri, &Old);
        SysFreeString(Uri);
        return WrapNode(hr, Old, Previous);
    }
    STDMETHODIMP SetNamedItemNS(IRtNode *Node, IRtNode **Previous) override { return SetNamedItem(Node, Previous); }
};

static HRESULT WrapList(HRESULT hr, IXMLDOMNodeList *Nodes, IXMLDOMNamedNodeMap *Map, IInspectable **Out)
{
    if (Out)
        *Out = NULL;
    if (SUCCEEDED(hr) && (Nodes || Map) && Out)
    {
        List *New = new List(Nodes, Map);
        if (New)
            return New->QueryInterface(Map ? ID_NamedNodeMap : ID_NodeList, (void **)Out), New->Release(), S_OK;
        hr = E_OUTOFMEMORY;
    }
    if (Nodes)
        Nodes->Release();
    if (Map)
        Map->Release();
    return !Out ? E_POINTER : FAILED(hr) ? hr : S_OK;
}

/* NODES *********************************************************************/

static const PCWSTR ClassNames[] =
{
    NULL, CLASS_PREFIX L"XmlElement", CLASS_PREFIX L"XmlAttribute", CLASS_PREFIX L"XmlText",
    CLASS_PREFIX L"XmlCDataSection", CLASS_PREFIX L"XmlEntityReference", CLASS_PREFIX L"DtdEntity",
    CLASS_PREFIX L"XmlProcessingInstruction", CLASS_PREFIX L"XmlComment", CLASS_PREFIX L"XmlDocument",
    CLASS_PREFIX L"XmlDocumentType", CLASS_PREFIX L"XmlDocumentFragment", CLASS_PREFIX L"DtdNotation"
};

/* One class for every kind of node, Find() shows the faces this kind has */
class Node : public Object, public IRtNode, public IRtSelector, public IRtSerializer, public IRtDocument,
             public IRtDocumentIO, public IRtElement, public IRtAttribute, public IRtCharacterData, public IRtText,
             public IRtInstruction, public IRtNothing
{
    IXMLDOMNode *Inner;
    DOMNodeType Type;

    void *Find(REFIID Id)
    {
        BOOL Letters = Type == NODE_TEXT || Type == NODE_CDATA_SECTION || Type == NODE_COMMENT;

        if (Is(Id, ID_Node) || IsBasic(Id))
            return static_cast<IRtNode *>(this);
        if (Is(Id, ID_NodeSelector))
            return static_cast<IRtSelector *>(this);
        if (Is(Id, ID_NodeSerializer))
            return static_cast<IRtSerializer *>(this);
        if (Type == NODE_DOCUMENT && Is(Id, ID_Document))
            return static_cast<IRtDocument *>(this);
        if (Type == NODE_DOCUMENT && Is(Id, ID_DocumentIO))
            return static_cast<IRtDocumentIO *>(this);
        if (Type == NODE_ELEMENT && Is(Id, ID_Element))
            return static_cast<IRtElement *>(this);
        if (Type == NODE_ATTRIBUTE && Is(Id, ID_Attribute))
            return static_cast<IRtAttribute *>(this);
        if (Letters && Is(Id, ID_CharacterData))
            return static_cast<IRtCharacterData *>(this);
        if (Letters && Type != NODE_COMMENT && Is(Id, ID_Text))
            return static_cast<IRtText *>(this);
        if (Type == NODE_PROCESSING_INSTRUCTION && Is(Id, ID_ProcessingInstruction))
            return static_cast<IRtInstruction *>(this);
        if ((Type == NODE_CDATA_SECTION && Is(Id, ID_CDataSection)) || (Type == NODE_COMMENT && Is(Id, ID_Comment)) ||
            (Type == NODE_DOCUMENT_FRAGMENT && Is(Id, ID_DocumentFragment)) ||
            (Type == NODE_ENTITY_REFERENCE && Is(Id, ID_EntityReference)))
            return static_cast<IRtNothing *>(this);
        return NULL;
    }

    /* These are the same object in msxml, seen as what it is */
    IXMLDOMDocument2 *Document() { return static_cast<IXMLDOMDocument2 *>(static_cast<IXMLDOMDocument *>(Inner)); }
    IXMLDOMElement *Element() { return static_cast<IXMLDOMElement *>(Inner); }
    IXMLDOMCharacterData *Letters() { return static_cast<IXMLDOMCharacterData *>(Inner); }

    HRESULT Owner(IXMLDOMDocument2 **Out)
    {
        Ptr<IXMLDOMDocument> Plain;
        HRESULT hr;

        *Out = NULL;
        if (Type == NODE_DOCUMENT)
            return Inner->QueryInterface(IID_IXMLDOMDocument2, (void **)Out);
        hr = Inner->get_ownerDocument(&Plain);
        if (hr == S_OK)
            hr = Plain->QueryInterface(IID_IXMLDOMDocument2, (void **)Out);
        return hr;
    }

    /* A new node of this kind, with a namespace or without */
    HRESULT MakeNode(DOMNodeType Kind, HSTRING Name, IInspectable *Namespace, REFIID Id, IInspectable **Out)
    {
        IXMLDOMNode *New = NULL;
        VARIANT Number;
        BSTR Uri;
        HRESULT hr = TextOf(Namespace, &Uri);

        V_VT(&Number) = VT_I4;
        V_I4(&Number) = Kind;
        if (SUCCEEDED(hr))
            hr = Document()->createNode(Number, Bstr(Name), Uri, &New);
        SysFreeString(Uri);
        return Wrap(hr, New, Id, (void **)Out);
    }

    HRESULT SetNamespaces(IInspectable *Namespaces)
    {
        Ptr<IXMLDOMDocument2> Of;
        VARIANT Value;
        HRESULT hr = TextOf(Namespaces, &V_BSTR(&Value));

        V_VT(&Value) = VT_BSTR;
        if (SUCCEEDED(hr))
            hr = Owner(&Of);
        if (SUCCEEDED(hr) && V_BSTR(&Value))
            hr = Of->setProperty(Bstr(L"SelectionNamespaces"), Value);
        SysFreeString(V_BSTR(&Value));
        return hr;
    }

    HRESULT AttributeByName(IInspectable *Namespace, HSTRING Name, IXMLDOMNode **Found)
    {
        Ptr<IXMLDOMNamedNodeMap> Map;
        BSTR Uri;
        HRESULT hr = TextOf(Namespace, &Uri);

        *Found = NULL;
        if (SUCCEEDED(hr))
            hr = Inner->get_attributes(&Map);
        if (hr == S_OK)
            hr = Map->getQualifiedItem(Bstr(Name), Uri, Found);
        SysFreeString(Uri);
        return hr;
    }

public:
    Node(IXMLDOMNode *Of, DOMNodeType Kind) : Inner(Of), Type(Kind) {}
    ~Node() { Inner->Release(); }

    STDMETHODIMP QueryInterface(REFIID Id, void **Out) override
    {
        if (!Out)
            return E_POINTER;
        if (Is(Id, ID_InnerNode))
        {
            Inner->AddRef();
            *Out = Inner;
            return S_OK;
        }
        *Out = Find(Id);
        if (!*Out)
        {
            FIXME("%s has no %s\n", debugstr_w(ClassNames[Type]), debugstr_guid(&Id));
            return E_NOINTERFACE;
        }
        InterlockedIncrement(&References);
        return S_OK;
    }
    INSPECTABLE_REST(ClassNames[Type])

    /* IXmlNode */
    STDMETHODIMP get_NodeValue(IInspectable **Value)
    {
        VARIANT Data;
        HRESULT hr;

        V_VT(&Data) = VT_EMPTY;
        hr = Inner->get_nodeValue(&Data);
        return GiveStringObject(hr, V_VT(&Data) == VT_BSTR ? V_BSTR(&Data) : NULL, Value);
    }
    STDMETHODIMP put_NodeValue(IInspectable *Value)
    {
        VARIANT Data;
        HRESULT hr = TextOf(Value, &V_BSTR(&Data));

        V_VT(&Data) = VT_BSTR;
        if (SUCCEEDED(hr))
            hr = Inner->put_nodeValue(Data);
        SysFreeString(V_BSTR(&Data));
        return hr;
    }
    STDMETHODIMP get_NodeType(INT *Value)
    {
        *Value = Type;
        return S_OK;
    }
    STDMETHODIMP get_NodeName(HSTRING *Value)
    {
        BSTR Text = NULL;
        HRESULT hr = Inner->get_nodeName(&Text);
        return GiveString(hr, Text, Value);
    }

#define NEIGHBOUR(Name, Function) \
    STDMETHODIMP Name(IRtNode **Value) \
    { \
        IXMLDOMNode *Other = NULL; \
        HRESULT hr = Inner->Function(&Other); \
        return WrapNode(hr, Other, Value); \
    }
    NEIGHBOUR(get_ParentNode, get_parentNode)
    NEIGHBOUR(get_FirstChild, get_firstChild)
    NEIGHBOUR(get_LastChild, get_lastChild)
    NEIGHBOUR(get_PreviousSibling, get_previousSibling)
    NEIGHBOUR(get_NextSibling, get_nextSibling)

    STDMETHODIMP get_ChildNodes(IInspectable **Value)
    {
        IXMLDOMNodeList *Nodes = NULL;
        HRESULT hr = Inner->get_childNodes(&Nodes);
        return WrapList(hr, Nodes, NULL, Value);
    }
    STDMETHODIMP get_Attributes(IInspectable **Value)
    {
        IXMLDOMNamedNodeMap *Map = NULL;
        HRESULT hr = Inner->get_attributes(&Map);
        return WrapList(hr, NULL, Map, Value);
    }
    STDMETHODIMP HasChildNodes(boolean *Value)
    {
        VARIANT_BOOL Has = VARIANT_FALSE;
        HRESULT hr = Inner->hasChildNodes(&Has);
        *Value = Has != VARIANT_FALSE;
        return FAILED(hr) ? hr : S_OK;
    }
    STDMETHODIMP get_OwnerDocument(IInspectable **Value)
    {
        IXMLDOMDocument *Of = NULL;
        HRESULT hr = Inner->get_ownerDocument(&Of);
        return Wrap(hr, Of, ID_Document, (void **)Value);
    }
    STDMETHODIMP InsertBefore(IRtNode *Child, IRtNode *Before, IRtNode **Out)
    {
        Ptr<IXMLDOMNode> New, Old;
        IXMLDOMNode *Result = NULL;
        VARIANT Place;
        HRESULT hr = InnerOf(Child, &New);

        V_VT(&Place) = VT_EMPTY;
        if (SUCCEEDED(hr) && Before)
        {
            hr = InnerOf(Before, &Old);
            V_VT(&Place) = VT_UNKNOWN;
            V_UNKNOWN(&Place) = Old;
        }
        if (SUCCEEDED(hr))
            hr = Inner->insertBefore(New, Place, &Result);
        return WrapNode(hr, Result, Out);
    }
    STDMETHODIMP ReplaceChild(IRtNode *Child, IRtNode *Instead, IRtNode **Out)
    {
        Ptr<IXMLDOMNode> New, Old;
        IXMLDOMNode *Result = NULL;
        HRESULT hr = InnerOf(Child, &New);

        if (SUCCEEDED(hr))
            hr = InnerOf(Instead, &Old);
        if (SUCCEEDED(hr))
            hr = Inner->replaceChild(New, Old, &Result);
        return WrapNode(hr, Result, Out);
    }
    STDMETHODIMP RemoveChild(IRtNode *Child, IRtNode **Out)
    {
        Ptr<IXMLDOMNode> Old;
        IXMLDOMNode *Result = NULL;
        HRESULT hr = InnerOf(Child, &Old);

        if (SUCCEEDED(hr))
            hr = Inner->removeChild(Old, &Result);
        return WrapNode(hr, Result, Out);
    }
    STDMETHODIMP AppendChild(IRtNode *Child, IRtNode **Out)
    {
        Ptr<IXMLDOMNode> New;
        IXMLDOMNode *Result = NULL;
        HRESULT hr = InnerOf(Child, &New);

        if (SUCCEEDED(hr))
            hr = Inner->appendChild(New, &Result);
        return WrapNode(hr, Result, Out);
    }
    STDMETHODIMP CloneNode(boolean Deep, IRtNode **Out)
    {
        IXMLDOMNode *Result = NULL;
        HRESULT hr = Inner->cloneNode(Deep ? VARIANT_TRUE : VARIANT_FALSE, &Result);
        return WrapNode(hr, Result, Out);
    }

#define TEXT_OR_NOTHING(Name, Function) \
    STDMETHODIMP Name(IInspectable **Value) \
    { \
        BSTR Text = NULL; \
        HRESULT hr = Inner->Function(&Text); \
        return GiveStringObject(hr, Text, Value); \
    }
    TEXT_OR_NOTHING(get_NamespaceUri, get_namespaceURI)
    TEXT_OR_NOTHING(get_LocalName, get_baseName)
    TEXT_OR_NOTHING(get_Prefix, get_prefix)

    STDMETHODIMP Normalize() { return Type == NODE_ELEMENT ? Element()->normalize() : S_OK; }
    STDMETHODIMP put_Prefix(IInspectable *) { return E_NOTIMPL; }

    /* IXmlNodeSelector */
    STDMETHODIMP SelectSingleNode(HSTRING Path, IRtNode **Out)
    {
        IXMLDOMNode *Found = NULL;
        HRESULT hr = Inner->selectSingleNode(Bstr(Path), &Found);
        return WrapNode(hr, Found, Out);
    }
    STDMETHODIMP SelectNodes(HSTRING Path, IInspectable **Out)
    {
        IXMLDOMNodeList *Found = NULL;
        HRESULT hr = Inner->selectNodes(Bstr(Path), &Found);
        return WrapList(hr, Found, NULL, Out);
    }
    STDMETHODIMP SelectSingleNodeNS(HSTRING Path, IInspectable *Namespaces, IRtNode **Out)
    {
        HRESULT hr = SetNamespaces(Namespaces);
        *Out = NULL;
        return FAILED(hr) ? hr : SelectSingleNode(Path, Out);
    }
    STDMETHODIMP SelectNodesNS(HSTRING Path, IInspectable *Namespaces, IInspectable **Out)
    {
        HRESULT hr = SetNamespaces(Namespaces);
        *Out = NULL;
        return FAILED(hr) ? hr : SelectNodes(Path, Out);
    }

    /* IXmlNodeSerializer */
    STDMETHODIMP GetXml(HSTRING *Value)
    {
        BSTR Text = NULL;
        HRESULT hr = Inner->get_xml(&Text);
        return GiveString(hr, Text, Value);
    }
    STDMETHODIMP get_InnerText(HSTRING *Value)
    {
        BSTR Text = NULL;
        HRESULT hr = Inner->get_text(&Text);
        return GiveString(hr, Text, Value);
    }
    STDMETHODIMP put_InnerText(HSTRING Value) { return Inner->put_text(Bstr(Value)); }

    /* IXmlDocument */
    STDMETHODIMP get_Doctype(IInspectable **Value)
    {
        IXMLDOMDocumentType *Found = NULL;
        HRESULT hr = Document()->get_doctype(&Found);
        return Wrap(hr, Found, ID_Node, (void **)Value);
    }
    STDMETHODIMP get_Implementation(IInspectable **Value)
    {
        *Value = NULL;
        return E_NOTIMPL;
    }
    STDMETHODIMP get_DocumentElement(IInspectable **Value)
    {
        IXMLDOMElement *Found = NULL;
        HRESULT hr = Document()->get_documentElement(&Found);
        return Wrap(hr, Found, ID_Element, (void **)Value);
    }
    STDMETHODIMP CreateElement(HSTRING Name, IInspectable **Out)
    {
        return MakeNode(NODE_ELEMENT, Name, NULL, ID_Element, Out);
    }
    STDMETHODIMP CreateDocumentFragment(IInspectable **Out)
    {
        return MakeNode(NODE_DOCUMENT_FRAGMENT, NULL, NULL, ID_DocumentFragment, Out);
    }
    STDMETHODIMP CreateTextNode(HSTRING Data, IInspectable **Out)
    {
        IXMLDOMText *New = NULL;
        HRESULT hr = Document()->createTextNode(Bstr(Data), &New);
        return Wrap(hr, New, ID_Text, (void **)Out);
    }
    STDMETHODIMP CreateComment(HSTRING Data, IInspectable **Out)
    {
        IXMLDOMComment *New = NULL;
        HRESULT hr = Document()->createComment(Bstr(Data), &New);
        return Wrap(hr, New, ID_Comment, (void **)Out);
    }
    STDMETHODIMP CreateProcessingInstruction(HSTRING Target, HSTRING Data, IInspectable **Out)
    {
        IXMLDOMProcessingInstruction *New = NULL;
        HRESULT hr = Document()->createProcessingInstruction(Bstr(Target), Bstr(Data), &New);
        return Wrap(hr, New, ID_ProcessingInstruction, (void **)Out);
    }
    STDMETHODIMP CreateAttribute(HSTRING Name, IInspectable **Out)
    {
        return MakeNode(NODE_ATTRIBUTE, Name, NULL, ID_Attribute, Out);
    }
    STDMETHODIMP CreateEntityReference(HSTRING Name, IInspectable **Out)
    {
        return MakeNode(NODE_ENTITY_REFERENCE, Name, NULL, ID_EntityReference, Out);
    }
    /* IXmlElement has one of the same name, this serves both */
    STDMETHODIMP GetElementsByTagName(HSTRING Name, IInspectable **Out)
    {
        IXMLDOMNodeList *Found = NULL;
        HRESULT hr = Type == NODE_DOCUMENT ? Document()->getElementsByTagName(Bstr(Name), &Found) :
                                             Element()->getElementsByTagName(Bstr(Name), &Found);
        return WrapList(hr, Found, NULL, Out);
    }
    STDMETHODIMP CreateCDataSection(HSTRING Data, IInspectable **Out)
    {
        IXMLDOMCDATASection *New = NULL;
        HRESULT hr = Document()->createCDATASection(Bstr(Data), &New);
        return Wrap(hr, New, ID_CDataSection, (void **)Out);
    }
    STDMETHODIMP get_DocumentUri(HSTRING *Value)
    {
        BSTR Text = NULL;
        HRESULT hr = Document()->get_url(&Text);
        return GiveString(hr, Text, Value);
    }
    STDMETHODIMP CreateAttributeNS(IInspectable *Namespace, HSTRING Name, IInspectable **Out)
    {
        return MakeNode(NODE_ATTRIBUTE, Name, Namespace, ID_Attribute, Out);
    }
    STDMETHODIMP CreateElementNS(IInspectable *Namespace, HSTRING Name, IInspectable **Out)
    {
        return MakeNode(NODE_ELEMENT, Name, Namespace, ID_Element, Out);
    }
    STDMETHODIMP GetElementById(HSTRING Name, IInspectable **Out)
    {
        IXMLDOMNode *Found = NULL;
        HRESULT hr = Document()->nodeFromID(Bstr(Name), &Found);
        return Wrap(hr, Found, ID_Element, (void **)Out);
    }
    STDMETHODIMP ImportNode(IRtNode *From, boolean Deep, IRtNode **Out)
    {
        Ptr<IXMLDOMNode> Old;
        IXMLDOMNode *New = NULL;
        HRESULT hr = InnerOf(From, &Old);

        if (SUCCEEDED(hr))
            hr = Old->cloneNode(Deep ? VARIANT_TRUE : VARIANT_FALSE, &New);
        return WrapNode(hr, New, Out);
    }

    /* IXmlDocumentIO */
    STDMETHODIMP LoadXml(HSTRING Xml)
    {
        VARIANT_BOOL Good = VARIANT_FALSE;
        HRESULT hr = Document()->loadXML(Bstr(Xml), &Good);

        if (SUCCEEDED(hr) && !Good)
        {
            Ptr<IXMLDOMParseError> Error;
            LONG Code = 0;

            if (SUCCEEDED(Document()->get_parseError(&Error)))
                Error->get_errorCode(&Code);
            hr = FAILED(Code) ? Code : E_INVALIDARG;
        }
        return FAILED(hr) ? hr : S_OK;
    }
    /* msxml6 starts with the same careful settings: no DTD, nothing fetched from elsewhere */
    STDMETHODIMP LoadXmlWithSettings(HSTRING Xml, IInspectable *) { return LoadXml(Xml); }
    STDMETHODIMP SaveToFileAsync(IInspectable *, IInspectable **Out)
    {
        FIXME("saving to a StorageFile isn't here yet\n");
        *Out = NULL;
        return E_NOTIMPL;
    }

    /* IXmlElement */
    STDMETHODIMP get_TagName(HSTRING *Value)
    {
        BSTR Text = NULL;
        HRESULT hr = Element()->get_tagName(&Text);
        return GiveString(hr, Text, Value);
    }
    STDMETHODIMP GetAttribute(HSTRING Name, HSTRING *Value)
    {
        VARIANT Data;
        HRESULT hr;

        V_VT(&Data) = VT_EMPTY;
        hr = Element()->getAttribute(Bstr(Name), &Data);
        return GiveString(hr, V_VT(&Data) == VT_BSTR ? V_BSTR(&Data) : NULL, Value);
    }
    STDMETHODIMP SetAttribute(HSTRING Name, HSTRING Value)
    {
        Bstr Text(Value);
        VARIANT Data;

        V_VT(&Data) = VT_BSTR;
        V_BSTR(&Data) = Text;
        return Element()->setAttribute(Bstr(Name), Data);
    }
    STDMETHODIMP RemoveAttribute(HSTRING Name)
    {
        HRESULT hr = Element()->removeAttribute(Bstr(Name));
        return FAILED(hr) ? hr : S_OK;
    }
    STDMETHODIMP GetAttributeNode(HSTRING Name, IInspectable **Out)
    {
        IXMLDOMAttribute *Found = NULL;
        HRESULT hr = Element()->getAttributeNode(Bstr(Name), &Found);
        return Wrap(hr, Found, ID_Attribute, (void **)Out);
    }
    STDMETHODIMP SetAttributeNode(IInspectable *New, IInspectable **Out)
    {
        Ptr<IXMLDOMNode> Attribute;
        IXMLDOMAttribute *Old = NULL;
        HRESULT hr = InnerOf(New, &Attribute);

        if (SUCCEEDED(hr))
            hr = Element()->setAttributeNode(static_cast<IXMLDOMAttribute *>(Attribute.p), &Old);
        return Wrap(hr, Old, ID_Attribute, (void **)Out);
    }
    STDMETHODIMP RemoveAttributeNode(IInspectable *Which, IInspectable **Out)
    {
        Ptr<IXMLDOMNode> Attribute;
        IXMLDOMAttribute *Old = NULL;
        HRESULT hr = InnerOf(Which, &Attribute);

        if (SUCCEEDED(hr))
            hr = Element()->removeAttributeNode(static_cast<IXMLDOMAttribute *>(Attribute.p), &Old);
        return Wrap(hr, Old, ID_Attribute, (void **)Out);
    }
    STDMETHODIMP SetAttributeNS(IInspectable *Namespace, HSTRING Name, HSTRING Value)
    {
        Ptr<IXMLDOMDocument2> Of;
        Ptr<IXMLDOMNode> New;
        Ptr<IXMLDOMAttribute> Old;
        VARIANT Number;
        BSTR Uri;
        HRESULT hr = TextOf(Namespace, &Uri);

        V_VT(&Number) = VT_I4;
        V_I4(&Number) = NODE_ATTRIBUTE;
        if (SUCCEEDED(hr))
            hr = Owner(&Of);
        if (SUCCEEDED(hr))
            hr = Of->createNode(Number, Bstr(Name), Uri, &New);
        if (SUCCEEDED(hr))
            hr = New->put_text(Bstr(Value));
        if (SUCCEEDED(hr))
            hr = Element()->setAttributeNode(static_cast<IXMLDOMAttribute *>(New.p), &Old);
        SysFreeString(Uri);
        return hr;
    }
    STDMETHODIMP GetAttributeNS(IInspectable *Namespace, HSTRING Name, HSTRING *Value)
    {
        Ptr<IXMLDOMNode> Found;
        BSTR Text = NULL;
        HRESULT hr = AttributeByName(Namespace, Name, &Found);

        if (hr == S_OK && Found.p)
            hr = Found->get_text(&Text);
        return GiveString(hr, Text, Value);
    }
    STDMETHODIMP RemoveAttributeNS(IInspectable *Namespace, HSTRING Name)
    {
        Ptr<IXMLDOMNode> Found;
        Ptr<IXMLDOMAttribute> Old;
        HRESULT hr = AttributeByName(Namespace, Name, &Found);

        if (hr == S_OK && Found.p)
            hr = Element()->removeAttributeNode(static_cast<IXMLDOMAttribute *>(Found.p), &Old);
        return FAILED(hr) ? hr : S_OK;
    }
    STDMETHODIMP SetAttributeNodeNS(IInspectable *New, IInspectable **Out) { return SetAttributeNode(New, Out); }
    STDMETHODIMP GetAttributeNodeNS(IInspectable *Namespace, HSTRING Name, IInspectable **Out)
    {
        IXMLDOMNode *Found;
        HRESULT hr = AttributeByName(Namespace, Name, &Found);
        return Wrap(hr, Found, ID_Attribute, (void **)Out);
    }

    /* IXmlAttribute */
    STDMETHODIMP get_Name(HSTRING *Value) { return get_NodeName(Value); }
    STDMETHODIMP get_Specified(boolean *Value)
    {
        VARIANT_BOOL Given = VARIANT_TRUE;
        HRESULT hr = Inner->get_specified(&Given);
        *Value = Given != VARIANT_FALSE;
        return hr;
    }
    STDMETHODIMP get_Value(HSTRING *Value) { return get_InnerText(Value); }
    STDMETHODIMP put_Value(HSTRING Value) { return put_InnerText(Value); }

    /* IXmlCharacterData and, the first two, IXmlProcessingInstruction */
    STDMETHODIMP get_Data(HSTRING *Value)
    {
        VARIANT Data;
        HRESULT hr;

        V_VT(&Data) = VT_EMPTY;
        hr = Inner->get_nodeValue(&Data);
        return GiveString(hr, V_VT(&Data) == VT_BSTR ? V_BSTR(&Data) : NULL, Value);
    }
    STDMETHODIMP put_Data(HSTRING Value)
    {
        Bstr Text(Value);
        VARIANT Data;

        V_VT(&Data) = VT_BSTR;
        V_BSTR(&Data) = Text;
        return Inner->put_nodeValue(Data);
    }
    STDMETHODIMP get_Length(UINT32 *Value)
    {
        LONG Length = 0;
        HRESULT hr = Letters()->get_length(&Length);
        *Value = Length;
        return hr;
    }
    STDMETHODIMP SubstringData(UINT32 Offset, UINT32 Count, HSTRING *Value)
    {
        BSTR Text = NULL;
        HRESULT hr = Letters()->substringData(Offset, Count, &Text);
        return GiveString(hr, Text, Value);
    }
    STDMETHODIMP AppendData(HSTRING Value) { return Letters()->appendData(Bstr(Value)); }
    STDMETHODIMP InsertData(UINT32 Offset, HSTRING Value) { return Letters()->insertData(Offset, Bstr(Value)); }
    STDMETHODIMP DeleteData(UINT32 Offset, UINT32 Count) { return Letters()->deleteData(Offset, Count); }
    STDMETHODIMP ReplaceData(UINT32 Offset, UINT32 Count, HSTRING Value)
    {
        return Letters()->replaceData(Offset, Count, Bstr(Value));
    }

    /* IXmlText */
    STDMETHODIMP SplitText(UINT32 Offset, IInspectable **Out)
    {
        IXMLDOMText *Rest = NULL;
        HRESULT hr = static_cast<IXMLDOMText *>(Inner)->splitText(Offset, &Rest);
        return Wrap(hr, Rest, ID_Text, (void **)Out);
    }

    /* IXmlProcessingInstruction */
    STDMETHODIMP get_Target(HSTRING *Value) { return get_NodeName(Value); }
};

/* Takes over Inner, whatever comes out. No node is no error. */
static HRESULT Wrap(HRESULT hr, IXMLDOMNode *Inner, REFIID Id, void **Out)
{
    DOMNodeType Type = NODE_INVALID;

    if (Out)
        *Out = NULL;
    if (SUCCEEDED(hr) && Inner && Out)
    {
        hr = Inner->get_nodeType(&Type);
        if (SUCCEEDED(hr))
        {
            Node *New = new Node(Inner, Type);
            if (New)
            {
                hr = New->QueryInterface(Id, Out);
                New->Release();
                return hr;
            }
            hr = E_OUTOFMEMORY;
        }
    }
    if (Inner)
        Inner->Release();
    return !Out ? E_POINTER : FAILED(hr) ? hr : S_OK;
}

/* THE CLASS *****************************************************************/

static HRESULT NewDocument(IInspectable **Out)
{
    IXMLDOMDocument2 *Inner = NULL;
    HRESULT hr;

    *Out = NULL;
    hr = CoCreateInstance(CLSID_Document60, NULL, CLSCTX_INPROC_SERVER, IID_IXMLDOMDocument2, (void **)&Inner);
    if (FAILED(hr))
    {
        ERR("msxml6 gave no document: %#lx\n", hr);
        return hr;
    }
    Inner->put_async(VARIANT_FALSE);
    Inner->put_preserveWhiteSpace(VARIANT_FALSE);
    return Wrap(hr, Inner, ID_Node, (void **)Out);
}

class Factory : public Object, public IActivationFactory
{
    void *Find(REFIID Id)
    {
        return IsBasic(Id) || Is(Id, IID_IActivationFactory) ? static_cast<IActivationFactory *>(this) : NULL;
    }

public:
    INSPECTABLE(CLASS_PREFIX L"XmlDocument")

    STDMETHODIMP ActivateInstance(IInspectable **Out) { return Out ? NewDocument(Out) : E_POINTER; }
};

STDAPI DllGetActivationFactory(HSTRING Class, IActivationFactory **Out)
{
    PCWSTR Name = WindowsGetStringRawBuffer(Class, NULL);

    TRACE("%s\n", debugstr_w(Name));
    if (!Out)
        return E_POINTER;
    *Out = NULL;
    if (wcscmp(Name, CLASS_PREFIX L"XmlDocument"))
        return CLASS_E_CLASSNOTAVAILABLE;
    *Out = new Factory;
    return *Out ? S_OK : E_OUTOFMEMORY;
}

STDAPI DllGetClassObject(REFCLSID Class, REFIID Id, void **Out)
{
    if (Out)
        *Out = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

STDAPI DllCanUnloadNow(void)
{
    return Objects ? S_FALSE : S_OK;
}
