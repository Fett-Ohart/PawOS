/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A small tree of an XML file
 */
#include "appx.h"
#include <initguid.h>
#include <xmllite.h>

CXml::~CXml()
{
    for (size_t i = 0; i < Children.GetCount(); i++)
        delete Children[i];
}

LPCWSTR CXml::Attr(LPCWSTR Name) const
{
    for (size_t i = 0; i < AttrNames.GetCount(); i++)
        if (AttrNames[i] == Name)
            return AttrValues[i];
    return L"";
}

CXml *CXml::Child(LPCWSTR Name) const
{
    for (size_t i = 0; i < Children.GetCount(); i++)
        if (Children[i]->Name == Name)
            return Children[i];
    return NULL;
}

CStringW CXml::ChildText(LPCWSTR Name) const
{
    CXml *Found = Child(Name);
    return Found ? Found->Text : CStringW();
}

HRESULT CXml::Parse(const CBytes &Data, CXml **Root)
{
    CComPtr<IStream> Stream;
    CComPtr<IXmlReader> Reader;
    CArray<CXml *> Stack;
    CXml *Top = NULL;
    XmlNodeType Type;
    HRESULT hr;

    *Root = NULL;
    Stream.Attach(SHCreateMemStream(Data.GetData(), (UINT)Data.GetCount()));
    if (!Stream)
        return E_OUTOFMEMORY;
    if (FAILED(hr = CreateXmlReader(IID_IXmlReader, (void **)&Reader, NULL)) || FAILED(hr = Reader->SetInput(Stream)))
        return hr;

    while ((hr = Reader->Read(&Type)) == S_OK)
    {
        LPCWSTR Value;
        if (Type == XmlNodeType_Element)
        {
            BOOL Empty = Reader->IsEmptyElement();
            CXml *Node = new CXml;
            if (Stack.GetCount())
                Stack[Stack.GetCount() - 1]->Children.Add(Node);
            else if (!Top)
                Top = Node;
            else
            {
                delete Node;
                hr = E_INVALIDARG;
                break;
            }
            if (SUCCEEDED(Reader->GetLocalName(&Value, NULL)))
                Node->Name = Value;
            for (HRESULT Next = Reader->MoveToFirstAttribute(); Next == S_OK; Next = Reader->MoveToNextAttribute())
            {
                LPCWSTR Prefix = NULL, Name = NULL;
                Value = NULL;
                Reader->GetPrefix(&Prefix, NULL);
                if (Prefix && !wcscmp(Prefix, L"xmlns"))
                    continue;
                if (SUCCEEDED(Reader->GetLocalName(&Name, NULL)) && Name)
                {
                    Node->AttrNames.Add(Name);
                    Reader->GetValue(&Value, NULL);
                    Node->AttrValues.Add(Value ? Value : L"");
                }
            }
            if (!Empty)
                Stack.Add(Node);
            if (Stack.GetCount() > 64)
            {
                hr = E_INVALIDARG;
                break;
            }
        }
        else if (Type == XmlNodeType_EndElement)
        {
            if (Stack.GetCount())
                Stack.RemoveAt(Stack.GetCount() - 1);
        }
        else if ((Type == XmlNodeType_Text || Type == XmlNodeType_CDATA) && Stack.GetCount())
        {
            if (SUCCEEDED(Reader->GetValue(&Value, NULL)) && Value)
                Stack[Stack.GetCount() - 1]->Text += Value;
        }
    }
    if (FAILED(hr) || !Top || Stack.GetCount())
    {
        delete Top;
        return FAILED(hr) ? hr : E_INVALIDARG;
    }
    *Root = Top;
    return S_OK;
}
