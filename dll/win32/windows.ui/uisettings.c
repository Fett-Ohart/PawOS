/*
 * Windows.UI.ViewManagement.UISettings: the colors and settings of the desktop, the way newer programs
 * ask for them. Programs made with Qt 6 (Mod Organizer 2 is one) don't start without it.
 *
 * Based on Wine's dlls/windows.ui (9.0), Copyright (C) 2023 Mohamad Al-Jaf
 * PawOS: the answers come from the desktop theme in use
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <stdarg.h>
#include <stdlib.h>
#include <wchar.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winreg.h>
#include <winstring.h>
#include <initguid.h>
#include <objidl.h>
#include <activation.h>
#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(ui);

/* From Wine's windows.ui.viewmanagement.idl. Only what's needed is written out here. */
DEFINE_GUID(IID_IUISettings,  0x85361600, 0x1c63, 0x4627, 0xbc, 0xb1, 0x3a, 0x89, 0xe0, 0xbc, 0x9c, 0x55);
DEFINE_GUID(IID_IUISettings2, 0xbad82401, 0x2721, 0x44f9, 0xbb, 0x91, 0x2b, 0xb2, 0x28, 0xbe, 0x44, 0x2f);
DEFINE_GUID(IID_IUISettings3, 0x03021be4, 0x5254, 0x4781, 0x81, 0x94, 0x51, 0x68, 0xf7, 0xd0, 0x6d, 0x7b);

typedef struct { BYTE A, R, G, B; } UIColor;
typedef struct { FLOAT Width, Height; } UISize;
typedef struct { INT64 value; } EventToken;

enum { Background, Foreground, AccentDark3, AccentDark2, AccentDark1, Accent, AccentLight1, AccentLight2, AccentLight3 };

/* The three interfaces of one object, each a table with the functions every WinRT object has first */
typedef struct UISETTINGS
{
    const void *Vtbl[3];
    LONG Ref;
} UISETTINGS;

typedef struct
{
    HRESULT (WINAPI *QueryInterface)(void *, REFIID, void **);
    ULONG (WINAPI *AddRef)(void *);
    ULONG (WINAPI *Release)(void *);
    HRESULT (WINAPI *GetIids)(void *, ULONG *, IID **);
    HRESULT (WINAPI *GetRuntimeClassName)(void *, HSTRING *);
    HRESULT (WINAPI *GetTrustLevel)(void *, TrustLevel *);
} INSPECTABLE_FUNCTIONS;

static const WCHAR ClassName[] = L"Windows.UI.ViewManagement.UISettings";

static HRESULT Settings_QueryInterface(UISETTINGS *This, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    *out = NULL;

    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IUISettings))
        *out = &This->Vtbl[0];
    else if (IsEqualGUID(iid, &IID_IUISettings2))
        *out = &This->Vtbl[1];
    else if (IsEqualGUID(iid, &IID_IUISettings3))
        *out = &This->Vtbl[2];

    if (!*out)
    {
        FIXME("%s not implemented\n", debugstr_guid(iid));
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&This->Ref);
    return S_OK;
}

static ULONG Settings_Release(UISETTINGS *This)
{
    ULONG Ref = InterlockedDecrement(&This->Ref);

    if (!Ref)
        free(This);
    return Ref;
}

#define COMMON_FUNCTIONS(n) \
static HRESULT WINAPI Settings##n##_QueryInterface(void *iface, REFIID iid, void **out) \
{ return Settings_QueryInterface(CONTAINING_RECORD(iface, UISETTINGS, Vtbl[n]), iid, out); } \
static ULONG WINAPI Settings##n##_AddRef(void *iface) \
{ return InterlockedIncrement(&CONTAINING_RECORD(iface, UISETTINGS, Vtbl[n])->Ref); } \
static ULONG WINAPI Settings##n##_Release(void *iface) \
{ return Settings_Release(CONTAINING_RECORD(iface, UISETTINGS, Vtbl[n])); }

COMMON_FUNCTIONS(0)
COMMON_FUNCTIONS(1)
COMMON_FUNCTIONS(2)

static HRESULT WINAPI Common_GetIids(void *iface, ULONG *count, IID **iids)
{
    FIXME("%p %p %p: stub\n", iface, count, iids);
    return E_NOTIMPL;
}

static HRESULT WINAPI Common_GetRuntimeClassName(void *iface, HSTRING *name)
{
    return WindowsCreateString(ClassName, ARRAY_SIZE(ClassName) - 1, name);
}

static HRESULT WINAPI Common_GetTrustLevel(void *iface, TrustLevel *level)
{
    *level = BaseTrust;
    return S_OK;
}

#define COMMON_TABLE(n) { Settings##n##_QueryInterface, Settings##n##_AddRef, Settings##n##_Release, \
                          Common_GetIids, Common_GetRuntimeClassName, Common_GetTrustLevel }

/* IUISettings */
static HRESULT WINAPI get_HandPreference(void *iface, INT *value)
{
    *value = 1; /* RightHanded. SM_SWAPBUTTON is about the mouse, this is about pens and touch */
    return S_OK;
}

static HRESULT Size(UISize *value, INT Width, INT Height)
{
    value->Width = (FLOAT)GetSystemMetrics(Width);
    value->Height = (FLOAT)GetSystemMetrics(Height);
    return S_OK;
}

static HRESULT WINAPI get_CursorSize(void *iface, UISize *value)
{
    return Size(value, SM_CXCURSOR, SM_CYCURSOR);
}

static HRESULT WINAPI get_ScrollBarSize(void *iface, UISize *value)
{
    return Size(value, SM_CXVSCROLL, SM_CYHSCROLL);
}

static HRESULT WINAPI get_ScrollBarArrowSize(void *iface, UISize *value)
{
    return Size(value, SM_CXHSCROLL, SM_CYVSCROLL);
}

static HRESULT WINAPI get_ScrollBarThumbBoxSize(void *iface, UISize *value)
{
    return Size(value, SM_CXHTHUMB, SM_CYVTHUMB);
}

static HRESULT WINAPI get_MessageDuration(void *iface, UINT32 *value)
{
    *value = 5; /* seconds */
    return S_OK;
}

static HRESULT WINAPI get_AnimationsEnabled(void *iface, boolean *value)
{
    ANIMATIONINFO Info = { sizeof(Info) };

    *value = !SystemParametersInfoW(SPI_GETANIMATION, sizeof(Info), &Info, 0) || Info.iMinAnimate;
    return S_OK;
}

static HRESULT WINAPI get_CaretBrowsingEnabled(void *iface, boolean *value)
{
    *value = FALSE;
    return S_OK;
}

static HRESULT WINAPI get_CaretBlinkRate(void *iface, UINT32 *value)
{
    *value = GetCaretBlinkTime();
    return S_OK;
}

static HRESULT WINAPI get_CaretWidth(void *iface, UINT32 *value)
{
    DWORD Width = 1;

    SystemParametersInfoW(SPI_GETCARETWIDTH, 0, &Width, 0);
    *value = Width;
    return S_OK;
}

static HRESULT WINAPI get_DoubleClickTime(void *iface, UINT32 *value)
{
    *value = GetDoubleClickTime();
    return S_OK;
}

static HRESULT WINAPI get_MouseHoverTime(void *iface, UINT32 *value)
{
    UINT Time = 400;

    SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &Time, 0);
    *value = Time;
    return S_OK;
}

static void ToColor(COLORREF Color, UIColor *value)
{
    value->A = 255;
    value->R = GetRValue(Color);
    value->G = GetGValue(Color);
    value->B = GetBValue(Color);
}

static HRESULT WINAPI UIElementColor(void *iface, INT element, UIColor *value)
{
    /* The first ones of UIElementType are the desktop's colors in this order */
    static const INT Colors[] =
    {
        COLOR_ACTIVECAPTION, COLOR_BACKGROUND, COLOR_3DFACE, COLOR_BTNTEXT, COLOR_CAPTIONTEXT, COLOR_GRAYTEXT,
        COLOR_HIGHLIGHT, COLOR_HIGHLIGHTTEXT, COLOR_HOTLIGHT, COLOR_INACTIVECAPTION, COLOR_INACTIVECAPTIONTEXT,
        COLOR_WINDOW, COLOR_WINDOWTEXT
    };

    if (element < 0 || element >= ARRAY_SIZE(Colors))
    {
        FIXME("element %d not implemented\n", element);
        return E_NOTIMPL;
    }
    ToColor(GetSysColor(Colors[element]), value);
    return S_OK;
}

static const struct
{
    INSPECTABLE_FUNCTIONS Common;
    HRESULT (WINAPI *HandPreference)(void *, INT *);
    HRESULT (WINAPI *Sizes[4])(void *, UISize *);
    HRESULT (WINAPI *MessageDuration)(void *, UINT32 *);
    HRESULT (WINAPI *Switches[2])(void *, boolean *);
    HRESULT (WINAPI *Numbers[4])(void *, UINT32 *);
    HRESULT (WINAPI *UIElementColor)(void *, INT, UIColor *);
} SettingsTable =
{
    COMMON_TABLE(0),
    get_HandPreference,
    { get_CursorSize, get_ScrollBarSize, get_ScrollBarArrowSize, get_ScrollBarThumbBoxSize },
    get_MessageDuration,
    { get_AnimationsEnabled, get_CaretBrowsingEnabled },
    { get_CaretBlinkRate, get_CaretWidth, get_DoubleClickTime, get_MouseHoverTime },
    UIElementColor
};

/* The news about changes. Saying no makes many programs stop, so take the wish and never call back:
 * they show the new colors after their next start. */
static HRESULT WINAPI add_Changed(void *iface, IUnknown *handler, EventToken *token)
{
    static LONG Last;

    FIXME("%p %p: changes are not reported yet\n", iface, handler);
    if (!handler || !token)
        return E_POINTER;
    token->value = InterlockedIncrement(&Last);
    return S_OK;
}

static HRESULT WINAPI remove_Changed(void *iface, EventToken token)
{
    return S_OK;
}

/* IUISettings2 */
static HRESULT WINAPI get_TextScaleFactor(void *iface, DOUBLE *value)
{
    *value = 1.0;
    return S_OK;
}

static const struct
{
    INSPECTABLE_FUNCTIONS Common;
    HRESULT (WINAPI *TextScaleFactor)(void *, DOUBLE *);
    HRESULT (WINAPI *Add)(void *, IUnknown *, EventToken *);
    HRESULT (WINAPI *Remove)(void *, EventToken);
} Settings2Table = { COMMON_TABLE(1), get_TextScaleFactor, add_Changed, remove_Changed };

/* IUISettings3 */
static BOOL IsDark(void)
{
    DWORD Light, Type, Size = sizeof(Light);
    COLORREF Window = GetSysColor(COLOR_WINDOW);
    BOOL Found = FALSE;
    HKEY Key;

    if (!RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                       0, KEY_QUERY_VALUE, &Key))
    {
        Found = !RegQueryValueExW(Key, L"AppsUseLightTheme", NULL, &Type, (BYTE *)&Light, &Size) && Type == REG_DWORD;
        RegCloseKey(Key);
    }
    if (Found)
        return !Light;

    /* Not set: go by the theme in use */
    return GetRValue(Window) * 3 + GetGValue(Window) * 6 + GetBValue(Window) < 1280;
}

static BYTE Mix(BYTE From, BYTE To, INT Percent)
{
    return (BYTE)(From + (To - From) * Percent / 100);
}

static HRESULT WINAPI GetColorValue(void *iface, INT type, UIColor *value)
{
    static const INT Percent[] = { 65, 45, 25, 0, 25, 45, 65 };
    COLORREF Color;
    BYTE To;
    INT n;

    if (type == Background || type == Foreground)
    {
        ToColor(IsDark() == (type == Background) ? RGB(0, 0, 0) : RGB(255, 255, 255), value);
        return S_OK;
    }
    if (type < AccentDark3 || type > AccentLight3)
    {
        FIXME("type %d not implemented\n", type);
        return E_INVALIDARG;
    }

    Color = GetSysColor(COLOR_HIGHLIGHT);
    To = type > Accent ? 255 : 0;
    n = Percent[type - AccentDark3];
    ToColor(RGB(Mix(GetRValue(Color), To, n), Mix(GetGValue(Color), To, n), Mix(GetBValue(Color), To, n)), value);
    return S_OK;
}

static const struct
{
    INSPECTABLE_FUNCTIONS Common;
    HRESULT (WINAPI *GetColorValue)(void *, INT, UIColor *);
    HRESULT (WINAPI *Add)(void *, IUnknown *, EventToken *);
    HRESULT (WINAPI *Remove)(void *, EventToken);
} Settings3Table = { COMMON_TABLE(2), GetColorValue, add_Changed, remove_Changed };

/* The factory: one for the whole program, never freed */
static HRESULT WINAPI Factory_QueryInterface(IActivationFactory *iface, REFIID iid, void **out)
{
    if (!out)
        return E_POINTER;
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IInspectable) ||
        IsEqualGUID(iid, &IID_IAgileObject) || IsEqualGUID(iid, &IID_IActivationFactory))
    {
        *out = iface;
        return S_OK;
    }
    FIXME("%s not implemented\n", debugstr_guid(iid));
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI Factory_AddRef(IActivationFactory *iface)
{
    return 2;
}

static ULONG WINAPI Factory_Release(IActivationFactory *iface)
{
    return 1;
}

static HRESULT WINAPI Factory_GetIids(IActivationFactory *iface, ULONG *count, IID **iids)
{
    return Common_GetIids(iface, count, iids);
}

static HRESULT WINAPI Factory_GetRuntimeClassName(IActivationFactory *iface, HSTRING *name)
{
    return Common_GetRuntimeClassName(iface, name);
}

static HRESULT WINAPI Factory_GetTrustLevel(IActivationFactory *iface, TrustLevel *level)
{
    return Common_GetTrustLevel(iface, level);
}

static HRESULT WINAPI Factory_ActivateInstance(IActivationFactory *iface, IInspectable **instance)
{
    UISETTINGS *This = calloc(1, sizeof(*This));

    *instance = NULL;
    if (!This)
        return E_OUTOFMEMORY;

    This->Vtbl[0] = &SettingsTable;
    This->Vtbl[1] = &Settings2Table;
    This->Vtbl[2] = &Settings3Table;
    This->Ref = 1;
    *instance = (IInspectable *)&This->Vtbl[0];
    return S_OK;
}

static const IActivationFactoryVtbl FactoryTable =
{
    Factory_QueryInterface,
    Factory_AddRef,
    Factory_Release,
    Factory_GetIids,
    Factory_GetRuntimeClassName,
    Factory_GetTrustLevel,
    Factory_ActivateInstance
};

static IActivationFactory Factory = { &FactoryTable };

HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
    const WCHAR *Name = WindowsGetStringRawBuffer(classid, NULL);

    if (!factory)
        return E_INVALIDARG;
    *factory = NULL;
    if (wcscmp(Name, ClassName))
    {
        FIXME("class %s not implemented\n", debugstr_w(Name));
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    *factory = &Factory;
    return S_OK;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    *out = NULL;
    return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void)
{
    /* Programs keep the factory without counting */
    return S_FALSE;
}
