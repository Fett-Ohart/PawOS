/*
 * PROJECT:     PawOS Bluetooth service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What stays when the PC is off: the paired gadgets and their keys. Only the system and administrators can read them
 */
#include "bthserv.h"
#include <sddl.h>

#define PLACE "SYSTEM\\CurrentControlSet\\Services\\BthServ\\Devices"

static HKEY Root(void)
{
    SECURITY_ATTRIBUTES s = { sizeof(s) };
    HKEY k = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;OICI;KA;;;SY)(A;OICI;KA;;;BA)", SDDL_REVISION_1, &s.lpSecurityDescriptor, NULL)) return NULL;
    RegCreateKeyExA(HKEY_LOCAL_MACHINE, PLACE, 0, NULL, 0, KEY_ALL_ACCESS, &s, &k, NULL);
    LocalFree(s.lpSecurityDescriptor);
    return k;
}

static void KeyName(const WHO *w, char *s) { const BYTE *a = w->Address; sprintf(s, "%02X%02X%02X%02X%02X%02X-%d", a[5], a[4], a[3], a[2], a[1], a[0], w->Type); }

static HKEY Open(GADGET *g, BOOL Make)
{
    HKEY r = Root(), k = NULL;
    char s[32];
    if (!r) return NULL;
    KeyName(&g->Who, s);
    if (Make) RegCreateKeyExA(r, s, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &k, NULL);
    else RegOpenKeyExA(r, s, 0, KEY_READ, &k);
    RegCloseKey(r);
    return k;
}

static BOOL Get(HKEY k, const char *Name, void *Data, DWORD Size)
{
    DWORD n = Size;
    return !RegQueryValueExA(k, Name, NULL, NULL, Data, &n) && n == Size;
}

int LoadBytes(GADGET *g, const char *Name, void *Data, int Room)
{
    HKEY k = Open(g, FALSE);
    DWORD n = Room;
    if (!k) return 0;
    if (RegQueryValueExA(k, Name, NULL, NULL, Data, &n)) n = 0;
    RegCloseKey(k);
    return n;
}

void SaveBytes(GADGET *g, const char *Name, const void *Data, int Size)
{
    HKEY k = Open(g, TRUE);
    if (!k) return;
    if (Size) RegSetValueExA(k, Name, 0, REG_BINARY, Data, Size);
    else RegDeleteValueA(k, Name);
    RegCloseKey(k);
}

void Remember(GADGET *g)
{
    HKEY k = Open(g, TRUE);
    DWORD Look = g->Look;
    if (!k) { Log("store: can't remember %s", Text(&g->Who)); return; }
    RegSetValueExA(k, "Name", 0, REG_BINARY, (BYTE *)g->Name, (DWORD)strlen(g->Name) + 1); /* UTF-8 */
    RegSetValueExA(k, "Class", 0, REG_DWORD, (BYTE *)&g->Class, 4);
    RegSetValueExA(k, "Appearance", 0, REG_DWORD, (BYTE *)&Look, 4);
    RegSetValueExA(k, "Can", 0, REG_DWORD, (BYTE *)&g->Can, 4);
    if (g->Keys & KEY_LINK) RegSetValueExA(k, "LinkKey", 0, REG_BINARY, g->LinkKey, sizeof(g->LinkKey));
    if (g->Keys & KEY_LTK) RegSetValueExA(k, "LongTermKeys", 0, REG_BINARY, g->Ltk[0], sizeof(g->Ltk));
    if (g->Keys & KEY_IRK) RegSetValueExA(k, "IdentityKey", 0, REG_BINARY, g->Irk, sizeof(g->Irk));
    RegCloseKey(k);
}

void Forget(GADGET *g)
{
    HKEY r = Root();
    char s[32];
    if (!r) return;
    KeyName(&g->Who, s);
    RegDeleteKeyA(r, s);
    RegCloseKey(r);
}

void LoadAll(void)
{
    HKEY r = Root(), k;
    DWORD i, n, Look;
    char s[64];

    if (!r) return;
    for (i = 0; n = sizeof(s), !RegEnumKeyExA(r, i, s, &n, NULL, NULL, NULL, NULL); i++)
    {
        unsigned a[6], t;
        WHO w;
        GADGET *g;
        int j;
        if (sscanf(s, "%2x%2x%2x%2x%2x%2x-%u", a, a + 1, a + 2, a + 3, a + 4, a + 5, &t) != 7 || t > 2) continue;
        for (j = 0; j < 6; j++) w.Address[5 - j] = (BYTE)a[j];
        w.Type = (BYTE)t;
        if (RegOpenKeyExA(r, s, 0, KEY_READ, &k)) continue;
        EnterCriticalSection(&Lock);
        g = Find(&w, TRUE);
        if (g)
        {
            n = sizeof(g->Name) - 1;
            if (!RegQueryValueExA(k, "Name", NULL, NULL, (BYTE *)g->Name, &n)) g->Name[n] = 0;
            Get(k, "Class", &g->Class, 4);
            if (Get(k, "Appearance", &Look, 4)) g->Look = (WORD)Look;
            Get(k, "Can", &g->Can, 4);
            if (Get(k, "LinkKey", g->LinkKey, sizeof(g->LinkKey))) g->Keys |= KEY_LINK;
            if (Get(k, "LongTermKeys", g->Ltk, sizeof(g->Ltk))) g->Keys |= KEY_LTK;
            if (Get(k, "IdentityKey", g->Irk, sizeof(g->Irk))) g->Keys |= KEY_IRK;
            g->Paired = !!(g->Keys & (KEY_LINK | KEY_LTK));
        }
        LeaveCriticalSection(&Lock);
        RegCloseKey(k);
    }
    RegCloseKey(r);
}
