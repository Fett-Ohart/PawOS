/* Runs on any PC: gcc -Wall -fsanitize=address,undefined -I.. hidetest.c ../hide.c -o /tmp/hidetest && /tmp/hidetest */
#include <stdio.h>
#include <string.h>
#include "hide.h"

static int Bad;

static void
Is(const char *Before, const char *After)
{
    char Line[256];
    strcpy(Line, Before);
    HideLine(Line, sizeof(Line));
    if (strcmp(Line, After))
        printf("WRONG: %s\n  gave: %s\n  want: %s\n", Before, Line, After), Bad++;
}

int main(void)
{
    char Small[24];
    size_t i;

    HideName("Rosie");
    HideName("ROSIES-LAPTOP");
    HideName("Administrator");
#define H "(hidden)"
    Is("user rosie on Rosies-Laptop", "user " H " on " H);
    Is("Primrosie stays", "Primrosie stays");
    Is("C:\\Users\\Rosie\\Pictures\\cat one.png", "C:\\Users\\" H);
    Is("open 'C:\\Documents and Settings\\Bob\\x.txt' failed", "open 'C:\\Documents and Settings\\" H "' failed");
    Is("USB\\VID_046D&PID_C52B\\4C530001", "USB\\VID_046D&PID_C52B\\" H);
    Is("USB\\VID_046D&PID_C52B\\5&12ab&0&1", "USB\\VID_046D&PID_C52B\\5&12ab&0&1");
    Is("USB\\VID_046D&PID_C52B&REV_1201", "USB\\VID_046D&PID_C52B&REV_1201");
    Is("\\\\?\\usb#vid_046d&pid_c52b#ABC123#{f18a0e88}", "\\\\?\\usb#vid_046d&pid_c52b#" H "#{f18a0e88}");
    Is("USBSTOR\\Disk&Ven_San&Prod_X\\4C53&0", "USBSTOR\\Disk&Ven_San&Prod_X\\" H);
    Is("PCI\\VEN_10DE&DEV_1F91&SUBSYS_109F1043&REV_A1", "PCI\\VEN_10DE&DEV_1F91&SUBSYS_109F1043&REV_A1");
    Is("ip 192.168.1.20, gw 10.0.0.1.", "ip " H ", gw " H ".");
    Is("version 10.0.19041.1 and 1.2.3", "version 10.0.19041.1 and 1.2.3");
    Is("bound to 0.0.0.0", "bound to 0.0.0.0");
    Is("mac 00-1A-2b-33-44-55 up", "mac " H " up");
    Is("mac 00:1A:2b:33:44:55", "mac " H);
    Is("v6 fe80::1ff:fe23:4567:890a", "v6 " H);
    Is("(ntoskrnl/io/iomgr.c:123) Class::Method", "(ntoskrnl/io/iomgr.c:123) Class::Method");
    Is("time 12:34:56", "time 12:34:56");
    Is("BTHENUM\\Dev_001A7DDA7113\\7&1", "BTHENUM\\Dev_" H "\\" H);
    Is("at FFFFF80001234567 and 7ffe12345678", "at FFFFF80001234567 and 7ffe12345678");
    Is("Serial Number: XK 12 9", "Serial Number: " H);
    Is("serial.sys loaded at 5", "serial.sys loaded at 5");
    Is("SSID=My Home", "SSID=" H);
    Is("mail bob.b@example.com now", "mail " H " now");
    Is("", "");
    for (i = 1; i <= sizeof(Small); ++i)
    {
        memset(Small, 0, sizeof(Small));
        strncpy(Small, "rosie 1.2.3.4 rosie 5.6", i - 1);
        HideLine(Small, i);
        if (strlen(Small) >= i)
            puts("WRONG: too long"), Bad++;
    }
    puts(Bad ? "not right yet" : "all right");
    return Bad != 0;
}
