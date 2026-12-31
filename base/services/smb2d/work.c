/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Does what the driver asks for
 */
#include "smb2d.h"
#include "../../../drivers/filesystems/smb2rdr/smb2rdr.h"

#define THREADS 12      /* so one sleepy server doesn't hold up the others */

static HANDLE Driver = INVALID_HANDLE_VALUE;
static HANDLE Threads[THREADS];

/* UTF-16 without an end to UTF-8 with one */
static char *
GetName(RDR_REQUEST *r)
{
    int chars = r->NameLength / sizeof(WCHAR), size = chars * 3 + 1, n = 0;
    char *text = malloc(size);

    if (text) {
        if (chars)
            n = WideCharToMultiByte(CP_UTF8, 0, (PWSTR)(r + 1), chars, text,
                                    size - 1, NULL, NULL);
        text[n] = 0;
    }
    return text;
}

/* server\share\path */
static BOOL
Split(char *name, char **share, char **path)
{
    *share = strchr(name, '\\');
    if (!*share)
        return FALSE;
    *(*share)++ = 0;
    *path = strchr(*share, '\\');
    if (*path)
        *(*path)++ = 0;
    else
        *path = *share + strlen(*share);
    return TRUE;
}

static void
Do(RDR_REQUEST *r, RDR_REPLY *a, void *out)
{
    void *in = (char *)r + r->DataOffset;
    char *name, *share, *path;
    nts s = NTS_INVALID_PARAMETER;
    uint32_t done = 0;

    switch (r->Op) {
        case RdrCheck:
        case RdrOpen:
            name = GetName(r);
            if (name && Split(name, &share, &path)) {
                if (r->Op == RdrCheck) {
                    s = smbfs_check(r->Owner, name, share, NULL);
                } else {
                    smbfs_open_in want = { r->Arg[0], r->Arg[1], r->Arg[2],
                                           r->Arg[3], r->Arg[4] };
                    smbfs_open_out got;
                    s = smbfs_open(r->Owner, name, share, path, &want, &got);
                    a->Handle = got.handle;
                    a->Action = got.action;
                    a->Attributes = got.attributes;
                    a->Created = got.created;
                    a->Accessed = got.accessed;
                    a->Written = got.written;
                    a->Changed = got.changed;
                    a->Allocation = got.allocation;
                    a->Size = got.size;
                }
            }
            free(name);
            break;
        case RdrClose:
            s = smbfs_close(r->Handle);
            break;
        case RdrRead:
            s = smbfs_read(r->Handle, r->Offset, out, r->Length, &done);
            break;
        case RdrWrite:
            s = smbfs_write(r->Handle, r->Offset, in, r->Length, &done);
            break;
        case RdrFlush:
            s = smbfs_flush(r->Handle);
            break;
        case RdrList:
            name = GetName(r);
            if (name)
                s = smbfs_list(r->Handle, (uint8_t)r->Arg[0],
                               (uint8_t)r->Arg[1], name, out, r->Length, &done);
            free(name);
            break;
        case RdrQuery:
            s = smbfs_query(r->Handle, (uint8_t)r->Arg[0], (uint8_t)r->Arg[1],
                            r->Arg[2], out, r->Length, &done);
            break;
        case RdrSet:
            s = smbfs_set(r->Handle, (uint8_t)r->Arg[0], (uint8_t)r->Arg[1],
                          r->Arg[2], in, r->Length);
            break;
        case RdrRename:
            name = GetName(r);
            if (name)
                s = smbfs_rename(r->Handle, name, r->Arg[0]);
            free(name);
            break;
        case RdrLock:
            s = smbfs_lock(r->Handle, r->Offset,
                           (uint64_t)r->Arg[2] << 32 | r->Arg[1], r->Arg[0]);
            break;
    }
    a->Status = (LONG)s;
    a->Done = done;
}

static BOOL
Ioctl(DWORD code, void *in, DWORD in_size, void *out, DWORD out_size,
      HANDLE event)
{
    OVERLAPPED o = { 0 };
    DWORD done;

    o.hEvent = event;
    return DeviceIoControl(Driver, code, in, in_size, out, out_size, &done,
                           &o) ||
           (GetLastError() == ERROR_IO_PENDING &&
            GetOverlappedResult(Driver, &o, &done, TRUE));
}

static DWORD WINAPI
Worker(LPVOID param)
{
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);
    RDR_REQUEST *r = VirtualAlloc(NULL, RDR_BUFFER_SIZE, MEM_COMMIT,
                                  PAGE_READWRITE);
    char *out = VirtualAlloc(NULL, RDR_MAX_DATA, MEM_COMMIT, PAGE_READWRITE);

    UNREFERENCED_PARAMETER(param);
    if (!event || !r || !out)
        return 1;
    while (Ioctl(IOCTL_SMB2RDR_GET, NULL, 0, r, (DWORD)RDR_BUFFER_SIZE,
                 event)) {
        RDR_REPLY a = { 0 };

        a.Id = r->Id;
        Do(r, &a, out);
        if (!Ioctl(IOCTL_SMB2RDR_REPLY, &a, sizeof(a), out, a.Done, event) &&
            r->Op == RdrOpen && a.Handle)
            smbfs_close(a.Handle);      /* the program is gone */
    }
    CloseHandle(event);
    return 0;
}

BOOL
WorkStart(VOID)
{
    int i;

    Driver = CreateFileW(SMB2RDR_USER_DEVICE_NAME, GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (Driver == INVALID_HANDLE_VALUE)
        return FALSE;
    for (i = 0; i < THREADS; i++)
        Threads[i] = CreateThread(NULL, 0, Worker, NULL, 0, NULL);
    return TRUE;
}

VOID
WorkStop(VOID)
{
    HANDLE event = CreateEventW(NULL, TRUE, FALSE, NULL);

    Ioctl(IOCTL_SMB2RDR_STOP, NULL, 0, NULL, 0, event);
    WaitForMultipleObjects(THREADS, Threads, TRUE, 3000);
}
