/*
 * PROJECT:     PawOS driver graft
 * LICENSE:     MIT (https://spdx.org/licenses/MIT), so that any program or library may use it
 * PURPOSE:     How programs talk to a grafted Linux graphics driver: Linux's own calls, carried by DeviceIoControl
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Open \\.\PawCard0 (PawCard1, ...) with CreateFile, reading and writing, FILE_FLAG_OVERLAPPED. Without that flag
 * NT lets only one thread at a time use the handle, and one that waits for the card would hold up all others.
 * Every call here still finishes before DeviceIoControl returns, but give it an OVERLAPPED with an event anyway.
 *
 *   \\.\PawCard0        Linux's "render node": everything a game needs, nothing that touches the screen
 *   \\.\PawCard0\card   Linux's "card node", cut down to the calls a render node has plus the three for plain picture
 *                       memory (CREATE_DUMB, MAP_DUMB, DESTROY_DUMB). For drivers that have no render node
 *
 * A handle is what an open file is on Linux: memory and contexts belong to it and go when it is closed.
 *
 * Sharing. Where Linux gives a program a file descriptor for memory or a fence (DRM_IOCTL_PRIME_HANDLE_TO_FD, SYNCOBJ_HANDLE_TO_FD) or
 * takes one (PRIME_FD_TO_HANDLE, SYNCOBJ_FD_TO_HANDLE), the number is an ordinary NT handle of the calling program. Close it with
 * CloseHandle. Pass it to another program with DuplicateHandle or by inheritance (SetHandleInformation); the number is only good in the program it
 * was made for. IOCTL, MAP, UNMAP, SIZE and WAIT below work on such a handle too. Two cards share only if one driver runs both.
 *
 * 32-bit programs use the same structures: every number has the same size and place there. Linux's own structures too, as Windows
 * compilers lay them out. Put addresses into 64-bit fields without a sign: (unsigned __int64)(ULONG_PTR)pointer.
 */
#pragma once

/* One of Linux's ioctls. In and out: this structure. DeviceIoControl succeeds if the driver was asked; what the driver
 * said is in result: 0 or more is good, below zero is one of Linux's error numbers. "argument" is the address of
 * Linux's structure for this call, unchanged */
#define IOCTL_PAWDOOR_IOCTL CTL_CODE(FILE_DEVICE_VIDEO, 0x910, METHOD_BUFFERED, FILE_ANY_ACCESS)
struct pawdoor_ioctl
{
    unsigned int request;       /* DRM_IOCTL_VERSION and so on */
    int result;
    unsigned __int64 argument;
};

/* Linux's mmap. In and out: this structure. offset is what the driver gave for it (GEM_MMAP, MAP_DUMB). Always for reading
 * and writing, for as long as the memory exists: the driver doesn't move memory while a program sees it.
 * The driver picks the kind of memory, write combining for the card's own */
#define IOCTL_PAWDOOR_MAP CTL_CODE(FILE_DEVICE_VIDEO, 0x911, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Linux's munmap, always a whole mapping. In and out: this structure, only address counts */
#define IOCTL_PAWDOOR_UNMAP CTL_CODE(FILE_DEVICE_VIDEO, 0x912, METHOD_BUFFERED, FILE_ANY_ACCESS)
struct pawdoor_map
{
    unsigned __int64 offset, size;
    unsigned __int64 address;
    int result, reserved;
};

/* Which card this is. Out: this structure */
#define IOCTL_PAWDOOR_INFO CTL_CODE(FILE_DEVICE_VIDEO, 0x913, METHOD_BUFFERED, FILE_ANY_ACCESS)
struct pawdoor_info
{
    unsigned int size;                                  /* of this structure */
    unsigned int is_pci;                                /* 0: a driver without a card, the next lines are 0 */
    unsigned int vendor, device, subvendor, subdevice, revision;
    unsigned int domain, bus, slot, function;
    int card_minor, render_minor;                       /* Linux's numbers, -1: has none */
    char driver[32];                                    /* "amdgpu" */
};

/* For a shared handle only. How big the memory behind it is, Linux's lseek(fd, 0, SEEK_END). Out: __int64, below zero is an error number */
#define IOCTL_PAWDOOR_SIZE CTL_CODE(FILE_DEVICE_VIDEO, 0x914, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* For a shared handle only: Linux's poll(). A fence: until it is done. Memory: until nobody writes to it any more, with "write" until
 * nobody uses it at all. In and out: this structure. result: 0 done, -62 time is up, -22 this kind can't be waited for */
#define IOCTL_PAWDOOR_WAIT CTL_CODE(FILE_DEVICE_VIDEO, 0x915, METHOD_BUFFERED, FILE_ANY_ACCESS)
struct pawdoor_wait
{
    __int64 nanoseconds;                                /* below zero: as long as it takes */
    int write, result;
};
