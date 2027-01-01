/*
 * PROJECT:     PawOS app packages
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The ways into the DLL: for programs, for a double click, for the Start menu and for uninstalling
 */
#include "appx.h"
#include "object.h"
#include "resource.h"

WINE_DEFAULT_DEBUG_CHANNEL(appx);

HINSTANCE g_hInstance;

extern "C" BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        g_hInstance = hInstance;
        DisableThreadLibraryCalls(hInstance);
    }
    return TRUE;
}

/* Jobs run on threads of their own, so the DLL stays */
STDAPI DllCanUnloadNow()
{
    return S_FALSE;
}

class CFactory : public IActivationFactory
{
public:
    CFactory(LPCWSTR ClassName) : Ref(1), ClassName(ClassName) {}
    virtual ~CFactory() {}
    RUNTIME_OBJECT("Windows.Management.Deployment.PackageManager")
    void *Find(REFIID iid)
    {
        return IsBasic(iid) || IsEqualGUID(iid, FactoryId) ? static_cast<IActivationFactory *>(this) : NULL;
    }
    STDMETHOD(ActivateInstance)(IInspectable **Out)
    {
        return ClassName == L"Windows.Management.Deployment.PackageManager" ? CreatePackageManager(Out) : CreatePackageOptions(ClassName, Out);
    }

private:
    LONG Ref;
    CStringW ClassName;
};

STDAPI DllGetActivationFactory(HSTRING ClassName, IActivationFactory **Out)
{
    CStringW Name = FromH(ClassName);

    if (!Out)
        return E_POINTER;
    *Out = NULL;
    TRACE("%s\n", debugstr_w(Name));
    if (Name == L"Windows.Foundation.Uri")
        return CreateUriFactory((IUnknown **)Out);
    if (Name == L"Windows.Management.Deployment.PackageManager" || Name == L"Windows.Management.Deployment.AddPackageOptions" ||
        Name == L"Windows.Management.Deployment.StagePackageOptions" || Name == L"Windows.Management.Deployment.RegisterPackageOptions")
    {
        *Out = new CFactory(Name);
        return S_OK;
    }
    return CLASS_E_CLASSNOTAVAILABLE;
}

static int Say(HWND Owner, UINT Flags, UINT Id, LPCWSTR One, LPCWSTR Two = L"")
{
    CStringW Format, Text, Title;
    Format.LoadString(g_hInstance, Id);
    Title.LoadString(g_hInstance, IDS_TITLE);
    Text.Format(Format, One, Two);
    return MessageBoxW(Owner, Text, Title, Flags);
}

static void Wait(HWND Owner, const Job &What, JobResult &Result)
{
    HCURSOR Old = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    HRESULT Init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    RunJob(What, Result, NULL, NULL);
    if (SUCCEEDED(Init))
        CoUninitialize();
    SetCursor(Old);
}

/* rundll32 appxdeploymentclient.dll,StartPackage family!app */
EXTERN_C void WINAPI StartPackageW(HWND Owner, HINSTANCE, LPWSTR Line, int Show)
{
    CStringW Id = Line;
    Id.Trim(L" \"");
    HRESULT Init = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    HRESULT hr = StartPackagedApp(Id, Show);
    if (FAILED(hr))
    {
        CStringW Code;
        Code.Format(L"0x%08lx", hr);
        Say(Owner, MB_ICONERROR, IDS_CANT_START, Id, Code);
    }
    if (SUCCEEDED(Init))
        CoUninitialize();
}

/* rundll32 appxdeploymentclient.dll,RemovePackage [/quiet] full name */
EXTERN_C void WINAPI RemovePackageW(HWND Owner, HINSTANCE, LPWSTR Line, int)
{
    CStringW Name = Line;
    PackageRecord Record;
    Job What;
    JobResult Result;
    BOOL Quiet = !_wcsnicmp(Name, L"/quiet ", 7);

    if (Quiet)
        Name = Name.Mid(7);
    Name.Trim(L" \"");
    CStringW Title = LoadPackage(Name, Record) && _wcsnicmp(Record.DisplayName, L"ms-resource:", 12) ? Record.DisplayName : Name;
    if (!Quiet && Say(Owner, MB_ICONQUESTION | MB_YESNO, IDS_ASK_REMOVE, Title) != IDYES)
        return;
    What.Kind = JOB_REMOVE;
    What.Source = Name;
    What.AnyVersion = FALSE;
    Wait(Owner, What, Result);
    if (FAILED(Result.hr) && !Quiet)
        Say(Owner, MB_ICONERROR, IDS_CANT_REMOVE, Title, Result.Text);
}

/* A double click on a package: rundll32 appxdeploymentclient.dll,InstallPackage [/quiet] file */
EXTERN_C void WINAPI InstallPackageW(HWND Owner, HINSTANCE, LPWSTR Line, int)
{
    CStringW Path = Line;
    Job What;
    JobResult Result;
    BOOL Quiet = !_wcsnicmp(Path, L"/quiet ", 7);

    if (Quiet)
        Path = Path.Mid(7);
    Path.Trim(L" \"");
    if (!Quiet && Say(Owner, MB_ICONQUESTION | MB_YESNO, IDS_ASK_INSTALL, Path.Mid(Path.ReverseFind('\\') + 1)) != IDYES)
        return;
    What.Kind = JOB_ADD;
    What.Source = Path;
    What.AnyVersion = TRUE;
    Wait(Owner, What, Result);
    if (Quiet)
        return;
    if (FAILED(Result.hr))
        Say(Owner, MB_ICONERROR, IDS_CANT_INSTALL, Path.Mid(Path.ReverseFind('\\') + 1), Result.Text);
    else
        Say(Owner, MB_ICONINFORMATION, IDS_INSTALLED, Path.Mid(Path.ReverseFind('\\') + 1));
}
