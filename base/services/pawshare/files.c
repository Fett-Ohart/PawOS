/*
 * PROJECT:     PawOS sharing
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The shared folders on the drives
 *
 * A path is opened one folder at a time, each inside the one before, and never
 * through a junction or symbolic link. So nobody can leave the shared folder,
 * not even by renaming folders while we look.
 */
#include "pawshare.h"

typedef struct _OPEN {
    HANDLE handle;
    BYTE *list;                 /* what NtQueryDirectoryFile gave us */
    ULONG at;                   /* the next entry in it, ~0 = ask again */
    FILE_INFORMATION_CLASS class;
} OPEN;

#define LIST_SIZE 16384

/* Only in ntifs.h, which programs can't include */
typedef struct _ID_BOTH_DIR {
    ULONG NextEntryOffset;
    ULONG FileIndex;
    LARGE_INTEGER CreationTime, LastAccessTime, LastWriteTime, ChangeTime;
    LARGE_INTEGER EndOfFile, AllocationSize;
    ULONG FileAttributes;
    ULONG FileNameLength;
    ULONG EaSize;
    CCHAR ShortNameLength;
    WCHAR ShortName[12];
    LARGE_INTEGER FileId;
    WCHAR FileName[1];
} ID_BOTH_DIR;

/* con, nul, com1.txt and so on: files that programs on this PC can't open */
static BOOL
IsDevice(const WCHAR *name, unsigned length)
{
    static const WCHAR *const three[] = { L"con", L"prn", L"aux", L"nul" };
    unsigned l = 0, i;

    while (l < length && name[l] != '.')
        l++;
    while (l && name[l - 1] == ' ')
        l--;
    if (l == 3)
        for (i = 0; i < 4; i++)
            if (!_wcsnicmp(name, three[i], 3))
                return TRUE;
    return l == 4 && (!_wcsnicmp(name, L"com", 3) ||
                      !_wcsnicmp(name, L"lpt", 3)) &&
           ((name[3] >= '0' && name[3] <= '9') || name[3] == 0xb9 ||
            name[3] == 0xb2 || name[3] == 0xb3);
}

static nts
Inside(HANDLE root, const WCHAR *name, unsigned length, ACCESS_MASK access,
       ULONG attributes, ULONG sharing, ULONG disposition, ULONG options,
       HANDLE *handle, ULONG *action)
{
    UNICODE_STRING text = { (USHORT)(length * 2), (USHORT)(length * 2),
                            (PWSTR)name };
    OBJECT_ATTRIBUTES object;
    IO_STATUS_BLOCK io;
    FILE_BASIC_INFORMATION basic;
    NTSTATUS status;

    InitializeObjectAttributes(&object, &text, OBJ_CASE_INSENSITIVE, root,
                               NULL);
    status = NtCreateFile(handle, access | SYNCHRONIZE | FILE_READ_ATTRIBUTES,
                          &object, &io, NULL, attributes, sharing, disposition,
                          options | FILE_SYNCHRONOUS_IO_NONALERT |
                          FILE_OPEN_REPARSE_POINT, NULL, 0);
    if (status < 0)
        return status;
    if (action)
        *action = (ULONG)io.Information;
    status = NtQueryInformationFile(*handle, &io, &basic, sizeof(basic),
                                    FileBasicInformation);
    if (status >= 0 && basic.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        status = STATUS_ACCESS_DENIED;
    if (status < 0)
        NtClose(*handle);
    return status < 0 ? (nts)status : PS_OK;
}

/* The folder that holds the last part of a path. The shared folder itself may
 * lie behind a link: whoever shared it wanted it so. */
static nts
Parent(const SHARE *share, const WCHAR **name, unsigned *length,
       HANDLE *folder)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES object;
    IO_STATUS_BLOCK io;
    const WCHAR *end = *name + *length, *slash;
    NTSTATUS status;
    HANDLE next;

    if (!RtlDosPathNameToNtPathName_U(share->path, &path, NULL, NULL))
        return PS_PATH_NOT_FOUND;
    InitializeObjectAttributes(&object, &path, OBJ_CASE_INSENSITIVE, NULL,
                               NULL);
    status = NtOpenFile(folder, FILE_TRAVERSE | FILE_READ_ATTRIBUTES |
                        SYNCHRONIZE, &object, &io, FILE_SHARE_READ |
                        FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    RtlFreeUnicodeString(&path);
    if (status < 0)
        return status == STATUS_OBJECT_NAME_NOT_FOUND ? PS_PATH_NOT_FOUND
                                                      : (nts)status;
    for (;;) {
        for (slash = *name; slash < end && *slash != '\\'; slash++)
            ;
        if (slash == end)
            break;
        status = Inside(*folder, *name, (unsigned)(slash - *name),
                        FILE_TRAVERSE, 0, FILE_SHARE_READ | FILE_SHARE_WRITE |
                        FILE_SHARE_DELETE, FILE_OPEN, FILE_DIRECTORY_FILE,
                        &next, NULL);
        NtClose(*folder);
        if (status)
            return status == STATUS_OBJECT_NAME_NOT_FOUND ||
                   status == STATUS_NOT_A_DIRECTORY ? PS_PATH_NOT_FOUND
                                                    : (nts)status;
        *folder = next;
        *name = slash + 1;
    }
    *length = (unsigned)(end - *name);
    return PS_OK;
}

nts
FileOpen(void *me, void *share, const uint16_t *path, unsigned length,
         uint32_t access, uint32_t attributes, uint32_t sharing,
         uint32_t disposition, uint32_t options, void **file, uint32_t *action)
{
    const WCHAR *name = (const WCHAR *)path;
    HANDLE folder;
    ULONG did = 0;
    OPEN *open;
    nts status;

    UNREFERENCED_PARAMETER(me);
    if (!length && (options & FILE_DELETE_ON_CLOSE || access & DELETE))
        return PS_ACCESS_DENIED;        /* the shared folder itself stays */
    if ((status = Parent(share, &name, &length, &folder)) != 0)
        return status;
    if (IsDevice(name, length)) {
        NtClose(folder);
        return PS_NAME_INVALID;
    }
    open = calloc(1, sizeof(*open));
    if (!open)
        status = PS_NO_RESOURCES;
    else
        status = Inside(folder, name, length, access, attributes & 0x27,
                        sharing, disposition, options, &open->handle, &did);
    NtClose(folder);
    if (status) {
        free(open);
        return status;
    }
    open->at = ~0u;
    open->class = FileIdBothDirectoryInformation;
    *action = did;
    *file = open;
    return PS_OK;
}

void
FileClose(void *me, void *file)
{
    OPEN *open = file;

    UNREFERENCED_PARAMETER(me);
    NtClose(open->handle);
    free(open->list);
    free(open);
}

nts
FileInfo(void *me, void *file, ps_info *info)
{
    HANDLE handle = ((OPEN *)file)->handle;
    FILE_BASIC_INFORMATION basic;
    FILE_STANDARD_INFORMATION standard;
    FILE_INTERNAL_INFORMATION internal;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(me);
    memset(info, 0, sizeof(*info));
    status = NtQueryInformationFile(handle, &io, &basic, sizeof(basic),
                                    FileBasicInformation);
    if (status >= 0)
        status = NtQueryInformationFile(handle, &io, &standard,
                                        sizeof(standard),
                                        FileStandardInformation);
    if (status < 0)
        return status;
    if (NtQueryInformationFile(handle, &io, &internal, sizeof(internal),
                               FileInternalInformation) >= 0)
        info->id = internal.IndexNumber.QuadPart;
    info->created = basic.CreationTime.QuadPart;
    info->accessed = basic.LastAccessTime.QuadPart;
    info->written = basic.LastWriteTime.QuadPart;
    info->changed = basic.ChangeTime.QuadPart;
    info->attributes = basic.FileAttributes;
    if (!standard.Directory) {
        info->size = standard.EndOfFile.QuadPart;
        info->allocated = standard.AllocationSize.QuadPart;
    }
    info->links = standard.NumberOfLinks;
    info->delete_pending = standard.DeletePending;
    return PS_OK;
}

nts
FileRead(void *me, void *file, uint64_t at, void *to, uint32_t *size)
{
    LARGE_INTEGER offset;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(me);
    offset.QuadPart = at;
    status = NtReadFile(((OPEN *)file)->handle, NULL, NULL, NULL, &io, to,
                        *size, &offset, NULL);
    *size = status < 0 ? 0 : (uint32_t)io.Information;
    return status == STATUS_END_OF_FILE ? PS_OK : (nts)status;
}

nts
FileWrite(void *me, void *file, uint64_t at, const void *from, uint32_t *size)
{
    LARGE_INTEGER offset;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(me);
    offset.QuadPart = at;
    status = NtWriteFile(((OPEN *)file)->handle, NULL, NULL, NULL, &io,
                         (PVOID)from, *size, &offset, NULL);
    *size = status < 0 ? 0 : (uint32_t)io.Information;
    return status;
}

nts
FileFlush(void *me, void *file)
{
    IO_STATUS_BLOCK io;

    UNREFERENCED_PARAMETER(me);
    return NtFlushBuffersFile(((OPEN *)file)->handle, &io);
}

nts
FileSetSize(void *me, void *file, uint64_t size)
{
    FILE_END_OF_FILE_INFORMATION end;
    IO_STATUS_BLOCK io;

    UNREFERENCED_PARAMETER(me);
    end.EndOfFile.QuadPart = size;
    return NtSetInformationFile(((OPEN *)file)->handle, &io, &end, sizeof(end),
                                FileEndOfFileInformation);
}

nts
FileSetBasic(void *me, void *file, const ps_info *info)
{
    FILE_BASIC_INFORMATION basic;
    IO_STATUS_BLOCK io;

    UNREFERENCED_PARAMETER(me);
    memset(&basic, 0, sizeof(basic));
    basic.CreationTime.QuadPart = info->created;
    basic.LastAccessTime.QuadPart = info->accessed;
    basic.LastWriteTime.QuadPart = info->written;
    basic.ChangeTime.QuadPart = info->changed;
    /* read only, hidden, system, archive, normal */
    basic.FileAttributes = info->attributes & 0xa7;
    return NtSetInformationFile(((OPEN *)file)->handle, &io, &basic,
                                sizeof(basic), FileBasicInformation);
}

nts
FileSetDelete(void *me, void *file, int yes)
{
    FILE_DISPOSITION_INFORMATION gone;
    IO_STATUS_BLOCK io;

    UNREFERENCED_PARAMETER(me);
    gone.DeleteFile = yes != 0;
    return NtSetInformationFile(((OPEN *)file)->handle, &io, &gone,
                                sizeof(gone), FileDispositionInformation);
}

nts
FileRename(void *me, void *file, void *share, const uint16_t *path,
           unsigned length, int replace)
{
    const WCHAR *name = (const WCHAR *)path;
    FILE_RENAME_INFORMATION *rename;
    IO_STATUS_BLOCK io;
    HANDLE folder;
    ULONG size;
    nts status;

    UNREFERENCED_PARAMETER(me);
    if (!length)
        return PS_ACCESS_DENIED;
    if ((status = Parent(share, &name, &length, &folder)) != 0)
        return status;
    size = FIELD_OFFSET(FILE_RENAME_INFORMATION, FileName) + length * 2;
    size = max(size, sizeof(*rename));
    if (IsDevice(name, length)) {
        status = PS_NAME_INVALID;
    } else if ((rename = calloc(1, size)) == NULL) {
        status = PS_NO_RESOURCES;
    } else {
        rename->ReplaceIfExists = replace != 0;
        rename->RootDirectory = folder;
        rename->FileNameLength = length * 2;
        memcpy(rename->FileName, name, length * 2);
        status = NtSetInformationFile(((OPEN *)file)->handle, &io, rename,
                                      size, FileRenameInformation);
        free(rename);
    }
    NtClose(folder);
    return status;
}

nts
FileLock(void *me, void *file, uint64_t at, uint64_t size, int exclusive,
         int unlock)
{
    HANDLE handle = ((OPEN *)file)->handle;
    LARGE_INTEGER offset, length;
    IO_STATUS_BLOCK io;

    UNREFERENCED_PARAMETER(me);
    offset.QuadPart = at;
    length.QuadPart = size;
    if (unlock)
        return NtUnlockFile(handle, &io, &offset, &length, 0);
    return NtLockFile(handle, NULL, NULL, NULL, &io, &offset, &length, 0, TRUE,
                      exclusive != 0);
}

nts
FileList(void *me, void *file, int restart, ps_entry *entry)
{
    OPEN *open = file;
    IO_STATUS_BLOCK io;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(me);
    if (!open->list && !(open->list = malloc(LIST_SIZE)))
        return PS_NO_RESOURCES;
    if (restart)
        open->at = ~0u;
    for (;;) {
        /* Both kinds start the same, only the name is elsewhere */
        ID_BOTH_DIR *with;
        FILE_BOTH_DIR_INFORMATION *without;
        const WCHAR *name;

        if (open->at == ~0u) {
            status = NtQueryDirectoryFile(open->handle, NULL, NULL, NULL, &io,
                                          open->list, LIST_SIZE, open->class,
                                          FALSE, NULL, restart != 0);
            if ((status == STATUS_INVALID_INFO_CLASS ||
                 status == STATUS_NOT_IMPLEMENTED ||
                 status == STATUS_INVALID_PARAMETER ||
                 status == STATUS_NOT_SUPPORTED) &&
                open->class == FileIdBothDirectoryInformation) {
                open->class = FileBothDirectoryInformation;
                continue;
            }
            if (status == STATUS_NO_SUCH_FILE ||
                (status >= 0 && !io.Information))
                return PS_NO_MORE_FILES;
            if (status < 0)
                return status;
            restart = 0;
            open->at = 0;
        }
        with = (PVOID)(open->list + open->at);
        without = (PVOID)with;
        open->at = with->NextEntryOffset ? open->at + with->NextEntryOffset
                                         : ~0u;
        name = open->class == FileIdBothDirectoryInformation ? with->FileName
                                                             : without->FileName;
        if (with->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ||
            with->FileNameLength > sizeof(entry->name))
            continue;
        memset(&entry->info, 0, sizeof(entry->info));
        entry->info.created = with->CreationTime.QuadPart;
        entry->info.accessed = with->LastAccessTime.QuadPart;
        entry->info.written = with->LastWriteTime.QuadPart;
        entry->info.changed = with->ChangeTime.QuadPart;
        entry->info.attributes = with->FileAttributes;
        if (!(with->FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            entry->info.size = with->EndOfFile.QuadPart;
            entry->info.allocated = with->AllocationSize.QuadPart;
        }
        if (open->class == FileIdBothDirectoryInformation)
            entry->info.id = with->FileId.QuadPart;
        entry->length = with->FileNameLength / 2;
        memcpy(entry->name, name, with->FileNameLength);
        return PS_OK;
    }
}

nts
FileSpace(void *me, void *share, uint64_t *total, uint64_t *space)
{
    ULARGE_INTEGER mine, all;

    UNREFERENCED_PARAMETER(me);
    if (!GetDiskFreeSpaceExW(((const SHARE *)share)->path, &mine, &all, NULL))
        return PS_ACCESS_DENIED;
    *total = all.QuadPart;
    *space = mine.QuadPart;
    return PS_OK;
}
