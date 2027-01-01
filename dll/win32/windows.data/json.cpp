/*
 * PROJECT:     PawOS Windows.Data
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows.Data.Json, the way programs made for Windows 10 read and write JSON
 * COPYRIGHT:   Copyright 2027 Rune Paw Games
 *
 * The order of the functions and the numbers of the interfaces are from Wine's
 * windows.data.json.idl and Microsoft's windows-rs (MIT). The numbers of the maps and lists
 * follow from those by the published rule for generic interfaces.
 *
 * An object keeps its members in the order they came in. GetView gives a copy.
 */

#include "data.h"
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>

#define CLASS_PREFIX L"Windows.Data.Json."

/* Deeper than this is no honest text, and would use up the stack */
#define MAX_DEPTH 500

NUMBER(ID_Array, 0x08c1ddb6, 0x0cbd, 0x4a9a, 0xb5, 0xd3, 0x2f, 0x85, 0x2d, 0xc3, 0x7e, 0x81);
NUMBER(ID_ArrayStatics, 0xdb1434a9, 0xe164, 0x499f, 0x93, 0xe2, 0x8a, 0x8f, 0x49, 0xbb, 0x90, 0xba);
NUMBER(ID_Defaults, 0xd960d2a2, 0xb7f0, 0x4f00, 0x8e, 0x44, 0xd8, 0x2c, 0xf4, 0x15, 0xea, 0x13);
NUMBER(ID_Object, 0x064e24dd, 0x29c2, 0x4f83, 0x9a, 0xc1, 0x9e, 0xe1, 0x15, 0x78, 0xbe, 0xb3);
NUMBER(ID_ObjectStatics, 0x2289f159, 0x54de, 0x45d8, 0xab, 0xcc, 0x22, 0x60, 0x3f, 0xa0, 0x66, 0xa0);
NUMBER(ID_Value, 0xa3219ecb, 0xf0b3, 0x4dcd, 0xbe, 0xee, 0x19, 0xd4, 0x8c, 0xd3, 0xed, 0x1e);
NUMBER(ID_ValueStatics, 0x5f6b544a, 0x2f53, 0x48e1, 0x91, 0xa3, 0xf7, 0x8b, 0x50, 0xa6, 0x34, 0x5c);
NUMBER(ID_ValueStatics2, 0x1d9ecbe4, 0x3fe8, 0x4335, 0x83, 0x92, 0x93, 0xd8, 0xe3, 0x68, 0x65, 0xf0);
NUMBER(ID_Stringable, 0x96369f54, 0x8eb6, 0x48f0, 0xab, 0xce, 0xc1, 0xb2, 0x11, 0xe6, 0x27, 0xc3);
NUMBER(ID_Map, 0xc9d9a725, 0x786b, 0x5113, 0xb4, 0xb7, 0x9b, 0x61, 0x76, 0x4c, 0x22, 0x0b);
NUMBER(ID_MapView, 0xeecd690c, 0x1ff3, 0x529f, 0x92, 0x3f, 0x9b, 0x1c, 0x31, 0xfd, 0x3d, 0x0f);
NUMBER(ID_Pair, 0x4deecc89, 0xb0b8, 0x5ee8, 0xa5, 0x1d, 0x1c, 0x25, 0xad, 0x9a, 0x5b, 0x01);
NUMBER(ID_PairIterable, 0xdfabb6e1, 0x0411, 0x5a8f, 0xaa, 0x87, 0x35, 0x4e, 0x71, 0x10, 0xf0, 0x99);
NUMBER(ID_PairIterator, 0xf948eac5, 0x33eb, 0x50f5, 0xb5, 0xaf, 0xe7, 0xce, 0xcf, 0x0e, 0x45, 0x01);
NUMBER(ID_Vector, 0xd44662bc, 0xdce3, 0x59a8, 0x92, 0x72, 0x4b, 0x21, 0x0f, 0x33, 0x90, 0x8b);
NUMBER(ID_VectorView, 0xcffabb0f, 0x6bc4, 0x5ff6, 0x9b, 0x9e, 0x7a, 0x9d, 0xf6, 0xc6, 0x87, 0xc8);
NUMBER(ID_Iterable, 0xcb0492b6, 0x4113, 0x55cf, 0xb2, 0xc5, 0x99, 0xeb, 0x42, 0x8b, 0xa4, 0x93);
NUMBER(ID_Iterator, 0x189eb512, 0x5a20, 0x5ec6, 0x98, 0x66, 0x60, 0xaf, 0x96, 0xf0, 0xd2, 0x3b);

enum Kind { KindNull, KindBoolean, KindNumber, KindString, KindArray, KindObject };

/* INTERFACES ****************************************************************/

struct IRtJsonArray;
struct IRtJsonObject;

struct IRtJsonValue : IInspectable
{
    CALL get_ValueType(INT *) = 0;
    CALL Stringify(HSTRING *) = 0;
    CALL GetString(HSTRING *) = 0;
    CALL GetNumber(double *) = 0;
    CALL GetBoolean(boolean *) = 0;
    CALL GetArray(IRtJsonArray **) = 0;
    CALL GetJsonObject(IRtJsonObject **) = 0;
};

struct IRtJsonArray : IInspectable
{
    CALL GetObjectAt(UINT32, IRtJsonObject **) = 0;
    CALL GetArrayAt(UINT32, IRtJsonArray **) = 0;
    CALL GetStringAt(UINT32, HSTRING *) = 0;
    CALL GetNumberAt(UINT32, double *) = 0;
    CALL GetBooleanAt(UINT32, boolean *) = 0;
};

struct IRtJsonObject : IInspectable
{
    CALL GetNamedValue(HSTRING, IRtJsonValue **) = 0;
    CALL SetNamedValue(HSTRING, IRtJsonValue *) = 0;
    CALL GetNamedObject(HSTRING, IRtJsonObject **) = 0;
    CALL GetNamedArray(HSTRING, IRtJsonArray **) = 0;
    CALL GetNamedString(HSTRING, HSTRING *) = 0;
    CALL GetNamedNumber(HSTRING, double *) = 0;
    CALL GetNamedBoolean(HSTRING, boolean *) = 0;
};

struct IRtDefaults : IInspectable
{
    CALL GetNamedValueOrDefault(HSTRING, IRtJsonValue *, IRtJsonValue **) = 0;
    CALL GetNamedObjectOrDefault(HSTRING, IRtJsonObject *, IRtJsonObject **) = 0;
    CALL GetNamedStringOrDefault(HSTRING, HSTRING, HSTRING *) = 0;
    CALL GetNamedArrayOrDefault(HSTRING, IRtJsonArray *, IRtJsonArray **) = 0;
    CALL GetNamedNumberOrDefault(HSTRING, double, double *) = 0;
    CALL GetNamedBooleanOrDefault(HSTRING, boolean, boolean *) = 0;
};

struct IRtValueStatics : IInspectable
{
    CALL Parse(HSTRING, IRtJsonValue **) = 0;
    CALL TryParse(HSTRING, IRtJsonValue **, boolean *) = 0;
    CALL CreateBooleanValue(boolean, IRtJsonValue **) = 0;
    CALL CreateNumberValue(double, IRtJsonValue **) = 0;
    CALL CreateStringValue(HSTRING, IRtJsonValue **) = 0;
};

struct IRtValueStatics2 : IInspectable
{
    CALL CreateNullValue(IRtJsonValue **) = 0;
};

/* The statics of arrays and objects look alike */
template<class T> struct IRtParser : IInspectable
{
    CALL Parse(HSTRING, T **) = 0;
    CALL TryParse(HSTRING, T **, boolean *) = 0;
};

struct IRtStringable : IInspectable
{
    CALL ToString(HSTRING *) = 0;
};

struct IRtPair : IInspectable
{
    CALL get_Key(HSTRING *) = 0;
    CALL get_Value(IRtJsonValue **) = 0;
};

template<class T> struct IRtIterator : IInspectable
{
    CALL get_Current(T **) = 0;
    CALL get_HasCurrent(boolean *) = 0;
    CALL MoveNext(boolean *) = 0;
    CALL GetMany(UINT32, T **, UINT32 *) = 0;
};

template<class T> struct IRtIterable : IInspectable
{
    CALL First(IRtIterator<T> **) = 0;
};

struct IRtMapView : IInspectable
{
    CALL Lookup(HSTRING, IRtJsonValue **) = 0;
    CALL get_Size(UINT32 *) = 0;
    CALL HasKey(HSTRING, boolean *) = 0;
    CALL Split(IRtMapView **, IRtMapView **) = 0;
};

struct IRtMap : IInspectable
{
    CALL Lookup(HSTRING, IRtJsonValue **) = 0;
    CALL get_Size(UINT32 *) = 0;
    CALL HasKey(HSTRING, boolean *) = 0;
    CALL GetView(IRtMapView **) = 0;
    CALL Insert(HSTRING, IRtJsonValue *, boolean *) = 0;
    CALL Remove(HSTRING) = 0;
    CALL Clear() = 0;
};

struct IRtVectorView : IInspectable
{
    CALL GetAt(UINT32, IRtJsonValue **) = 0;
    CALL get_Size(UINT32 *) = 0;
    CALL IndexOf(IRtJsonValue *, UINT32 *, boolean *) = 0;
    CALL GetMany(UINT32, UINT32, IRtJsonValue **, UINT32 *) = 0;
};

struct IRtVector : IInspectable
{
    CALL GetAt(UINT32, IRtJsonValue **) = 0;
    CALL get_Size(UINT32 *) = 0;
    CALL GetView(IRtVectorView **) = 0;
    CALL IndexOf(IRtJsonValue *, UINT32 *, boolean *) = 0;
    CALL SetAt(UINT32, IRtJsonValue *) = 0;
    CALL InsertAt(UINT32, IRtJsonValue *) = 0;
    CALL RemoveAt(UINT32) = 0;
    CALL Append(IRtJsonValue *) = 0;
    CALL RemoveAtEnd() = 0;
    CALL Clear() = 0;
    CALL GetMany(UINT32, UINT32, IRtJsonValue **, UINT32 *) = 0;
    CALL ReplaceAll(UINT32, IRtJsonValue **) = 0;
};

/* HELPERS *******************************************************************/

/* Growing text. Once memory ran out it stays empty and says so at the end. */
struct Builder
{
    PWSTR Text = NULL;
    size_t Length = 0, Room = 0;
    BOOL Failed = FALSE;

    ~Builder() { free(Text); }

    void Add(PCWSTR From, size_t Count)
    {
        if (Failed)
            return;
        if (Length + Count > Room)
        {
            size_t NewRoom = (Length + Count) * 2 + 32;
            PWSTR New = (PWSTR)realloc(Text, NewRoom * sizeof(WCHAR));
            if (!New)
            {
                Failed = TRUE;
                return;
            }
            Text = New;
            Room = NewRoom;
        }
        memcpy(Text + Length, From, Count * sizeof(WCHAR));
        Length += Count;
    }
    void Add(PCWSTR From) { Add(From, wcslen(From)); }
    void Add(WCHAR From) { Add(&From, 1); }

    void AddQuoted(HSTRING From)
    {
        UINT32 Count, i;
        PCWSTR Buffer = WindowsGetStringRawBuffer(From, &Count);

        Add(L'"');
        for (i = 0; i < Count; i++)
        {
            static const WCHAR Plain[] = L"\"\\\b\f\n\r\t", Short[] = L"\"\\bfnrt";
            PCWSTR Found = Buffer[i] ? wcschr(Plain, Buffer[i]) : NULL;

            if (Found)
            {
                Add(L'\\');
                Add(Short[Found - Plain]);
            }
            else if (Buffer[i] < ' ')
            {
                static const WCHAR Digits[] = L"0123456789abcdef";
                Add(L"\\u00");
                Add(Digits[Buffer[i] >> 4]);
                Add(Digits[Buffer[i] & 15]);
            }
            else
                Add(Buffer[i]);
        }
        Add(L'"');
    }

    void AddNumber(double Number)
    {
        char Digits[40];
        int Precision;

        /* The shortest that reads back as the same number */
        for (Precision = 15; Precision <= 17; Precision++)
        {
            sprintf(Digits, "%.*g", Precision, Number);
            if (strtod(Digits, NULL) == Number)
                break;
        }
        for (const char *p = Digits; *p; p++)
            Add((WCHAR)*p);
    }

    HRESULT Give(HSTRING *Out)
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return Failed ? E_OUTOFMEMORY : WindowsCreateString(Text, Length, Out);
    }
};

static HRESULT Write(IRtJsonValue *Value, Builder &Out);

/* Names and values. An array uses it without names. */
struct List
{
    struct Entry
    {
        HSTRING Name;
        IRtJsonValue *Value;
    } *Entries = NULL;
    UINT32 Count = 0, Room = 0;

    ~List()
    {
        Clear();
        free(Entries);
    }

    HRESULT Insert(UINT32 Index, HSTRING Name, IRtJsonValue *Value)
    {
        HSTRING Copy = NULL;

        if (!Value)
            return E_INVALIDARG;
        if (Index > Count)
            return E_BOUNDS;
        if (Count == Room)
        {
            Entry *New = (Entry *)realloc(Entries, (Room * 2 + 8) * sizeof(Entry));
            if (!New)
                return E_OUTOFMEMORY;
            Entries = New;
            Room = Room * 2 + 8;
        }
        if (FAILED(WindowsDuplicateString(Name, &Copy)))
            return E_OUTOFMEMORY;
        memmove(&Entries[Index + 1], &Entries[Index], (Count - Index) * sizeof(Entry));
        Value->AddRef();
        Entries[Index].Name = Copy;
        Entries[Index].Value = Value;
        Count++;
        return S_OK;
    }

    HRESULT Replace(UINT32 Index, IRtJsonValue *Value)
    {
        IRtJsonValue *Old;

        if (!Value)
            return E_INVALIDARG;
        if (Index >= Count)
            return E_BOUNDS;
        Old = Entries[Index].Value;
        Value->AddRef();
        Entries[Index].Value = Value;
        Old->Release();
        return S_OK;
    }

    HRESULT Remove(UINT32 Index)
    {
        Entry Old;

        if (Index >= Count)
            return E_BOUNDS;
        Old = Entries[Index];
        Count--;
        memmove(&Entries[Index], &Entries[Index + 1], (Count - Index) * sizeof(Entry));
        WindowsDeleteString(Old.Name);
        Old.Value->Release();
        return S_OK;
    }

    void Clear()
    {
        while (Count)
            Remove(Count - 1);
    }

    HRESULT CopyFrom(const List &From)
    {
        HRESULT hr = S_OK;

        for (UINT32 i = 0; i < From.Count && SUCCEEDED(hr); i++)
            hr = Insert(Count, From.Entries[i].Name, From.Entries[i].Value);
        return hr;
    }

    /* Count if it isn't there */
    UINT32 Find(HSTRING Name) const
    {
        UINT32 i;
        INT32 Order;

        for (i = 0; i < Count; i++)
            if (SUCCEEDED(WindowsCompareStringOrdinal(Entries[i].Name, Name, &Order)) && !Order)
                break;
        return i;
    }

    HRESULT Get(UINT32 Index, IRtJsonValue **Out) const
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        if (Index >= Count)
            return E_BOUNDS;
        *Out = Entries[Index].Value;
        (*Out)->AddRef();
        return S_OK;
    }

    HRESULT GetMany(UINT32 Start, UINT32 Room, IRtJsonValue **Out, UINT32 *Got) const
    {
        if (!Out || !Got)
            return E_POINTER;
        *Got = 0;
        if (Start > Count)
            return E_BOUNDS;
        while (*Got < Room && Start + *Got < Count)
        {
            Get(Start + *Got, &Out[*Got]);
            ++*Got;
        }
        return S_OK;
    }

    HRESULT IndexOf(IRtJsonValue *Value, UINT32 *Index, boolean *Found) const
    {
        UINT32 i;

        if (!Index || !Found)
            return E_POINTER;
        for (i = 0; i < Count && Entries[i].Value != Value; i++)
            ;
        *Found = i < Count;
        *Index = *Found ? i : 0;
        return S_OK;
    }
};

class Pair : public Object, public IRtPair
{
    HSTRING Key = NULL;
    IRtJsonValue *Value;

    void *Find(REFIID Id) { return IsBasic(Id) || Is(Id, ID_Pair) ? static_cast<IRtPair *>(this) : NULL; }

public:
    Pair(const List::Entry &From) : Value(From.Value)
    {
        WindowsDuplicateString(From.Name, &Key);
        Value->AddRef();
    }
    ~Pair()
    {
        WindowsDeleteString(Key);
        Value->Release();
    }
    INSPECTABLE(L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.Data.Json.IJsonValue>")

    STDMETHODIMP get_Key(HSTRING *Out) override { return WindowsDuplicateString(Key, Out); }
    STDMETHODIMP get_Value(IRtJsonValue **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Value;
        Value->AddRef();
        return S_OK;
    }
};

static HRESULT Give(const List::Entry &From, IRtJsonValue **Out)
{
    *Out = From.Value;
    (*Out)->AddRef();
    return S_OK;
}

static HRESULT Give(const List::Entry &From, IRtPair **Out)
{
    *Out = new Pair(From);
    return *Out ? S_OK : E_OUTOFMEMORY;
}

/* Walks over a copy, so the program may change the list on the way */
template<class T> class Iterator : public Object, public IRtIterator<T>
{
    List Items;
    UINT32 Index = 0;
    const GUID &Own;

    void *Find(REFIID Id) { return IsBasic(Id) || Is(Id, Own) ? static_cast<IRtIterator<T> *>(this) : NULL; }

public:
    Iterator(const GUID &Own) : Own(Own) {}
    INSPECTABLE(L"Windows.Foundation.Collections.IIterator`1")

    static HRESULT Create(const List &From, const GUID &Own, IRtIterator<T> **Out)
    {
        Iterator *New;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        New = new Iterator(Own);
        if (!New)
            return E_OUTOFMEMORY;
        hr = New->Items.CopyFrom(From);
        if (FAILED(hr))
            New->Release();
        else
            *Out = New;
        return hr;
    }

    STDMETHODIMP get_Current(T **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return Index < Items.Count ? Give(Items.Entries[Index], Out) : E_BOUNDS;
    }
    STDMETHODIMP get_HasCurrent(boolean *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Index < Items.Count;
        return S_OK;
    }
    STDMETHODIMP MoveNext(boolean *Out) override
    {
        if (Index < Items.Count)
            Index++;
        return get_HasCurrent(Out);
    }
    STDMETHODIMP GetMany(UINT32 Room, T **Out, UINT32 *Got) override
    {
        HRESULT hr = S_OK;

        if (!Out || !Got)
            return E_POINTER;
        for (*Got = 0; *Got < Room && Index < Items.Count && SUCCEEDED(hr); Index++)
        {
            hr = Give(Items.Entries[Index], &Out[*Got]);
            if (SUCCEEDED(hr))
                ++*Got;
        }
        return hr;
    }
};

class MapView : public Object, public IRtMapView, public IRtIterable<IRtPair>
{
    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, ID_MapView))
            return static_cast<IRtMapView *>(this);
        return Is(Id, ID_PairIterable) ? static_cast<IRtIterable<IRtPair> *>(this) : NULL;
    }

public:
    List Items;
    INSPECTABLE(L"Windows.Foundation.Collections.IMapView`2<String, Windows.Data.Json.IJsonValue>")

    STDMETHODIMP Lookup(HSTRING Name, IRtJsonValue **Out) override { return Items.Get(Items.Find(Name), Out); }
    STDMETHODIMP get_Size(UINT32 *Out) override
    {
        *Out = Items.Count;
        return S_OK;
    }
    STDMETHODIMP HasKey(HSTRING Name, boolean *Out) override
    {
        *Out = Items.Find(Name) < Items.Count;
        return S_OK;
    }
    STDMETHODIMP Split(IRtMapView **First, IRtMapView **Second) override
    {
        /* "Can't be split" is a proper answer */
        *First = *Second = NULL;
        return S_OK;
    }
    STDMETHODIMP First(IRtIterator<IRtPair> **Out) override
    {
        return Iterator<IRtPair>::Create(Items, ID_PairIterator, Out);
    }
};

class VectorView : public Object, public IRtVectorView, public IRtIterable<IRtJsonValue>
{
    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, ID_VectorView))
            return static_cast<IRtVectorView *>(this);
        return Is(Id, ID_Iterable) ? static_cast<IRtIterable<IRtJsonValue> *>(this) : NULL;
    }

public:
    List Items;
    INSPECTABLE(L"Windows.Foundation.Collections.IVectorView`1<Windows.Data.Json.IJsonValue>")

    STDMETHODIMP GetAt(UINT32 Index, IRtJsonValue **Out) override { return Items.Get(Index, Out); }
    STDMETHODIMP get_Size(UINT32 *Out) override
    {
        *Out = Items.Count;
        return S_OK;
    }
    STDMETHODIMP IndexOf(IRtJsonValue *Value, UINT32 *Index, boolean *Found) override
    {
        return Items.IndexOf(Value, Index, Found);
    }
    STDMETHODIMP GetMany(UINT32 Start, UINT32 Room, IRtJsonValue **Out, UINT32 *Got) override
    {
        return Items.GetMany(Start, Room, Out, Got);
    }
    STDMETHODIMP First(IRtIterator<IRtJsonValue> **Out) override
    {
        return Iterator<IRtJsonValue>::Create(Items, ID_Iterator, Out);
    }
};

template<class View, class Interface> static HRESULT MakeView(const List &From, Interface **Out)
{
    View *New;
    HRESULT hr;

    if (!Out)
        return E_POINTER;
    *Out = NULL;
    New = new View;
    if (!New)
        return E_OUTOFMEMORY;
    hr = New->Items.CopyFrom(From);
    if (FAILED(hr))
        New->Release();
    else
        *Out = New;
    return hr;
}

/* VALUES ********************************************************************/

/* null, true, a number or a text */
class Value : public Object, public IRtJsonValue, public IRtStringable
{
    INT Type;
    double Number;
    HSTRING Text;

    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, ID_Value))
            return static_cast<IRtJsonValue *>(this);
        return Is(Id, ID_Stringable) ? static_cast<IRtStringable *>(this) : NULL;
    }

public:
    Value(INT Type, double Number = 0, HSTRING Text = NULL) : Type(Type), Number(Number), Text(Text) {}
    ~Value() { WindowsDeleteString(Text); }
    INSPECTABLE(CLASS_PREFIX L"JsonValue")

    STDMETHODIMP get_ValueType(INT *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Type;
        return S_OK;
    }
    STDMETHODIMP Stringify(HSTRING *Out) override
    {
        Builder Text;
        Write(this, Text);
        return Text.Give(Out);
    }
    STDMETHODIMP ToString(HSTRING *Out) override { return Stringify(Out); }
    STDMETHODIMP GetString(HSTRING *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return Type == KindString ? WindowsDuplicateString(Text, Out) : E_ILLEGAL_METHOD_CALL;
    }
    STDMETHODIMP GetNumber(double *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Number;
        return Type == KindNumber ? S_OK : E_ILLEGAL_METHOD_CALL;
    }
    STDMETHODIMP GetBoolean(boolean *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Number != 0;
        return Type == KindBoolean ? S_OK : E_ILLEGAL_METHOD_CALL;
    }
    STDMETHODIMP GetArray(IRtJsonArray **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return E_ILLEGAL_METHOD_CALL;
    }
    STDMETHODIMP GetJsonObject(IRtJsonObject **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return E_ILLEGAL_METHOD_CALL;
    }
};

class Array : public Object, public IRtJsonArray, public IRtJsonValue, public IRtVector,
              public IRtIterable<IRtJsonValue>, public IRtStringable
{
    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, ID_Array))
            return static_cast<IRtJsonArray *>(this);
        if (Is(Id, ID_Value))
            return static_cast<IRtJsonValue *>(this);
        if (Is(Id, ID_Vector))
            return static_cast<IRtVector *>(this);
        if (Is(Id, ID_Iterable))
            return static_cast<IRtIterable<IRtJsonValue> *>(this);
        return Is(Id, ID_Stringable) ? static_cast<IRtStringable *>(this) : NULL;
    }

    template<class T> HRESULT Ask(UINT32 Index, HRESULT (STDMETHODCALLTYPE IRtJsonValue::*Question)(T *), T *Out)
    {
        if (!Out)
            return E_POINTER;
        memset(Out, 0, sizeof(*Out));
        return Index < Items.Count ? (Items.Entries[Index].Value->*Question)(Out) : E_BOUNDS;
    }

public:
    List Items;
    INSPECTABLE(CLASS_PREFIX L"JsonArray")

    STDMETHODIMP get_ValueType(INT *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = KindArray;
        return S_OK;
    }
    STDMETHODIMP Stringify(HSTRING *Out) override
    {
        Builder Text;
        HRESULT hr = Write(this, Text);
        return FAILED(hr) ? hr : Text.Give(Out);
    }
    STDMETHODIMP ToString(HSTRING *Out) override { return Stringify(Out); }
    STDMETHODIMP GetString(HSTRING *) override { return E_ILLEGAL_METHOD_CALL; }
    STDMETHODIMP GetNumber(double *) override { return E_ILLEGAL_METHOD_CALL; }
    STDMETHODIMP GetBoolean(boolean *) override { return E_ILLEGAL_METHOD_CALL; }
    STDMETHODIMP GetArray(IRtJsonArray **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP GetJsonObject(IRtJsonObject **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return E_ILLEGAL_METHOD_CALL;
    }

    STDMETHODIMP GetObjectAt(UINT32 Index, IRtJsonObject **Out) override
    {
        return Ask(Index, &IRtJsonValue::GetJsonObject, Out);
    }
    STDMETHODIMP GetArrayAt(UINT32 Index, IRtJsonArray **Out) override { return Ask(Index, &IRtJsonValue::GetArray, Out); }
    STDMETHODIMP GetStringAt(UINT32 Index, HSTRING *Out) override { return Ask(Index, &IRtJsonValue::GetString, Out); }
    STDMETHODIMP GetNumberAt(UINT32 Index, double *Out) override { return Ask(Index, &IRtJsonValue::GetNumber, Out); }
    STDMETHODIMP GetBooleanAt(UINT32 Index, boolean *Out) override { return Ask(Index, &IRtJsonValue::GetBoolean, Out); }

    STDMETHODIMP GetAt(UINT32 Index, IRtJsonValue **Out) override { return Items.Get(Index, Out); }
    STDMETHODIMP get_Size(UINT32 *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Items.Count;
        return S_OK;
    }
    STDMETHODIMP GetView(IRtVectorView **Out) override { return MakeView<VectorView>(Items, Out); }
    STDMETHODIMP IndexOf(IRtJsonValue *Value, UINT32 *Index, boolean *Found) override
    {
        return Items.IndexOf(Value, Index, Found);
    }
    STDMETHODIMP SetAt(UINT32 Index, IRtJsonValue *Value) override { return Items.Replace(Index, Value); }
    STDMETHODIMP InsertAt(UINT32 Index, IRtJsonValue *Value) override { return Items.Insert(Index, NULL, Value); }
    STDMETHODIMP RemoveAt(UINT32 Index) override { return Items.Remove(Index); }
    STDMETHODIMP Append(IRtJsonValue *Value) override { return Items.Insert(Items.Count, NULL, Value); }
    STDMETHODIMP RemoveAtEnd() override { return Items.Remove(Items.Count - 1); }
    STDMETHODIMP Clear() override
    {
        Items.Clear();
        return S_OK;
    }
    STDMETHODIMP GetMany(UINT32 Start, UINT32 Room, IRtJsonValue **Out, UINT32 *Got) override
    {
        return Items.GetMany(Start, Room, Out, Got);
    }
    STDMETHODIMP ReplaceAll(UINT32 Count, IRtJsonValue **Values) override
    {
        HRESULT hr = S_OK;

        Items.Clear();
        for (UINT32 i = 0; i < Count && SUCCEEDED(hr); i++)
            hr = Append(Values[i]);
        return hr;
    }
    STDMETHODIMP First(IRtIterator<IRtJsonValue> **Out) override
    {
        return Iterator<IRtJsonValue>::Create(Items, ID_Iterator, Out);
    }
};

class Members : public Object, public IRtJsonObject, public IRtJsonValue, public IRtDefaults, public IRtMap,
                public IRtIterable<IRtPair>, public IRtStringable
{
    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, ID_Object))
            return static_cast<IRtJsonObject *>(this);
        if (Is(Id, ID_Value))
            return static_cast<IRtJsonValue *>(this);
        if (Is(Id, ID_Defaults))
            return static_cast<IRtDefaults *>(this);
        if (Is(Id, ID_Map))
            return static_cast<IRtMap *>(this);
        if (Is(Id, ID_PairIterable))
            return static_cast<IRtIterable<IRtPair> *>(this);
        return Is(Id, ID_Stringable) ? static_cast<IRtStringable *>(this) : NULL;
    }

    template<class T> HRESULT Ask(HSTRING Name, HRESULT (STDMETHODCALLTYPE IRtJsonValue::*Question)(T *), T *Out)
    {
        UINT32 Index = Items.Find(Name);

        if (!Out)
            return E_POINTER;
        memset(Out, 0, sizeof(*Out));
        return Index < Items.Count ? (Items.Entries[Index].Value->*Question)(Out) : WEB_E_JSON_VALUE_NOT_FOUND;
    }

    template<class T> static HRESULT Lend(T *From, T **Out)
    {
        *Out = From;
        if (From)
            From->AddRef();
        return S_OK;
    }

public:
    List Items;
    INSPECTABLE(CLASS_PREFIX L"JsonObject")

    STDMETHODIMP get_ValueType(INT *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = KindObject;
        return S_OK;
    }
    STDMETHODIMP Stringify(HSTRING *Out) override
    {
        Builder Text;
        HRESULT hr = Write(this, Text);
        return FAILED(hr) ? hr : Text.Give(Out);
    }
    STDMETHODIMP ToString(HSTRING *Out) override { return Stringify(Out); }
    STDMETHODIMP GetString(HSTRING *) override { return E_ILLEGAL_METHOD_CALL; }
    STDMETHODIMP GetNumber(double *) override { return E_ILLEGAL_METHOD_CALL; }
    STDMETHODIMP GetBoolean(boolean *) override { return E_ILLEGAL_METHOD_CALL; }
    STDMETHODIMP GetArray(IRtJsonArray **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = NULL;
        return E_ILLEGAL_METHOD_CALL;
    }
    STDMETHODIMP GetJsonObject(IRtJsonObject **Out) override
    {
        return Out ? Lend<IRtJsonObject>(this, Out) : E_POINTER;
    }

    STDMETHODIMP GetNamedValue(HSTRING Name, IRtJsonValue **Out) override
    {
        HRESULT hr = Items.Get(Items.Find(Name), Out);
        return hr == E_BOUNDS ? WEB_E_JSON_VALUE_NOT_FOUND : hr;
    }
    STDMETHODIMP SetNamedValue(HSTRING Name, IRtJsonValue *Value) override
    {
        boolean Replaced;
        return Insert(Name, Value, &Replaced);
    }
    STDMETHODIMP GetNamedObject(HSTRING Name, IRtJsonObject **Out) override
    {
        return Ask(Name, &IRtJsonValue::GetJsonObject, Out);
    }
    STDMETHODIMP GetNamedArray(HSTRING Name, IRtJsonArray **Out) override { return Ask(Name, &IRtJsonValue::GetArray, Out); }
    STDMETHODIMP GetNamedString(HSTRING Name, HSTRING *Out) override { return Ask(Name, &IRtJsonValue::GetString, Out); }
    STDMETHODIMP GetNamedNumber(HSTRING Name, double *Out) override { return Ask(Name, &IRtJsonValue::GetNumber, Out); }
    STDMETHODIMP GetNamedBoolean(HSTRING Name, boolean *Out) override { return Ask(Name, &IRtJsonValue::GetBoolean, Out); }

    /* The default is for a member that isn't there, one of another type stays an error */
    STDMETHODIMP GetNamedValueOrDefault(HSTRING Name, IRtJsonValue *Default, IRtJsonValue **Out) override
    {
        HRESULT hr = GetNamedValue(Name, Out);
        return hr == WEB_E_JSON_VALUE_NOT_FOUND ? Lend(Default, Out) : hr;
    }
    STDMETHODIMP GetNamedObjectOrDefault(HSTRING Name, IRtJsonObject *Default, IRtJsonObject **Out) override
    {
        HRESULT hr = GetNamedObject(Name, Out);
        return hr == WEB_E_JSON_VALUE_NOT_FOUND ? Lend(Default, Out) : hr;
    }
    STDMETHODIMP GetNamedStringOrDefault(HSTRING Name, HSTRING Default, HSTRING *Out) override
    {
        HRESULT hr = GetNamedString(Name, Out);
        return hr == WEB_E_JSON_VALUE_NOT_FOUND ? WindowsDuplicateString(Default, Out) : hr;
    }
    STDMETHODIMP GetNamedArrayOrDefault(HSTRING Name, IRtJsonArray *Default, IRtJsonArray **Out) override
    {
        HRESULT hr = GetNamedArray(Name, Out);
        return hr == WEB_E_JSON_VALUE_NOT_FOUND ? Lend(Default, Out) : hr;
    }
    STDMETHODIMP GetNamedNumberOrDefault(HSTRING Name, double Default, double *Out) override
    {
        HRESULT hr = GetNamedNumber(Name, Out);
        if (hr != WEB_E_JSON_VALUE_NOT_FOUND)
            return hr;
        *Out = Default;
        return S_OK;
    }
    STDMETHODIMP GetNamedBooleanOrDefault(HSTRING Name, boolean Default, boolean *Out) override
    {
        HRESULT hr = GetNamedBoolean(Name, Out);
        if (hr != WEB_E_JSON_VALUE_NOT_FOUND)
            return hr;
        *Out = Default;
        return S_OK;
    }

    STDMETHODIMP Lookup(HSTRING Name, IRtJsonValue **Out) override { return Items.Get(Items.Find(Name), Out); }
    STDMETHODIMP get_Size(UINT32 *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Items.Count;
        return S_OK;
    }
    STDMETHODIMP HasKey(HSTRING Name, boolean *Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = Items.Find(Name) < Items.Count;
        return S_OK;
    }
    STDMETHODIMP GetView(IRtMapView **Out) override { return MakeView<MapView>(Items, Out); }
    STDMETHODIMP Insert(HSTRING Name, IRtJsonValue *Value, boolean *Replaced) override
    {
        UINT32 Index = Items.Find(Name);

        if (!Replaced)
            return E_POINTER;
        *Replaced = Index < Items.Count;
        return *Replaced ? Items.Replace(Index, Value) : Items.Insert(Index, Name, Value);
    }
    STDMETHODIMP Remove(HSTRING Name) override { return Items.Remove(Items.Find(Name)); }
    STDMETHODIMP Clear() override
    {
        Items.Clear();
        return S_OK;
    }
    STDMETHODIMP First(IRtIterator<IRtPair> **Out) override
    {
        return Iterator<IRtPair>::Create(Items, ID_PairIterator, Out);
    }
};

/* WRITING *******************************************************************/

static HRESULT Write(IRtJsonValue *From, Builder &Out, INT Depth)
{
    HRESULT hr;
    INT Type;

    hr = From->get_ValueType(&Type);
    if (FAILED(hr))
        return hr;
    /* A program can put an object into itself */
    if (Depth > MAX_DEPTH)
        return E_ILLEGAL_METHOD_CALL;

    if (Type == KindNull)
        Out.Add(L"null");
    else if (Type == KindBoolean)
    {
        boolean Value = FALSE;
        hr = From->GetBoolean(&Value);
        Out.Add(Value ? L"true" : L"false");
    }
    else if (Type == KindNumber)
    {
        double Value = 0;
        hr = From->GetNumber(&Value);
        Out.AddNumber(Value);
    }
    else if (Type == KindString)
    {
        HSTRING Value = NULL;
        hr = From->GetString(&Value);
        Out.AddQuoted(Value);
        WindowsDeleteString(Value);
    }
    else if (Type == KindArray)
    {
        Ptr<IRtVector> Values;
        UINT32 Count = 0, i;

        hr = From->QueryInterface(ID_Vector, (void **)&Values);
        if (SUCCEEDED(hr))
            hr = Values->get_Size(&Count);
        Out.Add(L'[');
        for (i = 0; i < Count && SUCCEEDED(hr); i++)
        {
            Ptr<IRtJsonValue> Value;
            if (i)
                Out.Add(L',');
            hr = Values->GetAt(i, &Value);
            if (SUCCEEDED(hr))
                hr = Write(Value, Out, Depth + 1);
        }
        Out.Add(L']');
    }
    else
    {
        Ptr<IRtIterable<IRtPair>> Pairs;
        Ptr<IRtIterator<IRtPair>> Walk;
        boolean More = FALSE;
        BOOL First = TRUE;

        hr = From->QueryInterface(ID_PairIterable, (void **)&Pairs);
        if (SUCCEEDED(hr))
            hr = Pairs->First(&Walk);
        if (SUCCEEDED(hr))
            hr = Walk->get_HasCurrent(&More);
        Out.Add(L'{');
        while (SUCCEEDED(hr) && More)
        {
            Ptr<IRtPair> Current;
            Ptr<IRtJsonValue> Value;
            HSTRING Name = NULL;

            hr = Walk->get_Current(&Current);
            if (SUCCEEDED(hr))
                hr = Current->get_Key(&Name);
            if (SUCCEEDED(hr))
                hr = Current->get_Value(&Value);
            if (SUCCEEDED(hr))
            {
                if (!First)
                    Out.Add(L',');
                First = FALSE;
                Out.AddQuoted(Name);
                Out.Add(L':');
                hr = Write(Value, Out, Depth + 1);
            }
            WindowsDeleteString(Name);
            if (SUCCEEDED(hr))
                hr = Walk->MoveNext(&More);
        }
        Out.Add(L'}');
    }
    return hr;
}

static HRESULT Write(IRtJsonValue *Value, Builder &Out)
{
    return Write(Value, Out, 0);
}

/* READING *******************************************************************/

struct Reader
{
    PCWSTR p, End;

    Reader(HSTRING From)
    {
        UINT32 Length;
        p = WindowsGetStringRawBuffer(From, &Length);
        End = p + Length;
    }

    WCHAR Peek() const { return p < End ? *p : 0; }
    BOOL Digit() const { return Peek() >= '0' && Peek() <= '9'; }

    void Skip()
    {
        while (Peek() == ' ' || Peek() == '\t' || Peek() == '\n' || Peek() == '\r')
            p++;
    }
    BOOL Take(WCHAR What)
    {
        Skip();
        if (Peek() != What)
            return FALSE;
        p++;
        return TRUE;
    }
    BOOL Word(PCWSTR What)
    {
        size_t Length = wcslen(What);
        if ((size_t)(End - p) < Length || wcsncmp(p, What, Length))
            return FALSE;
        p += Length;
        return TRUE;
    }

    HRESULT Text(HSTRING *Out)
    {
        static const WCHAR Short[] = L"\"\\/bfnrt", Plain[] = L"\"\\/\b\f\n\r\t";
        Builder Text;

        if (!Take('"'))
            return WEB_E_INVALID_JSON_STRING;
        for (;;)
        {
            PCWSTR Start = p, Found;

            while (Peek() >= ' ' && *p != '"' && *p != '\\')
                p++;
            Text.Add(Start, p - Start);
            if (Peek() == '"')
            {
                p++;
                return Text.Give(Out);
            }
            if (Peek() != '\\')
                return WEB_E_INVALID_JSON_STRING;
            p++;
            if (Peek() == 'u')
            {
                WCHAR Letter = 0;
                INT i;

                p++;
                for (i = 0; i < 4; i++, p++)
                {
                    WCHAR c = Peek();
                    if (c >= '0' && c <= '9')
                        c -= '0';
                    else if ((c | 32) >= 'a' && (c | 32) <= 'f')
                        c = (c | 32) - 'a' + 10;
                    else
                        return WEB_E_INVALID_JSON_STRING;
                    Letter = Letter << 4 | c;
                }
                Text.Add(Letter);
                continue;
            }
            Found = Peek() ? wcschr(Short, *p) : NULL;
            if (!Found)
                return WEB_E_INVALID_JSON_STRING;
            Text.Add(Plain[Found - Short]);
            p++;
        }
    }

    HRESULT Number(double *Out)
    {
        char Small[64], *Copy = Small;
        PCWSTR Start = p;
        size_t Length, i;

        if (Peek() == '-')
            p++;
        if (!Digit())
            return WEB_E_INVALID_JSON_STRING;
        if (Peek() == '0')
            p++;
        else
            while (Digit())
                p++;
        if (Peek() == '.')
        {
            p++;
            if (!Digit())
                return WEB_E_INVALID_JSON_NUMBER;
            while (Digit())
                p++;
        }
        if ((Peek() | 32) == 'e')
        {
            p++;
            if (Peek() == '+' || Peek() == '-')
                p++;
            if (!Digit())
                return WEB_E_INVALID_JSON_NUMBER;
            while (Digit())
                p++;
        }

        Length = p - Start;
        if (Length >= sizeof(Small) && !(Copy = (char *)malloc(Length + 1)))
            return E_OUTOFMEMORY;
        for (i = 0; i < Length; i++)
            Copy[i] = (char)Start[i];
        Copy[Length] = 0;
        *Out = strtod(Copy, NULL);
        if (Copy != Small)
            free(Copy);
        return _finite(*Out) ? S_OK : WEB_E_INVALID_JSON_NUMBER;
    }

    HRESULT Read(IRtJsonValue **Out, INT Depth)
    {
        HRESULT hr = S_OK;

        *Out = NULL;
        if (Depth > MAX_DEPTH)
            return WEB_E_INVALID_JSON_STRING;
        Skip();
        if (Peek() == '{')
        {
            Ptr<Members> New;

            p++;
            New.p = new Members;
            if (!New)
                return E_OUTOFMEMORY;
            if (!Take('}'))
            {
                do
                {
                    Ptr<IRtJsonValue> Value;
                    HSTRING Name = NULL;

                    hr = Text(&Name);
                    if (SUCCEEDED(hr) && !Take(':'))
                        hr = WEB_E_INVALID_JSON_STRING;
                    if (SUCCEEDED(hr))
                        hr = Read(&Value, Depth + 1);
                    if (SUCCEEDED(hr))
                        hr = New->SetNamedValue(Name, Value);
                    WindowsDeleteString(Name);
                }
                while (SUCCEEDED(hr) && Take(','));
                if (SUCCEEDED(hr) && !Take('}'))
                    hr = WEB_E_INVALID_JSON_STRING;
            }
            return FAILED(hr) ? hr : New->QueryInterface(ID_Value, (void **)Out);
        }
        if (Peek() == '[')
        {
            Ptr<Array> New;

            p++;
            New.p = new Array;
            if (!New)
                return E_OUTOFMEMORY;
            if (!Take(']'))
            {
                do
                {
                    Ptr<IRtJsonValue> Value;

                    hr = Read(&Value, Depth + 1);
                    if (SUCCEEDED(hr))
                        hr = New->Append(Value);
                }
                while (SUCCEEDED(hr) && Take(','));
                if (SUCCEEDED(hr) && !Take(']'))
                    hr = WEB_E_INVALID_JSON_STRING;
            }
            return FAILED(hr) ? hr : New->QueryInterface(ID_Value, (void **)Out);
        }
        if (Peek() == '"')
        {
            HSTRING Content = NULL;

            hr = Text(&Content);
            if (FAILED(hr))
                return hr;
            *Out = new Value(KindString, 0, Content);
            if (!*Out)
                WindowsDeleteString(Content);
        }
        else if (Word(L"null"))
            *Out = new Value(KindNull);
        else if (Word(L"true"))
            *Out = new Value(KindBoolean, 1);
        else if (Word(L"false"))
            *Out = new Value(KindBoolean, 0);
        else
        {
            double Content;

            hr = Number(&Content);
            if (FAILED(hr))
                return hr;
            *Out = new Value(KindNumber, Content);
        }
        return *Out ? S_OK : E_OUTOFMEMORY;
    }
};

static HRESULT Read(HSTRING From, IRtJsonValue **Out)
{
    Reader Text(From);
    HRESULT hr;

    if (!Out)
        return E_POINTER;
    hr = Text.Read(Out, 0);
    if (FAILED(hr))
        return hr;
    Text.Skip();
    if (Text.p == Text.End)
        return S_OK;
    (*Out)->Release();
    *Out = NULL;
    return WEB_E_INVALID_JSON_STRING;
}

/* Text that holds something else than asked for counts as wrong text */
template<class T> static HRESULT Read(HSTRING From, T **Out, REFIID Id)
{
    Ptr<IRtJsonValue> Value;
    HRESULT hr;

    if (!Out)
        return E_POINTER;
    *Out = NULL;
    hr = Read(From, &Value);
    if (SUCCEEDED(hr) && FAILED(Value->QueryInterface(Id, (void **)Out)))
        hr = WEB_E_INVALID_JSON_STRING;
    return hr;
}

static HRESULT Tried(HRESULT hr, boolean *Worked)
{
    if (!Worked)
        return E_POINTER;
    *Worked = SUCCEEDED(hr);
    return hr == E_POINTER || hr == E_OUTOFMEMORY ? hr : S_OK;
}

/* THE CLASSES ***************************************************************/

/* JsonArray and JsonObject */
template<class Made, class Interface> class ListFactory : public Object, public IActivationFactory,
                                                           public IRtParser<Interface>
{
    const GUID &Own, &Statics;
    PCWSTR Name;

    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, IID_IActivationFactory))
            return static_cast<IActivationFactory *>(this);
        return Is(Id, Statics) ? static_cast<IRtParser<Interface> *>(this) : NULL;
    }

public:
    ListFactory(const GUID &Own, const GUID &Statics, PCWSTR Name) : Own(Own), Statics(Statics), Name(Name) {}
    INSPECTABLE(Name)

    STDMETHODIMP ActivateInstance(IInspectable **Out) override
    {
        if (!Out)
            return E_POINTER;
        *Out = static_cast<Interface *>(new Made);
        return *Out ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP Parse(HSTRING From, Interface **Out) override { return Read(From, Out, Own); }
    STDMETHODIMP TryParse(HSTRING From, Interface **Out, boolean *Worked) override
    {
        return Tried(Parse(From, Out), Worked);
    }
};

class ValueFactory : public Object, public IActivationFactory, public IRtValueStatics, public IRtValueStatics2
{
    void *Find(REFIID Id)
    {
        if (IsBasic(Id) || Is(Id, IID_IActivationFactory))
            return static_cast<IActivationFactory *>(this);
        if (Is(Id, ID_ValueStatics))
            return static_cast<IRtValueStatics *>(this);
        return Is(Id, ID_ValueStatics2) ? static_cast<IRtValueStatics2 *>(this) : NULL;
    }

    static HRESULT Make(IRtJsonValue **Out, INT Type, double Number = 0)
    {
        if (!Out)
            return E_POINTER;
        *Out = new Value(Type, Number);
        return *Out ? S_OK : E_OUTOFMEMORY;
    }

public:
    INSPECTABLE(CLASS_PREFIX L"JsonValue")

    STDMETHODIMP ActivateInstance(IInspectable **Out) override
    {
        /* These only come from the functions below */
        if (Out)
            *Out = NULL;
        return E_NOTIMPL;
    }
    STDMETHODIMP Parse(HSTRING From, IRtJsonValue **Out) override { return Read(From, Out); }
    STDMETHODIMP TryParse(HSTRING From, IRtJsonValue **Out, boolean *Worked) override
    {
        return Tried(Parse(From, Out), Worked);
    }
    STDMETHODIMP CreateBooleanValue(boolean From, IRtJsonValue **Out) override { return Make(Out, KindBoolean, From != 0); }
    STDMETHODIMP CreateNumberValue(double From, IRtJsonValue **Out) override
    {
        /* JSON has no way to write these */
        return _finite(From) ? Make(Out, KindNumber, From) : E_INVALIDARG;
    }
    STDMETHODIMP CreateStringValue(HSTRING From, IRtJsonValue **Out) override
    {
        HSTRING Copy;
        HRESULT hr;

        if (!Out)
            return E_POINTER;
        *Out = NULL;
        hr = WindowsDuplicateString(From, &Copy);
        if (FAILED(hr))
            return hr;
        *Out = new Value(KindString, 0, Copy);
        if (*Out)
            return S_OK;
        WindowsDeleteString(Copy);
        return E_OUTOFMEMORY;
    }
    STDMETHODIMP CreateNullValue(IRtJsonValue **Out) override { return Make(Out, KindNull); }
};

HRESULT JsonFactory(PCWSTR Name, IActivationFactory **Out)
{
    if (!wcscmp(Name, CLASS_PREFIX L"JsonObject"))
        *Out = new ListFactory<Members, IRtJsonObject>(ID_Object, ID_ObjectStatics, CLASS_PREFIX L"JsonObject");
    else if (!wcscmp(Name, CLASS_PREFIX L"JsonArray"))
        *Out = new ListFactory<Array, IRtJsonArray>(ID_Array, ID_ArrayStatics, CLASS_PREFIX L"JsonArray");
    else if (!wcscmp(Name, CLASS_PREFIX L"JsonValue"))
        *Out = new ValueFactory;
    else
        return CLASS_E_CLASSNOTAVAILABLE;
    return *Out ? S_OK : E_OUTOFMEMORY;
}
