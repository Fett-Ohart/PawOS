/* start-wifi.exe: first start of a grafted Wi-Fi driver, by hand. Finds the card, asks, puts the driver in, keeps a log.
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
/* The driver's one-time ticket (Careful, see ndis/ndis_glue.c): 2 = used up, 0 = may always start */
static void ticket(DWORD v)
{
    char path[200];
    HKEY k;
    snprintf(path, sizeof path, "SYSTEM\\CurrentControlSet\\Services\\%s", name);
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0, KEY_SET_VALUE, &k)) return;
    RegSetValueExA(k, "Careful", 0, REG_DWORD, (BYTE *)&v, 4);
    RegFlushKey(k);
    RegCloseKey(k);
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

    printf("\n Paw Wi-Fi: first start of a Linux Wi-Fi driver in PawOS\n\n");
    if (!find_card(id, sizeof id)) {
        printf("\n None of the cards here is one this driver knows. Nothing was changed.\n Please send us the lines above.\n");
        return leave(1);
    }
    printf("\n Found a card it knows: %s\n", id);
    printf(" This driver has never met a real chip. If the PC freezes, hold the power button for ten seconds.\n");
    printf(" Files you want to keep must be saved on another PC or drive first.\n\n");
    if (!yes(" Start it now?")) return leave(0);
    printf("\n Join a network right away? Type its name, or just press Enter if you want to choose later.\n");
    ask(" Name:     ", net, sizeof net);
    *pass = 0;
    if (*net) ask(" Password: ", pass, sizeof pass);
    if (strchr(net, '"') || strchr(pass, '"') || strchr(net, '%') || strchr(pass, '%')) { printf(" Names and passwords with \" or %% don't work here yet.\n"); return leave(1); }

    snprintf(path, sizeof path, "%s\\%s.sys", here, name);
    snprintf(to, sizeof to, "%s\\drivers\\%s.sys", win, name);
    if (!CopyFileA(path, to, FALSE)) { printf(" Could not copy the driver (%lu)\n", GetLastError()); return leave(1); }
    snprintf(path, sizeof path, "%s\\firmware", here);
    snprintf(to, sizeof to, "%s\\drivers\\firmware", win);
    copy_all(path, to);

    /* The same .inf, but the file is already in place, and with a log beside this program */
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
        if (!strncmp(p, "LoadOrderGroup", 14)) fprintf(f, "AddReg = PawStart\r\n");
    }
    fprintf(f, "\r\n[PawStart]\r\nHKR,,Careful,0x00010001,1\r\nHKR,,LogFile,0,\"\\??\\%s\\wifi-log.txt\"\r\n", here);
    if (*net) {
        fprintf(f, "HKR,,Options,0,\"wifi_network=\"\"%s\"\"", net);
        if (*pass) fprintf(f, " wifi_password=\"\"%s\"\"", pass);
        fprintf(f, "\"\r\n");
    }
    fclose(f);

    printf("\n Starting...\n");
    install = (void *)GetProcAddress(LoadLibraryA("newdev.dll"), "UpdateDriverForPlugAndPlayDevicesA");
    n = install && install(NULL, id, to, 1 /* even if another driver has it */, &reboot);
    ticket(2); /* the installation writes its 1 more than once */
    if (!n) printf(" PawOS didn't take the driver (%lu).\n", GetLastError());
    else printf(" It's in%s\n", reboot ? ", but PawOS wants a restart first." : ".");
    DeleteFileA(to); /* the password was in it */
    if (n && *net) {
        printf(" Give it half a minute, then try the internet.\n");
        Sleep(30000);
        system("ipconfig");
    }
    if (n) {
        printf("\n");
        if (yes(" Does it work, and shall it start by itself from now on?")) ticket(0);
        else printf(" Then it stays off after a restart, until you start this again.\n");
    }
    printf("\n What happened is in %s\\wifi-log.txt\n", here);
    return leave(!n);
}
