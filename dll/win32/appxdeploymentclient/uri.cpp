/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Windows.Foundation.Uri, the way programs name a package file
 */
#include "appx.h"
#include "object.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

class CUri : public IUriRuntimeClass
{
public:
    CUri(IUri *Uri, LPCWSTR Raw) : Ref(1), Uri(Uri), Raw(Raw) {}
    virtual ~CUri() {}
    RUNTIME_OBJECT("Windows.Foundation.Uri")
    void *Find(REFIID iid)
    {
        return IsBasic(iid) || IsEqualGUID(iid, WIID_IUriRuntimeClass) ? static_cast<IUriRuntimeClass *>(this) : NULL;
    }
    HRESULT Part(Uri_PROPERTY Which, void **Out)
    {
        CComBSTR Text;
        HRESULT hr = Uri->GetPropertyBSTR(Which, &Text, 0);
        return FAILED(hr) ? hr : ToH(Text.m_str ? Text.m_str : L"", Out);
    }
    STDMETHOD(AbsoluteUri)(void **Out) { return Part(Uri_PROPERTY_ABSOLUTE_URI, Out); }
    STDMETHOD(DisplayUri)(void **Out) { return Part(Uri_PROPERTY_DISPLAY_URI, Out); }
    STDMETHOD(Domain)(void **Out) { return Part(Uri_PROPERTY_DOMAIN, Out); }
    STDMETHOD(Extension)(void **Out) { return Part(Uri_PROPERTY_EXTENSION, Out); }
    STDMETHOD(Fragment)(void **Out) { return Part(Uri_PROPERTY_FRAGMENT, Out); }
    STDMETHOD(Host)(void **Out) { return Part(Uri_PROPERTY_HOST, Out); }
    STDMETHOD(Password)(void **Out) { return Part(Uri_PROPERTY_PASSWORD, Out); }
    STDMETHOD(Path)(void **Out) { return Part(Uri_PROPERTY_PATH, Out); }
    STDMETHOD(Query)(void **Out) { return Part(Uri_PROPERTY_QUERY, Out); }
    STDMETHOD(RawUri)(void **Out) { return ToH(Raw, Out); }
    STDMETHOD(SchemeName)(void **Out) { return Part(Uri_PROPERTY_SCHEME_NAME, Out); }
    STDMETHOD(UserName)(void **Out) { return Part(Uri_PROPERTY_USER_NAME, Out); }
    STDMETHOD(Port)(INT32 *Out)
    {
        DWORD Value = 0;
        Uri->GetPort(&Value);
        *Out = Value;
        return S_OK;
    }
    STDMETHOD(Suspicious)(boolean *Out) { *Out = FALSE; return S_OK; }
    STDMETHOD(Equals)(void *Other, boolean *Out)
    {
        *Out = Other && !UriText(Other).Compare(UriText(static_cast<IUriRuntimeClass *>(this)));
        return S_OK;
    }

private:
    LONG Ref;
    CComPtr<IUri> Uri;
    CStringW Raw;
};

/* What a Uri object of anybody's says */
CStringW UriText(void *Object)
{
    CComPtr<IUriRuntimeClass> Uri;
    void *Text = NULL;
    CStringW Out;
    if (!Object || FAILED(((IUnknown *)Object)->QueryInterface(WIID_IUriRuntimeClass, (void **)&Uri)))
        return Out;
    if (SUCCEEDED(Uri->AbsoluteUri(&Text)))
        Out = FromH(Text);
    WindowsDeleteString((HSTRING)Text);
    return Out;
}

class CUriFactory : public IActivationFactory, public IUriRuntimeClassFactory
{
public:
    CUriFactory() : Ref(1) {}
    virtual ~CUriFactory() {}
    RUNTIME_OBJECT("Windows.Foundation.Uri")
    void *Find(REFIID iid)
    {
        if (IsEqualGUID(iid, WIID_IUriRuntimeClassFactory))
            return static_cast<IUriRuntimeClassFactory *>(this);
        return IsBasic(iid) || IsEqualGUID(iid, FactoryId) ? static_cast<IActivationFactory *>(this) : NULL;
    }
    STDMETHOD(ActivateInstance)(IInspectable **Out) { *Out = NULL; return E_NOTIMPL; }
    STDMETHOD(CreateUri)(void *Text, void **Out)
    {
        CComPtr<IUri> Uri;
        CStringW Raw = FromH(Text);
        *Out = NULL;
        HRESULT hr = ::CreateUri(Raw, Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME | Uri_CREATE_CANONICALIZE, 0, &Uri);
        if (FAILED(hr))
            return hr;
        *Out = static_cast<IUriRuntimeClass *>(new CUri(Uri, Raw));
        return S_OK;
    }
    STDMETHOD(CreateWithRelativeUri)(void *Base, void *Relative, void **Out)
    {
        CComPtr<IUri> First, Uri;
        *Out = NULL;
        HRESULT hr = ::CreateUri(FromH(Base), Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME, 0, &First);
        if (SUCCEEDED(hr))
            hr = CoInternetCombineUrlEx(First, FromH(Relative), 0, &Uri, 0);
        if (FAILED(hr))
            return hr;
        *Out = static_cast<IUriRuntimeClass *>(new CUri(Uri, FromH(Relative)));
        return S_OK;
    }

private:
    LONG Ref;
};

HRESULT CreateUriFactory(IUnknown **Out)
{
    *Out = static_cast<IActivationFactory *>(new CUriFactory);
    return S_OK;
}
