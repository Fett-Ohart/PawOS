/* amdcheck: is the grafted AMD driver there, and does it answer? Asks only, draws nothing.
 * PawOS 3D, MIT. Build: build.sh makes it next to libdrm.a */
#include <windows.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include "amdgpu_drm.h"

static int fails;
static void say(const char *what, int ok) { printf("%-44s %s\n", what, ok ? "ok" : "FAILED"); fails += !ok; }

int main(void)
{
    drmDevicePtr devices[8];
    int count = drmGetDevices2(0, devices, 8), i, fd = -1;
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("cards with a Linux driver: %d\n", count);
    for (i = 0; i < count; i++)
    {
        drmDevicePtr d = devices[i];
        drmVersionPtr v;
        if (!(d->available_nodes & (1 << DRM_NODE_RENDER))) continue;
        printf("%s: %04x:%04x\n", d->nodes[DRM_NODE_RENDER], d->deviceinfo.pci->vendor_id, d->deviceinfo.pci->device_id);
        if ((fd = open(d->nodes[DRM_NODE_RENDER], O_RDWR | O_CLOEXEC)) < 0) { say("opening it", 0); continue; }
        if (!(v = drmGetVersion(fd))) { say("asking its name", 0); close(fd); fd = -1; continue; }
        printf("driver %s %d.%d\n", v->name, v->version_major, v->version_minor);
        if (!strcmp(v->name, "amdgpu")) { drmFreeVersion(v); break; }
        drmFreeVersion(v);
        close(fd);
        fd = -1;
    }
    if (fd < 0) { printf("no AMD chip here\n"); return 1; }

    /* What the chip says about itself */
    struct drm_amdgpu_info_device dev = {0};
    struct drm_amdgpu_info ask = {0};
    uint32_t working = 0;
    ask.return_pointer = (uintptr_t)&dev; ask.return_size = sizeof(dev); ask.query = AMDGPU_INFO_DEV_INFO;
    say("chip information", !drmCommandWrite(fd, DRM_AMDGPU_INFO, &ask, sizeof(ask)));
    printf("  family %u, revision %x, %u compute units, up to %llu MHz\n", dev.family, dev.external_rev, dev.cu_active_number, (unsigned long long)dev.max_engine_clock / 1000);
    ask.return_pointer = (uintptr_t)&working; ask.return_size = sizeof(working); ask.query = AMDGPU_INFO_ACCEL_WORKING;
    say("3D part awake", !drmCommandWrite(fd, DRM_AMDGPU_INFO, &ask, sizeof(ask)) && working);

    /* Memory of both kinds: get it, see it, write it, read it back */
    for (i = 0; i < 2; i++)
    {
        union drm_amdgpu_gem_create c = {0};
        union drm_amdgpu_gem_mmap m = {0};
        const size_t size = 1 << 20;
        uint32_t *p, bad = 0;
        c.in.bo_size = size; c.in.alignment = 4096;
        c.in.domains = i ? AMDGPU_GEM_DOMAIN_VRAM : AMDGPU_GEM_DOMAIN_GTT;
        c.in.domain_flags = AMDGPU_GEM_CREATE_CPU_ACCESS_REQUIRED;
        if (drmCommandWriteRead(fd, DRM_AMDGPU_GEM_CREATE, &c, sizeof(c))) { say(i ? "graphics memory" : "shared memory", 0); continue; }
        uint32_t handle = c.out.handle;
        m.in.handle = handle;
        if (drmCommandWriteRead(fd, DRM_AMDGPU_GEM_MMAP, &m, sizeof(m)) ||
            (p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.out.addr_ptr)) == MAP_FAILED) { say(i ? "seeing graphics memory" : "seeing shared memory", 0); continue; }
        for (size_t n = 0; n < size / 4; n++) p[n] = (uint32_t)n * 2654435761u;
        for (size_t n = 0; n < size / 4; n++) bad += p[n] != (uint32_t)n * 2654435761u;
        say(i ? "graphics memory, 1 MB written and read" : "shared memory, 1 MB written and read", !bad);
        munmap(p, size);
        drmCloseBufferHandle(fd, handle);
    }

    /* The flags programs wait on */
    uint32_t sync = 0;
    uint64_t cap = 0;
    say("waiting flags", !drmGetCap(fd, DRM_CAP_SYNCOBJ_TIMELINE, &cap) && cap && !drmSyncobjCreate(fd, 0, &sync) &&
        !drmSyncobjSignal(fd, &sync, 1) && !drmSyncobjWait(fd, &sync, 1, 0, 0, NULL) && !drmSyncobjDestroy(fd, sync));
    close(fd);
    printf(fails ? "%d checks failed\n" : "AMD chip ready\n", fails);
    return fails != 0;
}
