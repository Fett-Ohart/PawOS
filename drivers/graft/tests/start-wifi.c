/* start-wifi.exe: first start of a grafted Wi-Fi or network cable driver, by hand (the .inf beside it says which). Finds the card, asks, puts the driver in, keeps a log.
 *   x86_64-w64-mingw32-gcc -O2 -s -static start-wifi.c -o start-wifi.exe -lsetupapi
 * Everything it needs lies in its own folder: a .sys, its .inf (taken from the driver's source folder) and firmware\.
 * LGPL-2.1-or-later. PawOS driver graft. */
#include <windows.h>
#include <setupapi.h>
#include <stdio.h>
#include <string.h>

static char here[MAX_PATH], win[MAX_PATH], inf[65536], name[64];

static int yes(const char *q)
{
    char a[16];
    printf("%s (Y or N) ", q);
    return fgets(a, sizeof a, stdin) && (*a == 'y' || *a == 'Y');
}
static void ask(const char *q, char *to, int n)
{
    printf("%s", q);
    if (!fgets(to, n, stdin)) *to = 0;
    to[strcspn(to, "\r\n")] = 0;
}
static int leave(int code)
{
    printf("\nPress Enter to close this window.");
    fflush(stdout);
    getchar();
    return code;
}
/* Copies a folder with its folders */
static void copy_all(const char *from, const char *to)
{
    char a[MAX_PATH], b[MAX_PATH];
    WIN32_FIND_DATAA f;
    HANDLE h;
    CreateDirectoryA(to, NULL);
    snprintf(a, sizeof a, "%s\\*", from);
    h = FindFirstFileA(a, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (f.cFileName[0] == '.') continue;
        snprintf(a, sizeof a, "%s\\%s", from, f.cFileName);
        snprintf(b, sizeof b, "%s\\%s", to, f.cFileName);
        if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) copy_all(a, b);
        else if (!CopyFileA(a, b, FALSE)) printf("Could not copy %s (%lu)\n", f.cFileName, GetLastError());
    } while (FindNextFileA(h, &f));
    FindClose(h);
}
/* The first card in the PC that the .inf knows. Shows every network card on the way: that's what we need to know if none fits. */
static int find_card(char *id, int n)
{
    HDEVINFO all = SetupDiGetClassDevsA(NULL, "PCI", NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    SP_DEVINFO_DATA d = { sizeof d };
    char ids[2048], cls[2048], shortened[64];
    int i, found = 0;
    for (i = 0; SetupDiEnumDeviceInfo(all, i, &d); i++) {
        char *p;
        memset(ids, 0, sizeof ids);
        if (!SetupDiGetDeviceRegistryPropertyA(all, &d, SPDRP_HARDWAREID, NULL, (BYTE *)ids, sizeof ids - 2, NULL)) continue;
        snprintf(shortened, sizeof shortened, "%.21s", ids);
        CharUpperA(shortened);
        memset(cls, 0, sizeof cls);
        for (p = ids; *p; p += strlen(p) + 1) if (strstr(p, "&CC_02")) strcpy(cls, p);
        SetupDiGetDeviceRegistryPropertyA(all, &d, SPDRP_COMPATIBLEIDS, NULL, (BYTE *)ids, sizeof ids - 2, NULL);
        for (p = ids; *p; p += strlen(p) + 1) if (strstr(p, "CC_02")) strcpy(cls, p);
        if (*cls) printf("  network card in this PC: %s\n", shortened);
        if (!found && strstr(inf, shortened)) { found = 1; snprintf(id, n, "%s", shortened); }
    }
    SetupDiDestroyDeviceInfoList(all);
    return found;
}
/* Takes away the two copies of our .inf that PawOS keeps. On a stick those would put the driver in at the next start, there
 * it stays off (no ticket), and PawOS can't wake a card whose driver stayed off (NtPlugPlayControl's "clear problem" is a stub). */
static void forget_copy(void)
{
    char dir[MAX_PATH], store[MAX_PATH], a[MAX_PATH + 100], line[100], mine[100];
    static char t[65536];
    WIN32_FIND_DATAA f;
    HANDLE h;
    FILE *o;
    size_t n;
    snprintf(line, sizeof line, "AddService = %s,", name);
    snprintf(mine, sizeof mine, "net%s.inf", name);     /* came with PawOS itself */
    GetWindowsDirectoryA(dir, sizeof dir);
    snprintf(a, sizeof a, "%.200s\\inf\\*", dir);
    h = FindFirstFileA(a, &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (strnicmp(f.cFileName, "oem", 3) && stricmp(f.cFileName, mine)) continue;
        snprintf(a, sizeof a, "%.120s\\inf\\%.100s", dir, f.cFileName);
        if (!(o = fopen(a, "rb"))) continue;
        n = fread(t, 1, sizeof t - 1, o);
        fclose(o);
        t[n] = 0;
        if (!strstr(t, line)) continue;
        if (!DeleteFileA(a)) printf(" Could not delete %s (%lu)\n", a, GetLastError());
        a[strlen(a) - 3] = 0;
        strcat(a, "PNF");
        DeleteFileA(a);
    } while (FindNextFileA(h, &f));
    FindClose(h);
    /* The second copy: DriverStore\FileRepository\net<name>.inf_...\ */
    snprintf(store, sizeof store, "%.120s\\DriverStore\\FileRepository", win);
    snprintf(a, sizeof a, "%s\\*", store);
    h = FindFirstFileA(a, &f);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (strnicmp(f.cFileName, mine, strlen(mine))) continue;
            snprintf(a, sizeof a, "%s\\%.80s\\%s", store, f.cFileName, mine);
            if (!DeleteFileA(a)) printf(" Could not delete %s (%lu)\n", a, GetLastError());
            *strrchr(a, '\\') = 0;
            RemoveDirectoryA(a);
        } while (FindNextFileA(h, &f));
        FindClose(h);
    }
    snprintf(a, sizeof a, "\\\\.\\%c:", dir[0]);       /* onto the stick now, not in a while */
    h = CreateFileA(a, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { FlushFileBuffers(h); CloseHandle(h); }
}
/* A stick or disc keeps the registry in memory only */
static int forgets(void)
{
    char o[1024] = "";
    DWORD n = sizeof o - 1;
    HKEY k;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Control", 0, KEY_QUERY_VALUE, &k)) return 0;
    RegQueryValueExA(k, "SystemStartOptions", NULL, NULL, (BYTE *)o, &n);
    RegCloseKey(k);
    return strstr(o, "MININT") != NULL;
}
/* Settings for the driver, in its registry key. Careful (see ndis/ndis_glue.c): 1 = start once, 2 = used up, 0 = always */
static void set(const char *what, const char *text, DWORD number)
{
    char path[200];
    HKEY k;
    snprintf(path, sizeof path, "SYSTEM\\CurrentControlSet\\Services\\%s", name);
    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_SET_VALUE, NULL, &k, NULL)) { printf(" Could not open the driver's settings\n"); return; }
    if (text) RegSetValueExA(k, what, 0, REG_SZ, (BYTE *)text, strlen(text) + 1);
    else RegSetValueExA(k, what, 0, REG_DWORD, (BYTE *)&number, 4);
    RegFlushKey(k);
    RegCloseKey(k);
}
static DWORD careful(void)
{
    char path[200];
    DWORD v = 99, n = 4;
    HKEY k;
    snprintf(path, sizeof path, "SYSTEM\\CurrentControlSet\\Services\\%s", name);
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_QUERY_VALUE, &k)) return 99;
    if (RegQueryValueExA(k, "Careful", NULL, NULL, (BYTE *)&v, &n)) v = 99;
    RegCloseKey(k);
    return v;
}
int main(void)
{
    char path[MAX_PATH], to[MAX_PATH], id[64] = "", net[80], pass[80], *p, *q;
    BOOL (WINAPI *install)(HWND, LPCSTR, LPCSTR, DWORD, PBOOL);
    WIN32_FIND_DATAA fd;
    BOOL reboot = FALSE;
    HANDLE h;
    FILE *f;
    size_t n;
    int i, wifi;
    const char *log;

    setvbuf(stdout, NULL, _IONBF, 0);
    GetModuleFileNameA(NULL, here, sizeof here);
    *strrchr(here, '\\') = 0;
    GetSystemDirectoryA(win, sizeof win);
    snprintf(path, sizeof path, "%s\\*.inf", here);
    h = FindFirstFileA(path, &fd);
    if (h == INVALID_HANDLE_VALUE) { printf("The .inf file is missing in %s\n", here); return leave(1); }
    snprintf(path, sizeof path, "%s\\%s", here, fd.cFileName);
    f = fopen(path, "rb");
    n = f ? fread(inf, 1, sizeof inf - 1, f) : 0;
    if (f) fclose(f);
    inf[n] = 0;
    p = strstr(inf, "AddService = ");
    if (!p) { printf("%s isn't what I expected\n", fd.cFileName); return leave(1); }
    sscanf(p + 13, "%60[^, ]", name);

    wifi = strstr(inf, "Wi-Fi") != NULL;
    log = wifi ? "wifi-log.txt" : "cable-log.txt";
    printf("\n Paw Net: first start of a Linux %s driver in PawOS\n\n", wifi ? "Wi-Fi" : "network cable");
    if (!find_card(id, sizeof id)) {
        printf("\n None of the cards here is one this driver knows. Nothing was changed.\n Please send us the lines above.\n");
        return leave(1);
    }
    printf("\n Found a card it knows: %s\n", id);
    if (!wifi && forgets()) {
        printf(" On a stick PawOS's own cable driver takes the card at every start, before this one could.\n");
        printf(" This one can only be tried on an installed PawOS. Nothing was changed.\n");
        return leave(0);
    }
    if (careful() == 2 && yes(wifi ? " It was started before. Does Wi-Fi work right now, and shall it start by itself from now on?"
                                   : " It was started before. Does the cable work right now, and shall it start by itself from now on?")) {
        set("Careful", NULL, 0);
        printf(" Done. It starts by itself from now on.\n");
        return leave(0);
    }
    printf(" This driver has never met a real chip. If the PC freezes, hold the power button for ten seconds.\n");
    printf(" Files you want to keep must be saved on another PC or drive first.\n\n");
    if (!yes(" Start it now?")) return leave(0);
    *net = *pass = 0;
    if (wifi) {
        printf("\n Join a network right away? Type its name, or just press Enter to choose one later at the Wi-Fi sign beside the clock.\n");
        ask(" Name:     ", net, sizeof net);
    }
    if (*net) ask(" Password: ", pass, sizeof pass);
    if (strchr(net, '"') || strchr(pass, '"') || strchr(net, '%') || strchr(pass, '%')) { printf(" Names and passwords with \" or %% don't work here yet.\n"); return leave(1); }

    snprintf(path, sizeof path, "%s\\%s.sys", here, name);
    snprintf(to, sizeof to, "%s\\drivers\\%s.sys", win, name);
    if (!CopyFileA(path, to, FALSE)) { printf(" Could not copy the driver (%lu)\n", GetLastError()); return leave(1); }
    snprintf(path, sizeof path, "%s\\firmware", here);
    snprintf(to, sizeof to, "%s\\drivers\\firmware", win);
    copy_all(path, to);

    /* The same .inf, but the file is already in place. Nothing secret goes in there, PawOS keeps a copy of it. */
    GetTempPathA(sizeof path, path);
    snprintf(to, sizeof to, "%snet%s.inf", path, name);
    f = fopen(to, "wb");
    if (!f) { printf(" Could not write %s\n", to); return leave(1); }
    for (p = inf; *p; p = q) {
        q = strchr(p, '\n');
        q = q ? q + 1 : p + strlen(p);
        if (!strncmp(p, "CopyFiles", 9)) continue;
        if (!strncmp(p, "AddReg = ", 9) && strstr(p, "_Options") && strstr(p, "_Options") < q) continue;
        fwrite(p, 1, q - p, f);
    }
    fclose(f);

    /* Its settings and its ticket for one start lie ready before it goes in: the driver starts the moment it's in. */
    snprintf(path, sizeof path, "\\??\\%s\\%s", here, log);
    set("LogFile", path, 0);
    snprintf(path, sizeof path, *pass ? "wifi_network=\"%s\" wifi_password=\"%s\"" : *net ? "wifi_network=\"%s\"" : "", net, pass);
    set("Options", path, 0);
    set("Careful", NULL, 1);
    printf("\n Putting it in and starting it...\n");
    install = (void *)GetProcAddress(LoadLibraryA("newdev.dll"), "UpdateDriverForPlugAndPlayDevicesA");
    n = install && install(NULL, id, to, 1, &reboot);
    if (!n) printf(" PawOS didn't take the driver (%lu).\n", GetLastError());
    else printf(" It's in%s\n", reboot ? ", but PawOS wants a restart first." : ".");
    DeleteFileA(to);
    for (i = 0; n && i < 5 && careful() == 1; i++) Sleep(1000);
    if (forgets()) forget_copy();
    if (n && careful() == 1) {      /* it was in already and stayed off at the start */
        if (forgets()) printf("\n It has to rest first: please restart the PC, then open this program again.\n");
        else {
            printf("\n It starts once, by itself, the next time PawOS starts. Please restart the PC now.\n");
            printf(" If it works then, open this program again and say so.\n");
        }
        return leave(0);
    }
    if (n && (*net || !wifi)) {
        printf(" Give it half a minute, then try the internet.\n");
        Sleep(30000);
        system("ipconfig");
    }
    if (n) {
        printf("\n");
        if (forgets()) printf(" PawOS on a stick forgets this at every start: just open this program again then.\n");
        else if (yes(" Does it work, and shall it start by itself from now on?")) set("Careful", NULL, 0);
        else printf(" Then it stays off after a restart, until you start this again.\n");
    }
    printf("\n What happened is in %s\\%s\n", here, log);
    return leave(!n);
}
