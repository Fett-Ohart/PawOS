/*
 * PROJECT:     PawOS Backup
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Files on the computer that runs the tests, with a plug that can be pulled
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../core/pb.h"

struct OS_FILE { int fd; };

/* After this many changes to the disk nothing works any more, -1 is never. The last write is only half there. */
long test_plug = -1;
long test_changes;
PB_STATUS test_plug_status = PB_IO;

static int dead(void)
{
    if (test_plug >= 0 && test_changes >= test_plug)
        return 1;
    test_changes++;
    return 0;
}
static int gone(void) { return test_plug >= 0 && test_changes >= test_plug && test_plug_status == PB_IO; }

static PB_STATUS why(void) { return errno == ENOENT ? PB_NOT_FOUND : errno == ENOSPC ? PB_FULL : PB_IO; }
static PB_STATUS make(int fd, OS_FILE **file)
{
    if (fd < 0) return why();
    *file = malloc(sizeof(**file)); (*file)->fd = fd;
    return PB_OK;
}
PB_STATUS os_create(const char *path, OS_FILE **file) { return dead() ? test_plug_status : make(open(path, O_CREAT | O_TRUNC | O_RDWR, 0600), file); }
PB_STATUS os_open(const char *path, int fromdisk, OS_FILE **file) { (void)fromdisk; return gone() ? PB_IO : make(open(path, O_RDONLY), file); }
PB_STATUS os_lock(const char *path, OS_FILE **file)
{
    PB_STATUS status = make(open(path, O_CREAT | O_RDWR, 0600), file);
    if (!status && flock((*file)->fd, LOCK_EX | LOCK_NB)) { os_close(*file); return PB_BUSY; }
    return status;
}
PB_STATUS os_write(OS_FILE *file, const void *data, size_t size)
{
    if (dead()) { if (write(file->fd, data, size / 2) < 0) {} return test_plug_status; }
    return write(file->fd, data, size) == (ssize_t)size ? PB_OK : why();
}
PB_STATUS os_read(OS_FILE *file, uint64_t offset, void *data, size_t size)
{
    return !gone() && pread(file->fd, data, size, offset) == (ssize_t)size ? PB_OK : PB_IO;
}
uint64_t os_size(OS_FILE *file) { struct stat st; return fstat(file->fd, &st) ? 0 : st.st_size; }
PB_STATUS os_flush(OS_FILE *file) { (void)file; return dead() ? test_plug_status : PB_OK; }
void os_close(OS_FILE *file) { close(file->fd); free(file); }
PB_STATUS os_rename(const char *from, const char *to) { return dead() ? test_plug_status : rename(from, to) ? why() : PB_OK; }
PB_STATUS os_delete(const char *path) { return gone() ? PB_IO : (test_changes++, unlink(path)) ? why() : PB_OK; }
PB_STATUS os_mkdir(const char *path) { return dead() ? test_plug_status : mkdir(path, 0700) && errno != EEXIST ? why() : PB_OK; }
PB_STATUS os_list(const char *path, OS_LIST callback, void *context)
{
    DIR *dir = gone() ? NULL : opendir(path);
    struct dirent *entry;
    if (!dir) return gone() ? PB_IO : why();
    while ((entry = readdir(dir)))
    {
        char full[4096]; struct stat st;
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        snprintf(full, sizeof(full), "%s/%s", path, entry->d_name);
        if (!stat(full, &st)) callback(context, entry->d_name, st.st_size, S_ISDIR(st.st_mode));
    }
    closedir(dir);
    return PB_OK;
}
int os_random(void *data, size_t size)
{
    uint8_t *p = data;
    while (size) { size_t n = size > 256 ? 256 : size; if (getrandom(p, n, 0) != (ssize_t)n) return 0; p += n; size -= n; }
    return 1;
}
