/* load NAME FILE [rounds ["OPTIONS"]]: starts and stops a driver, a few times over; 0 rounds: starts it and leaves it running. NAME is the service, FILE its .sys, a full path or one below drivers.
 * OPTIONS as on Linux's command line, such as "debug=debug" */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
int main(int c, char **v)
{
    char path[200]; int i, n = c > 3 ? atoi(v[3]) : 1, bad = 0; SC_HANDLE m, s; SERVICE_STATUS st;
    if (c < 3) { printf("load NAME FILE [rounds]\n"); return 2; }
    sprintf(path, v[2][1] == 0x3a ? "%s" : "system32\\drivers\\%s", v[2]);
    m = OpenSCManagerA(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    s = CreateServiceA(m, v[1], v[1], SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, path, NULL, NULL, NULL, NULL, NULL);
    if (!s) s = OpenServiceA(m, v[1], SERVICE_ALL_ACCESS);
    if (!s) { printf("no service: %lu\n", GetLastError()); return 1; }
    if (c > 4)
    {
        char key[200]; HKEY k;
        sprintf(key, "SYSTEM\\CurrentControlSet\\Services\\%s", v[1]);
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, key, 0, KEY_SET_VALUE, &k) || RegSetValueExA(k, "Options", 0, REG_SZ, (const BYTE *)v[4], strlen(v[4]) + 1)) { printf("no options\n"); return 1; }
        RegCloseKey(k);
    }
    if (!n) { i = StartServiceA(s, 0, NULL); printf(i ? "runs\n" : "start says %lu\n", GetLastError()); return !i; }
    for (i = 0; i < n && !bad; i++)
    {
        DWORD t = GetTickCount(), up;
        if (!StartServiceA(s, 0, NULL)) { printf("%d: start says %lu\n", i + 1, GetLastError()); bad++; break; }
        up = GetTickCount() - t; Sleep(300); t = GetTickCount();
        if (!ControlService(s, SERVICE_CONTROL_STOP, &st)) { printf("%d: stop says %lu\n", i + 1, GetLastError()); bad++; break; }
        printf("%d: started in %lu ms, stopped in %lu ms\n", i + 1, up, GetTickCount() - t);
    }
    DeleteService(s);
    printf("%s\n", bad ? "FAIL" : "PASS");
    return bad;
}
