/*
 * PROJECT:     PawOS file guard
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Fetches ClamAV's newest signature files
 *
 * This is ClamAV's own updater library with a small start around it. Paw Guard's service starts it
 * once a day. It only talks to database.clamav.net, sends nothing about this PC (a random number
 * that it makes up itself tells ClamAV's servers one PC from another), and every file it gets is
 * checked against ClamAV's certificate before it replaces the old one.
 *
 *   pawfresh.exe <folder of the signature files> <folder of the certificate>
 *
 * Ends with 0 = something new arrived, 1 = nothing new, 2 = didn't work, 3 = come back tomorrow.
 *
 * Like ClamAV itself, and as a special exception to the license, this file may be linked with the
 * OpenSSL library and handed out that way.
 */

#include <winsock2.h>
#include <windows.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "clamav.h"
#include "libfreshclam.h"

int
main(int argc, char **argv)
{
    static char *Files[] = { "main", "daily", "bytecode" };
    static char *Servers[] = { "https://database.clamav.net" };
    char Temp[MAX_PATH], *Info = NULL, *NewVersion = NULL;
    fc_config Config;
    fc_error_t Result;
    uint32_t Updated = 0;

    if (argc != 3 || snprintf(Temp, sizeof(Temp), "%s\\tmp", argv[1]) >= (int)sizeof(Temp))
        return 2;
    if (!SetCurrentDirectoryA(argv[1]))
        return 2;
    CreateDirectoryA(Temp, NULL);

    memset(&Config, 0, sizeof(Config));
    Config.msgFlags = FC_CONFIG_MSG_STDOUT;
    Config.maxAttempts = 3;
    Config.connectTimeout = 30;
    Config.requestTimeout = 60;
    Config.databaseDirectory = argv[1];
    Config.tempDirectory = Temp;
    Config.certsDirectory = argv[2];

    if (cl_init(CL_INIT_DEFAULT) != CL_SUCCESS || fc_initialize(&Config) != FC_SUCCESS)
        return 2;

    /* One small question to the name server tells which versions are the newest. Without an
       answer, the library asks the web server instead. */
    fc_dns_query_update_info("current.cvd.clamav.net", &Info, &NewVersion);
    Result = fc_update_databases(Files, 3, Servers, 1, 0, Info, 1, NULL, &Updated);
    printf("result %d (%s), %u new\n", (int)Result, fc_strerror(Result), (unsigned)Updated);
    fc_cleanup();
    RemoveDirectoryA(Temp);

    if (Updated)
        return 0;
    if (Result == FC_SUCCESS || Result == FC_UPTODATE)
        return 1;
    return (Result == FC_EFORBIDDEN || Result == FC_ERETRYLATER) ? 3 : 2;
}
