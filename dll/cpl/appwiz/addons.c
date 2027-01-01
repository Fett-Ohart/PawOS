/*
 * Copyright 2006-2010 Jacek Caban for CodeWeavers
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

#include "appwiz.h"

#include <stdio.h>

#ifdef HAVE_UNISTD_H
# include <unistd.h>
#endif

#include <msi.h>
#include <wincrypt.h>

#define GECKO_VERSION "2.40"

#ifdef __i386__
#define ARCH_STRING "x86"
#define GECKO_SHA "1a29d17435a52b7663cea6f30a0771f74097962b07031947719bb7b46057d302"
#define GECKO_URL L"https://dl.winehq.org/wine/wine-gecko/2.40/wine_gecko-2.40-x86.msi"
#elif defined(__x86_64__)
#define ARCH_STRING "x86_64"
#define GECKO_SHA "c3e28988e7d92221596fc4c569d10eb4dd2ca64b9f4970bf77e791f5dd8c9230"
#define GECKO_URL L"https://dl.winehq.org/wine/wine-gecko/2.40/wine_gecko-2.40-x86_64.msi"
#else
#define ARCH_STRING ""
#define GECKO_SHA "???"
#define GECKO_URL L""
#endif

/* mscoree asks for exactly this version (WINE_MONO_VERSION). One package serves 32-bit and 64-bit programs. */
#define MONO_VERSION "9.4.0"
#define MONO_SHA "cf6173ae94b79e9de13d9a74cdb2560a886fc3d271f9489acb1cfdbd961cacb2"
#define MONO_URL L"https://dl.winehq.org/wine/wine-mono/9.4.0/wine-mono-9.4.0-x86.msi"

typedef struct {
    const char *version;
    const char *file_name;
    const char *sha;
    const char *config_key;
    const char *dir_config_key;
    LPCWSTR dialog_template;
    LPCWSTR url;
} addon_info_t;

static const addon_info_t addons_info[] = {
    {
        GECKO_VERSION,
        "wine_gecko-" GECKO_VERSION "-" ARCH_STRING ".msi",
        GECKO_SHA,
        "MSHTML",
        "GeckoCabDir",
        MAKEINTRESOURCEW(ID_DWL_GECKO_DIALOG),
        GECKO_URL
    },
    {
        MONO_VERSION,
        "wine-mono-" MONO_VERSION "-x86.msi",
        MONO_SHA,
        "Mono",
        "MonoCabDir",
        MAKEINTRESOURCEW(ID_DWL_MONO_DIALOG),
        MONO_URL
    }
};

static const addon_info_t *addon;

static HWND install_dialog = NULL;
static CRITICAL_SECTION csLock;
static IBinding *download_binding = NULL;

/* SHA-256 of the downloaded file against the one we know */
static BOOL sha_check(const WCHAR *file_name)
{
    HCRYPTPROV prov;
    HCRYPTHASH hash;
    HANDLE file;
    BYTE sha[32], *data;
    char buf[2*sizeof(sha)+1];
    DWORD size, i;
    BOOL ret = FALSE;

    file = CreateFileW(file_name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if(file == INVALID_HANDLE_VALUE)
        return FALSE;

    data = heap_alloc(0x10000);
    if(data && CryptAcquireContextW(&prov, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if(CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
            while((ret = ReadFile(file, data, 0x10000, &size, NULL)) && size) {
                if(!(ret = CryptHashData(hash, data, size, 0)))
                    break;
            }

            size = sizeof(sha);
            ret = ret && CryptGetHashParam(hash, HP_HASHVAL, sha, &size, 0);
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(prov, 0);
    }
    heap_free(data);
    CloseHandle(file);

    if(!ret) {
        ERR("Could not check %s: %u\n", debugstr_w(file_name), GetLastError());
        return FALSE;
    }

    for(i=0; i < sizeof(sha); i++)
        sprintf(buf + i*2, "%02x", sha[i]);

    if(strcmp(buf, addon->sha)) {
        WARN("Got %s, expected %s\n", buf, addon->sha);
        return FALSE;
    }

    return TRUE;
}

/* Set while the package is being installed: closing the window then would stop it halfway */
static LONG installing;

static void set_status(DWORD id)
{
    HWND status = GetDlgItem(install_dialog, ID_DWL_STATUS);
    WCHAR buf[64];

    LoadStringW(hApplet, id, buf, sizeof(buf)/sizeof(WCHAR));
    SendMessageW(status, WM_SETTEXT, 0, (LPARAM)buf);
}

enum install_res {
    INSTALL_OK = 0,
    INSTALL_FAILED,
    INSTALL_NEXT,
};

static enum install_res install_file(const WCHAR *file_name)
{
    ULONG res;

    res = MsiInstallProductW(file_name, NULL);
    if(res != ERROR_SUCCESS) {
        ERR("MsiInstallProduct failed: %u\n", res);
        return INSTALL_FAILED;
    }

    return INSTALL_OK;
}

static enum install_res install_from_unix_file(const char *dir, const char *subdir, const char *file_name)
{
    LPWSTR dos_file_name;
    char *file_path;
    int fd, len;
    enum install_res ret;
    UINT res;

    len = strlen(dir);
    file_path = heap_alloc(len+strlen(subdir)+strlen(file_name)+3);
    if(!file_path)
        return INSTALL_FAILED;

    memcpy(file_path, dir, len);
    if(len && file_path[len-1] != '/' && file_path[len-1] != '\\')
        file_path[len++] = '/';
    if(*subdir) {
        strcpy(file_path+len, subdir);
        len += strlen(subdir);
        file_path[len++] = '/';
    }
    strcpy(file_path+len, file_name);

    fd = _open(file_path, O_RDONLY);
    if(fd == -1) {
        TRACE("%s not found\n", debugstr_a(file_path));
        heap_free(file_path);
        return INSTALL_NEXT;
    }

    _close(fd);

    WARN("Could not get wine_get_dos_file_name function, calling install_cab directly.\n");
    res = MultiByteToWideChar( CP_ACP, 0, file_path, -1, 0, 0);
    dos_file_name = heap_alloc (res*sizeof(WCHAR));
    MultiByteToWideChar( CP_ACP, 0, file_path, -1, dos_file_name, res);

    heap_free(file_path);

    ret = install_file(dos_file_name);

    heap_free(dos_file_name);
    return ret;
}

static enum install_res install_from_registered_dir(void)
{
    char *package_dir, key[64];
    DWORD res, type, size = MAX_PATH;
    enum install_res ret;

    sprintf(key, "Software\\Wine\\%s", addon->config_key);
    package_dir = heap_alloc(size);

    res = RegGetValueA(HKEY_CURRENT_USER, key, addon->dir_config_key, RRF_RT_ANY, &type, (PBYTE)package_dir, &size);
    if(res == ERROR_MORE_DATA) {
        package_dir = heap_realloc(package_dir, size);
        res = RegGetValueA(HKEY_CURRENT_USER, key, addon->dir_config_key, RRF_RT_ANY, &type, (PBYTE)package_dir, &size);
    }

    if(res != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) {
        /* No folder given: download it */
        heap_free(package_dir);
        return INSTALL_NEXT;
    }

    if (type == REG_EXPAND_SZ)
    {
        size = ExpandEnvironmentStringsA(package_dir, NULL, 0);
        if (size)
        {
            char* buf = heap_alloc(size);
            ExpandEnvironmentStringsA(package_dir, buf, size);
            heap_free(package_dir);
            package_dir = buf;
        }
    }

    TRACE("Trying %s/%s\n", debugstr_a(package_dir), debugstr_a(addon->file_name));

    ret = install_from_unix_file(package_dir, "", addon->file_name);

    heap_free(package_dir);
    return ret;
}

static HRESULT WINAPI InstallCallback_QueryInterface(IBindStatusCallback *iface,
        REFIID riid, void **ppv)
{
    if(IsEqualGUID(&IID_IUnknown, riid) || IsEqualGUID(&IID_IBindStatusCallback, riid)) {
        *ppv = iface;
        return S_OK;
    }

    return E_INVALIDARG;
}

static ULONG WINAPI InstallCallback_AddRef(IBindStatusCallback *iface)
{
    return 2;
}

static ULONG WINAPI InstallCallback_Release(IBindStatusCallback *iface)
{
    return 1;
}

static HRESULT WINAPI InstallCallback_OnStartBinding(IBindStatusCallback *iface,
        DWORD dwReserved, IBinding *pib)
{
    set_status(IDS_DOWNLOADING);

    IBinding_AddRef(pib);

    EnterCriticalSection(&csLock);
    download_binding = pib;
    LeaveCriticalSection(&csLock);

    return S_OK;
}

static HRESULT WINAPI InstallCallback_GetPriority(IBindStatusCallback *iface,
        LONG *pnPriority)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI InstallCallback_OnLowResource(IBindStatusCallback *iface,
       DWORD dwReserved)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI InstallCallback_OnProgress(IBindStatusCallback *iface, ULONG ulProgress,
        ULONG ulProgressMax, ULONG ulStatusCode, LPCWSTR szStatusText)
{
    HWND progress = GetDlgItem(install_dialog, ID_DWL_PROGRESS);

    if(ulProgressMax)
        SendMessageW(progress, PBM_SETRANGE32, 0, ulProgressMax);
    if(ulProgress)
        SendMessageW(progress, PBM_SETPOS, ulProgress, 0);

    return S_OK;
}

static HRESULT WINAPI InstallCallback_OnStopBinding(IBindStatusCallback *iface,
        HRESULT hresult, LPCWSTR szError)
{
    HWND progress;

    EnterCriticalSection(&csLock);
    if(download_binding) {
        IBinding_Release(download_binding);
        download_binding = NULL;
    }
    LeaveCriticalSection(&csLock);

    if(FAILED(hresult)) {
        if(hresult == E_ABORT)
            TRACE("Binding aborted\n");
        else
            ERR("Binding failed %08x\n", hresult);
        return S_OK;
    }

    set_status(IDS_INSTALLING);

    /* Nobody knows how long this takes, so the bar just keeps moving */
    progress = GetDlgItem(install_dialog, ID_DWL_PROGRESS);
    SetWindowLongPtrW(progress, GWL_STYLE, GetWindowLongPtrW(progress, GWL_STYLE) | PBS_MARQUEE);
    SendMessageW(progress, PBM_SETMARQUEE, TRUE, 50);
    return S_OK;
}

static HRESULT WINAPI InstallCallback_GetBindInfo(IBindStatusCallback *iface,
        DWORD* grfBINDF, BINDINFO* pbindinfo)
{
    return E_NOTIMPL;
}

static HRESULT WINAPI InstallCallback_OnDataAvailable(IBindStatusCallback *iface, DWORD grfBSCF,
        DWORD dwSize, FORMATETC* pformatetc, STGMEDIUM* pstgmed)
{
    ERR("\n");
    return E_NOTIMPL;
}

static HRESULT WINAPI InstallCallback_OnObjectAvailable(IBindStatusCallback *iface,
        REFIID riid, IUnknown* punk)
{
    ERR("\n");
    return E_NOTIMPL;
}

static const IBindStatusCallbackVtbl InstallCallbackVtbl = {
    InstallCallback_QueryInterface,
    InstallCallback_AddRef,
    InstallCallback_Release,
    InstallCallback_OnStartBinding,
    InstallCallback_GetPriority,
    InstallCallback_OnLowResource,
    InstallCallback_OnProgress,
    InstallCallback_OnStopBinding,
    InstallCallback_GetBindInfo,
    InstallCallback_OnDataAvailable,
    InstallCallback_OnObjectAvailable
};

static IBindStatusCallback InstallCallback = { &InstallCallbackVtbl };

static DWORD WINAPI download_proc(PVOID arg)
{
    WCHAR message[256];
    WCHAR tmp_dir[MAX_PATH], tmp_file[MAX_PATH];
    HRESULT hres, hrCoInit;

    hrCoInit = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    GetTempPathW(sizeof(tmp_dir)/sizeof(WCHAR), tmp_dir);
    GetTempFileNameW(tmp_dir, NULL, 0, tmp_file);

    TRACE("using temp file %s\n", debugstr_w(tmp_file));

    hres = URLDownloadToFileW(NULL, addon->url, tmp_file, 0, &InstallCallback);
    if(FAILED(hres)) {
        if (LoadStringW(hApplet, IDS_DWL_FAILED, message, sizeof(message) / sizeof(WCHAR))) {
            /* If the user aborted the download, DO NOT display the message box */
            if (hres == E_ABORT) {
                TRACE("Downloading of the package aborted!\n");
            } else {
                MessageBoxW(NULL, message, NULL, MB_ICONERROR);
            }
        }
        ERR("URLDownloadToFile failed: %08x\n", hres);
    } else {
        if(sha_check(tmp_file)) {
            InterlockedExchange(&installing, TRUE);
            EnableWindow(GetDlgItem(install_dialog, IDCANCEL), FALSE);
            install_file(tmp_file);
            InterlockedExchange(&installing, FALSE);
        }else {
            if(LoadStringW(hApplet, IDS_INVALID_SHA, message, sizeof(message)/sizeof(WCHAR))) {
                MessageBoxW(NULL, message, NULL, MB_ICONERROR);
            }
        }
    }

    DeleteFileW(tmp_file);
    PostMessageW(install_dialog, WM_COMMAND, IDCANCEL, 0);

    if (SUCCEEDED(hrCoInit))
        CoUninitialize();

    return 0;
}

static INT_PTR CALLBACK installer_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    HWND hwndProgress, hwndInstallButton, hwndStatus;
    RECT rcStatus, rcProgress;
    switch(msg) {
    case WM_INITDIALOG:
        hwndProgress = GetDlgItem(hwnd, ID_DWL_PROGRESS);

        /* CORE-5737: Move focus before SW_HIDE */
        if (hwndProgress == GetFocus())
            SendMessageW(hwnd, WM_NEXTDLGCTL, 0, FALSE);

        ShowWindow(hwndProgress, SW_HIDE);
        install_dialog = hwnd;
        return TRUE;

    case WM_NOTIFY:
        break;

    case WM_COMMAND:
        switch(wParam) {
        case IDCANCEL:
            if (installing)
                return FALSE;

            EnterCriticalSection(&csLock);
            if(download_binding) {
                IBinding_Abort(download_binding);
            }
            else {
                EndDialog(hwnd, 0);
            }
            LeaveCriticalSection(&csLock);
            return FALSE;

        case ID_DWL_INSTALL:
            /* The long text above reaches over the bar and would paint on it */
            hwndStatus = GetDlgItem(hwnd, ID_DWL_STATUS);
            hwndProgress = GetDlgItem(hwnd, ID_DWL_PROGRESS);
            GetWindowRect(hwndStatus, &rcStatus);
            GetWindowRect(hwndProgress, &rcProgress);
            SetWindowPos(hwndStatus, NULL, 0, 0, rcStatus.right - rcStatus.left,
                         rcProgress.top - rcStatus.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(hwndProgress, SW_SHOW);

            /* CORE-17550: Never leave focus on a disabled control (Old/New/Thing p.228) */
            hwndInstallButton = GetDlgItem(hwnd, ID_DWL_INSTALL);
            if (hwndInstallButton == GetFocus())
            {
                SendMessageW(hwnd, WM_NEXTDLGCTL, 0, FALSE);
            }
            EnableWindow(hwndInstallButton, FALSE);

            CloseHandle( CreateThread(NULL, 0, download_proc, NULL, 0, NULL));
            return FALSE;
        }
    }

    return FALSE;
}

BOOL install_addon(addon_t addon_type, HWND hwnd_parent)
{

    if(!*ARCH_STRING)
        return FALSE;

    addon = addons_info + addon_type;

    InitializeCriticalSection(&csLock);

    /*
     * Try to find addon .msi file in following order:
     * - directory stored in $dir_config_key value of HKCU/Wine/Software/$config_key key
     * - download the package
     */
    if (install_from_registered_dir() == INSTALL_NEXT)
        DialogBoxW(hApplet, addon->dialog_template, hwnd_parent, installer_proc);

    DeleteCriticalSection(&csLock);

    return TRUE;
}
