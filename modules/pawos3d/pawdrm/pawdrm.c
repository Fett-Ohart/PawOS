/*
 * PROJECT:     PawOS 3D
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Lets libdrm and Mesa's Linux drivers talk to a grafted Linux graphics driver through \\.\PawCard0
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Mesa calls open, close, dup, ioctl and mmap with small numbers for files. The card's handles get numbers from
 * FIRST_FD on; everything below goes to the C library as before. The linker sends the calls here (--wrap=open and so on).
 */
#include <windows.h>
#include <winioctl.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xf86drm.h>
#include "pawdoor.h"
#include "sys/mman.h"

#define FIRST_FD 0x10000
#define MAX_FDS 1024
#define MAX_CARDS 8
#define DOOR "\\\\.\\PawCard"

/* Handles are shared by dup: on Linux both numbers mean the same open file, and so they do for NT */
static HANDLE files[MAX_FDS];
static SRWLOCK lock = SRWLOCK_INIT;

int __real_open(const char *path, int flags, ...);
int __real_close(int fd);
int __real_dup(int fd);

#ifdef PAWDRM_PRETEND
/* For tests, see pretend.c: no door and no chip, only answers */
int pawdrm_pretend(DWORD code, void *data);
static HANDLE open_door(const char *name)
{
    if (name[strlen(DOOR)] == '0') return CreateEventA(NULL, TRUE, FALSE, NULL);
    SetLastError(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
}
#else
static HANDLE open_door(const char *name)
{
    return CreateFileA(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_FLAG_OVERLAPPED, NULL);
}
#endif

/* the log must be on the disk before the chip gets a chance to freeze the PC */
static void keep(void)
{
    fflush(stderr);
    _commit(_fileno(stderr));
}

static int trace(void)
{
    static int on = -1;
    if (on < 0)
    {
        /* PAWDRM_TRACE=1 writes down what failed, PAWDRM_TRACE=all every call */
        const char *want = getenv("PAWDRM_TRACE");
        on = !want ? 0 : strcmp(want, "all") ? 1 : 2;
    }
    return on;
}

static int new_fd(HANDLE handle)
{
    int i, fd = -1;
    AcquireSRWLockExclusive(&lock);
    for (i = 0; i < MAX_FDS; i++)
        if (!files[i])
        {
            files[i] = handle;
            fd = FIRST_FD + i;
            break;
        }
    ReleaseSRWLockExclusive(&lock);
    if (fd < 0)
    {
        CloseHandle(handle);
        errno = EMFILE;
    }
    return fd;
}

static HANDLE handle_of(int fd)
{
    HANDLE handle = NULL;
    if (fd >= FIRST_FD && fd < FIRST_FD + MAX_FDS)
    {
        AcquireSRWLockShared(&lock);
        handle = files[fd - FIRST_FD];
        ReleaseSRWLockShared(&lock);
    }
    if (!handle) errno = EBADF;
    return handle;
}

int __wrap_open(const char *path, int flags, ...)
{
    HANDLE handle;
    int mode = 0;

    if (_strnicmp(path, DOOR, strlen(DOOR)))
    {
        if (flags & _O_CREAT)
        {
            va_list args;
            va_start(args, flags);
            mode = va_arg(args, int);
            va_end(args);
        }
        return __real_open(path, flags, mode);
    }
    handle = open_door(path);
    if (handle == INVALID_HANDLE_VALUE)
    {
        errno = GetLastError() == ERROR_ACCESS_DENIED ? EACCES : ENOENT;
        return -1;
    }
    return new_fd(handle);
}

int __wrap_close(int fd)
{
    HANDLE handle;
    if (fd < FIRST_FD) return __real_close(fd);
    if (!handle_of(fd)) return -1;
    AcquireSRWLockExclusive(&lock);
    handle = files[fd - FIRST_FD];
    files[fd - FIRST_FD] = NULL;
    ReleaseSRWLockExclusive(&lock);
    if (handle) CloseHandle(handle);
    return 0;
}

int __wrap_dup(int fd)
{
    HANDLE handle, copy;
    if (fd < FIRST_FD) return __real_dup(fd);
    if (!(handle = handle_of(fd))) return -1;
    if (!DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        errno = EMFILE;
        return -1;
    }
    return new_fd(copy);
}

/* Returns 0 if the driver was asked, else one of errno's numbers. One event per thread, kept until the program ends */
static int ask(HANDLE handle, DWORD code, void *data, DWORD size)
{
    static __thread HANDLE event;
    OVERLAPPED overlapped = {0};
    DWORD got;

#ifdef PAWDRM_PRETEND
    return pawdrm_pretend(code, data);
#endif
    if (!event && !(event = CreateEventA(NULL, TRUE, FALSE, NULL))) return ENOMEM;
    overlapped.hEvent = event;
    if (DeviceIoControl(handle, code, data, size, data, size, &got, &overlapped)) return 0;
    if (GetLastError() == ERROR_IO_PENDING && GetOverlappedResult(handle, &overlapped, &got, TRUE)) return 0;
    return EIO;
}

/* Linux's error numbers are the same as the C library's up to 34. The others that Mesa looks at: */
static int errno_of(int linux_error)
{
    switch (linux_error)
    {
        case 35: return EDEADLK;
        case 36: return ENAMETOOLONG;
        case 38: return ENOSYS;
        case 61: return ENODATA;
        case 62: return ETIME;
        case 75: return EOVERFLOW;
        case 95: return EOPNOTSUPP;
        case 103: return ECONNABORTED;
        case 110: return ETIMEDOUT;
        case 114: return EALREADY;
        case 115: return EINPROGRESS;
        case 125: return ECANCELED;
        case 512: return EINTR;     /* ERESTARTSYS */
    }
    return linux_error > 34 ? EINVAL : linux_error;
}

int ioctl(int fd, unsigned long request, ...)
{
    struct pawdoor_ioctl call = {0};
    HANDLE handle = handle_of(fd);
    va_list args;
    int error;

    if (!handle) return -1;
    va_start(args, request);
    call.request = request;
    call.argument = (uintptr_t)va_arg(args, void *);
    va_end(args);

    if ((request & 0xff) == 0x44 && trace())
    {
        fprintf(stderr, "pawdrm: sending work\n");
        keep();
    }
    error = ask(handle, IOCTL_PAWDOOR_IOCTL, &call, sizeof(call));
    if (trace() + (error || call.result < 0) > 1 && trace())
    {
        fprintf(stderr, "pawdrm: ioctl %02lx, %lu bytes: %d (asked: %d)\n", request & 0xff, (request >> 16) & 0x3fff,
                call.result, error);
        keep();
    }
    if (error || call.result < 0)
    {
        errno = error ? error : errno_of(-call.result);
        return -1;
    }
    return call.result;
}

/* munmap gets only an address, so remember whose it was. Intel's driver gives mappings back in pieces: a mapping goes
 * when all of its pieces are back */
static struct mapping { char *address; HANDLE handle; size_t left, size; struct mapping *next; } *mappings;

void *pawdrm_mmap(void *address, size_t length, int protection, int flags, int fd, uint64_t offset)
{
    struct pawdoor_map map = {0};
    struct mapping *mapping;
    HANDLE handle, copy;
    int error;

    if (flags & MAP_ANONYMOUS)
    {
        address = VirtualAlloc(NULL, length, protection == PROT_NONE ? MEM_RESERVE : MEM_RESERVE | MEM_COMMIT,
                               protection == PROT_NONE ? PAGE_NOACCESS : PAGE_READWRITE);
        if (address) return address;
        errno = ENOMEM;
        return MAP_FAILED;
    }
    if (flags & MAP_FIXED)
    {
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (!(handle = handle_of(fd))) return MAP_FAILED;
    /* A mapping outlives its file's number on Linux, so it keeps a handle of its own */
    if (!(mapping = malloc(sizeof(*mapping))) ||
        !DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        free(mapping);
        errno = ENOMEM;
        return MAP_FAILED;
    }
    map.offset = offset;
    map.size = length;
    error = ask(copy, IOCTL_PAWDOOR_MAP, &map, sizeof(map));
    if (error || map.result < 0)
    {
        if (trace()) fprintf(stderr, "pawdrm: mmap of %zu at %llx: %d (asked: %d)\n", length, offset, map.result, error);
        CloseHandle(copy);
        free(mapping);
        errno = error ? error : errno_of(-map.result);
        return MAP_FAILED;
    }
    mapping->address = (char *)(uintptr_t)map.address;
    mapping->size = mapping->left = (length + 0xfff) & ~(size_t)0xfff;
    mapping->handle = copy;
    AcquireSRWLockExclusive(&lock);
    mapping->next = mappings;
    mappings = mapping;
    ReleaseSRWLockExclusive(&lock);
    return mapping->address;
}

int pawdrm_munmap(void *address, size_t length)
{
    struct pawdoor_map map = {0};
    struct mapping **link, *mapping;
    int error;

    AcquireSRWLockExclusive(&lock);
    for (link = &mappings; (mapping = *link) && (size_t)((char *)address - mapping->address) >= mapping->size; link = &mapping->next) {}
    length = (length + 0xfff) & ~(size_t)0xfff;
    if (mapping && length < mapping->left)
    {
        mapping->left -= length;
        ReleaseSRWLockExclusive(&lock);
        return 0;
    }
    if (mapping) *link = mapping->next;
    ReleaseSRWLockExclusive(&lock);
    if (!mapping)
    {
        if (VirtualFree(address, 0, MEM_RELEASE)) return 0;
        errno = EINVAL;
        return -1;
    }
    map.address = (uintptr_t)mapping->address;
    error = ask(mapping->handle, IOCTL_PAWDOOR_UNMAP, &map, sizeof(map));
    CloseHandle(mapping->handle);
    free(mapping);
    if (error || map.result < 0)
    {
        errno = error ? error : errno_of(-map.result);
        return -1;
    }
    return 0;
}

/* Two things from Linux's C library that libdrm uses and mingw doesn't have */
FILE *open_memstream(char **text, size_t *size)
{
    /* Only the names of picture formats are made with it. No name is fine too */
    *text = NULL;
    *size = 0;
    errno = ENOSYS;
    return NULL;
}

ssize_t getline(char **line, size_t *size, FILE *file)
{
    size_t length = 0;
    int c;
    while ((c = fgetc(file)) != EOF)
    {
        if (length + 2 > *size)
        {
            char *bigger = realloc(*line, *size + 256);
            if (!bigger) return -1;
            *line = bigger;
            *size += 256;
        }
        (*line)[length++] = (char)c;
        if (c == '\n') break;
    }
    if (!length) return -1;
    (*line)[length] = 0;
    return length;
}

/* libdrm finds cards by looking around in /dev and /sys. Here the driver itself says what it is */
struct card
{
    drmDevice device;
    char *nodes[DRM_NODE_MAX];
    char names[DRM_NODE_MAX][32];
    drmPciBusInfo bus;
    drmPciDeviceInfo info;
};

static int get_card(HANDLE handle, int number, drmDevicePtr *device)
{
    struct pawdoor_info info = {0};
    struct card *card;
    int error = ask(handle, IOCTL_PAWDOOR_INFO, &info, sizeof(info));

    if (error) return -error;
    if (!(card = calloc(1, sizeof(*card)))) return -ENOMEM;
    card->device.nodes = card->nodes;
    if (info.render_minor >= 0)
    {
        card->device.available_nodes |= 1 << DRM_NODE_RENDER;
        snprintf(card->names[DRM_NODE_RENDER], sizeof(card->names[0]), DOOR "%d", number);
    }
    if (info.card_minor >= 0)
    {
        card->device.available_nodes |= 1 << DRM_NODE_PRIMARY;
        snprintf(card->names[DRM_NODE_PRIMARY], sizeof(card->names[0]), DOOR "%d\\card", number);
    }
    for (int i = 0; i < DRM_NODE_MAX; i++) card->nodes[i] = card->names[i];
    card->device.bustype = info.is_pci ? DRM_BUS_PCI : DRM_BUS_PLATFORM;
    card->bus.domain = info.domain;
    card->bus.bus = info.bus;
    card->bus.dev = info.slot;
    card->bus.func = info.function;
    card->info.vendor_id = info.vendor;
    card->info.device_id = info.device;
    card->info.subvendor_id = info.subvendor;
    card->info.subdevice_id = info.subdevice;
    card->info.revision_id = info.revision;
    card->device.businfo.pci = &card->bus;
    card->device.deviceinfo.pci = &card->info;
    *device = &card->device;
    return 0;
}

int drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices)
{
    int count = 0;
    for (int i = 0; i < MAX_CARDS; i++)
    {
        char name[32];
        HANDLE handle;
        drmDevicePtr device;

        snprintf(name, sizeof(name), DOOR "%d", i);
        handle = open_door(name);
        if (handle == INVALID_HANDLE_VALUE) continue;
        if (!get_card(handle, i, &device))
        {
            if (!devices) drmFreeDevice(&device);
            else if (count < max_devices) devices[count] = device;
            else drmFreeDevice(&device);
            count++;
        }
        CloseHandle(handle);
    }
    return devices && count > max_devices ? max_devices : count;
}

static int same_card(drmDevicePtr a, drmDevicePtr b)
{
    return a->bustype == b->bustype && !memcmp(a->businfo.pci, b->businfo.pci, sizeof(drmPciBusInfo));
}

int drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device)
{
    drmDevicePtr all[MAX_CARDS], mine;
    HANDLE handle = handle_of(fd);
    int count, error;

    if (!handle) return -EBADF;
    if ((error = get_card(handle, 0, &mine))) return error;
    /* The handle doesn't know its card's number, the list does */
    count = drmGetDevices2(flags, all, MAX_CARDS);
    *device = NULL;
    for (int i = 0; i < count; i++)
        if (!*device && same_card(all[i], mine)) *device = all[i];
        else drmFreeDevice(&all[i]);
    if (*device) drmFreeDevice(&mine);
    else *device = mine;
    return 0;
}

/* The "device number" is the N of PawCardN, see Mesa's radv_physical_device.c */
int drmGetDeviceFromDevId(dev_t number, uint32_t flags, drmDevicePtr *device)
{
    char name[32];
    HANDLE handle;
    int error;
    snprintf(name, sizeof(name), DOOR "%d", (int)number);
    handle = open_door(name);
    if (handle == INVALID_HANDLE_VALUE) return -ENODEV;
    error = get_card(handle, (int)number, device);
    CloseHandle(handle);
    return error;
}

int drmGetDevice(int fd, drmDevicePtr *device) { return drmGetDevice2(fd, 0, device); }
int drmGetDevices(drmDevicePtr devices[], int max_devices) { return drmGetDevices2(0, devices, max_devices); }

void drmFreeDevice(drmDevicePtr *device)
{
    if (device) free(*device);
    if (device) *device = NULL;
}

void drmFreeDevices(drmDevicePtr devices[], int count)
{
    for (int i = 0; devices && i < count; i++) drmFreeDevice(&devices[i]);
}

int drmGetNodeTypeFromFd(int fd) { return handle_of(fd) ? DRM_NODE_RENDER : -1; }

static char *node_name(int fd, int node)
{
    drmDevicePtr device;
    char *name;
    if (drmGetDevice2(fd, 0, &device)) return NULL;
    name = device->available_nodes & (1 << node) ? strdup(device->nodes[node]) : NULL;
    drmFreeDevice(&device);
    return name;
}

char *drmGetPrimaryDeviceNameFromFd(int fd) { return node_name(fd, DRM_NODE_PRIMARY); }
char *drmGetRenderDeviceNameFromFd(int fd) { return node_name(fd, DRM_NODE_RENDER); }
char *drmGetDeviceNameFromFd2(int fd) { return node_name(fd, DRM_NODE_RENDER); }
