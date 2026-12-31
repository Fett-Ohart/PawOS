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
 * 64-bit programs only, so far.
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
