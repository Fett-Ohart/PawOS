#pragma once

#include <atlcoll.h>

/* What an installed program is called and where it lies, noted before it is uninstalled */
struct CLeftovers
{
    CLeftovers(CInstalledApplicationInfo &Info, UINT KeyInfo);

    /* Afterwards. Shows what stayed and offers to clean it up, or nothing if all is clean or it is still installed */
    void Offer(HWND hwndOwner);

private:
    struct CItem
    {
        CStringW Path;
        enum KIND { PROGRAM, SHORTCUT, SETTINGS, REGISTRY } Kind;
        HKEY hRoot;
        REGSAM Sam;
        ULONGLONG Size;
    };

    CStringW m_Title, m_Key, m_Publisher, m_Folder;
    CAtlArray<CStringW> m_Names;
    UINT m_KeyInfo;
    CAtlArray<CStringW> m_Kept;
    CAtlArray<CItem> m_Items;
    CAtlArray<CStringW> m_Placed;

    void AddName(LPCWSTR Name);
    BOOL ReadOthers();
    void AddFolder(CStringW Path, CItem::KIND Kind);
    void AddFile(CStringW Path, CItem::KIND Kind);
    void AddPlaced();
    void AddKey(HKEY hRoot, REGSAM Sam, CStringW Path);
    void Search();
    void Remove(HWND hwnd, const CItem &Item, CStringW &Failed);

    static INT_PTR CALLBACK DialogProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam);
};

/* Runs an uninstaller and waits for it and for everything it starts. Many copy themselves and go on from there */
BOOL RunUninstaller(HWND hwndOwner, const CStringW &Command);

/* What pawshelf.exe noted when the program was installed. A folder has a backslash at its end */
void ReadPlaced(LPCWSTR Key, CAtlArray<CStringW> &Placed);
