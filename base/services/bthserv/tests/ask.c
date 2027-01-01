/* PROJECT: PawOS Bluetooth service. LICENSE: MIT. Says things to the service from a command line, for tests (not in the build):
 *   ask "power on" "scan on" sleep5 state "pair C1:E2:03:04:05:01 1"        words go to the screen and COM1 */
#include <windows.h>
#include <stdio.h>
int main(int argc, char **argv)
{
    HANDLE c = CreateFileA("\\\\.\\COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL), p;
    static char b[32768]; DWORD n; int i;
    for (i = 1; i < argc; i++)
    {
        if (!strncmp(argv[i], "sleep", 5)) { Sleep(atoi(argv[i] + 5) * 1000); continue; }
        for (n = 0; (p = CreateFileA("\\\\.\\pipe\\PawBluetooth", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL)) == INVALID_HANDLE_VALUE && n < 50; n++) Sleep(200);
        if (p == INVALID_HANDLE_VALUE) { printf("no pipe %lu\n", GetLastError()); return 1; }
        n = PIPE_READMODE_MESSAGE; SetNamedPipeHandleState(p, &n, NULL, NULL);
        WriteFile(p, argv[i], (DWORD)strlen(argv[i]), &n, NULL);
        if (!ReadFile(p, b, sizeof(b) - 1, &n, NULL)) n = 0;
        CloseHandle(p); b[n] = 0;
        printf("> %s\n%s", argv[i], b); fflush(stdout);
        if (c != INVALID_HANDLE_VALUE) { WriteFile(c, "> ", 2, &n, NULL); WriteFile(c, argv[i], (DWORD)strlen(argv[i]), &n, NULL); WriteFile(c, "\r\n", 2, &n, NULL); WriteFile(c, b, (DWORD)strlen(b), &n, NULL); }
    }
    return 0;
}
