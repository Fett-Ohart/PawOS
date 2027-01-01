/*
 * PROJECT:     PawOS 3D
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     A pretend AMD chip for tests: says yes to everything and draws nothing. Never in what people get
 * COPYRIGHT:   Copyright 2026 Rune Paw. The answers come from Mesa's drm-shim (Copyright 2023 Google LLC, MIT)
 *
 * Shows whether Mesa starts, compiles shaders and presents in PawOS on a PC without the chip. The pictures stay empty.
 */
#include <windows.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <xf86drm.h>
#include "drm-uapi/amdgpu_drm.h"
#include "common/amdgpu_devices.h"
#include "pawdoor.h"

#define MAX_THINGS 65536
static struct { void *memory; uint64_t size; } bos[MAX_THINGS];
static uint64_t points[MAX_THINGS];
static LONG last_bo, last_sync, last_context;
static const struct amdgpu_device *chip;

static int info(const struct drm_amdgpu_info *i)
{
    void *out = (void *)(uintptr_t)i->return_pointer;
    uint32_t *numbers = out;
#define GIVE(what) memcpy(out, &(what), min(sizeof(what), i->return_size))
    switch (i->query)
    {
        case AMDGPU_INFO_ACCEL_WORKING: case AMDGPU_INFO_HW_IP_COUNT: numbers[0] = 1; return 0;
        case AMDGPU_INFO_HW_IP_INFO:
            if (i->query_hw_ip.type == AMDGPU_HW_IP_GFX) GIVE(chip->hw_ip_gfx);
            if (i->query_hw_ip.type == AMDGPU_HW_IP_COMPUTE) GIVE(chip->hw_ip_compute);
            if (i->query_hw_ip.type == AMDGPU_HW_IP_DMA)
            {
                /* The copy engine: Mesa brings finished pictures to the window with it */
                struct drm_amdgpu_info_hw_ip copy = {.hw_ip_version_major = 4, .hw_ip_version_minor = 1,
                                                     .ib_start_alignment = 256, .ib_size_alignment = 4, .available_rings = 1};
                GIVE(copy);
            }
            return 0;
        case AMDGPU_INFO_FW_VERSION:
            if (i->query_fw.fw_type == AMDGPU_INFO_FW_GFX_ME) GIVE(chip->fw_gfx_me);
            if (i->query_fw.fw_type == AMDGPU_INFO_FW_GFX_PFP) GIVE(chip->fw_gfx_pfp);
            if (i->query_fw.fw_type == AMDGPU_INFO_FW_GFX_MEC) GIVE(chip->fw_gfx_mec);
            return 0;
        case AMDGPU_INFO_READ_MMR_REG:
            for (uint32_t r = 0; r < i->read_mmr_reg.count; r++)
                for (uint32_t j = numbers[r] = 0; j < chip->mmr_reg_count; j++)
                    if (chip->mmr_regs[j * 3] == i->read_mmr_reg.dword_offset + r && chip->mmr_regs[j * 3 + 1] == i->read_mmr_reg.instance)
                        numbers[r] = chip->mmr_regs[j * 3 + 2];
            return 0;
        case AMDGPU_INFO_DEV_INFO: GIVE(chip->dev); return 0;
        case AMDGPU_INFO_MEMORY:
        {
            struct drm_amdgpu_memory_info m = chip->mem;
            struct drm_amdgpu_heap_info *heaps[] = {&m.vram, &m.cpu_accessible_vram, &m.gtt};
            for (int h = 0; h < 3; h++)
            {
                heaps[h]->usable_heap_size = heaps[h]->total_heap_size;
                heaps[h]->heap_usage = 0;
                heaps[h]->max_allocation = heaps[h]->total_heap_size * 3 / 4;
            }
            GIVE(m);
            return 0;
        }
        case AMDGPU_INFO_VIDEO_CAPS: return 0;
    }
    fprintf(stderr, "pretend chip: question %x not answered\n", i->query);
    return -22;
}

/* The work counts as done at once: raise the points it would have raised */
static void submit(union drm_amdgpu_cs *cs)
{
    uint64_t *chunks = (void *)(uintptr_t)cs->in.chunks;
    for (uint32_t i = 0; i < cs->in.num_chunks; i++)
    {
        struct drm_amdgpu_cs_chunk *chunk = (void *)(uintptr_t)chunks[i];
        struct drm_amdgpu_cs_chunk_syncobj *s = (void *)(uintptr_t)chunk->chunk_data;
        if (getenv("PAWDRM_TRACE") && !strcmp(getenv("PAWDRM_TRACE"), "all"))
            fprintf(stderr, "pretend chip: work part %u, kind %x, %u words\n", i, chunk->chunk_id, chunk->length_dw);
        if (chunk->chunk_id == AMDGPU_CHUNK_ID_SYNCOBJ_TIMELINE_SIGNAL)
            for (uint32_t n = 0; n < chunk->length_dw * 4 / sizeof(*s); n++) points[s[n].handle % MAX_THINGS] = s[n].point;
    }
    cs->out.handle = 1;
}

static int call(uint32_t request, void *arg)
{
    uint32_t nr = request & 0xff;
    /* Linux copies nothing in or out when the direction bits are missing, so the real driver would see zeros */
    if ((request >> 16 & 0x3fff) && !(request >> 30))
    {
        fprintf(stderr, "pretend: call %08x has a size but no direction\n", request);
        return -22;
    }
    switch (nr)
    {
        case 0x00:
        {
            drm_version_t *v = arg;
            v->version_major = 3;
            v->version_minor = 64;
            if (v->name && v->name_len >= 6) memcpy(v->name, "amdgpu", 6);
            v->name_len = 6;
            v->date_len = v->desc_len = 0;
            return 0;
        }
        case 0x09: return 0;                                                        /* GEM_CLOSE */
        case 0x0c: ((struct drm_get_cap *)arg)->value = 1; return 0;
        case 0xbf: ((struct drm_syncobj_create *)arg)->handle = InterlockedIncrement(&last_sync); return 0;
        case 0xc3: ((struct drm_syncobj_wait *)arg)->first_signaled = 0; return 0;
        case 0xca: ((struct drm_syncobj_timeline_wait *)arg)->first_signaled = 0; return 0;
        case 0xcb: case 0xcd:                                                       /* QUERY, TIMELINE_SIGNAL */
        {
            struct drm_syncobj_timeline_array *a = arg;
            uint32_t *handles = (void *)(uintptr_t)a->handles;
            uint64_t *values = (void *)(uintptr_t)a->points;
            for (uint32_t i = 0; i < a->count_handles; i++)
                if (nr == 0xcb) values[i] = points[handles[i] % MAX_THINGS];
                else points[handles[i] % MAX_THINGS] = values[i];
            return 0;
        }
        case 0xc0: case 0xc4: case 0xc5: case 0xcc: return 0;
        case 0x40 + DRM_AMDGPU_GEM_CREATE:
        {
            union drm_amdgpu_gem_create *c = arg;
            uint64_t size = c->in.bo_size;
            uint32_t handle = InterlockedIncrement(&last_bo) % MAX_THINGS;
            bos[handle].memory = VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            bos[handle].size = size;
            c->out.handle = handle;
            return bos[handle].memory ? 0 : -12;
        }
        case 0x40 + DRM_AMDGPU_GEM_MMAP: ((union drm_amdgpu_gem_mmap *)arg)->out.addr_ptr = (uint64_t)((union drm_amdgpu_gem_mmap *)arg)->in.handle << 32; return 0;
        case 0x40 + DRM_AMDGPU_INFO: return info(arg);
        case 0x40 + DRM_AMDGPU_CTX: if (((union drm_amdgpu_ctx *)arg)->in.op == AMDGPU_CTX_OP_ALLOC_CTX) ((union drm_amdgpu_ctx *)arg)->out.alloc.ctx_id = InterlockedIncrement(&last_context); return 0;
        case 0x40 + DRM_AMDGPU_CS: submit(arg); return 0;
        case 0x40 + DRM_AMDGPU_WAIT_CS: ((union drm_amdgpu_wait_cs *)arg)->out.status = 0; return 0;
        case 0x40 + DRM_AMDGPU_GEM_VA: case 0x40 + DRM_AMDGPU_GEM_METADATA: case 0x40 + DRM_AMDGPU_GEM_WAIT_IDLE: case 0x40 + DRM_AMDGPU_BO_LIST:
        case 0x40 + DRM_AMDGPU_GEM_OP: case 0x40 + DRM_AMDGPU_VM: case 0x40 + DRM_AMDGPU_SCHED: case 0x40 + DRM_AMDGPU_WAIT_FENCES: return 0;
    }
    fprintf(stderr, "pretend: call %02x isn't there\n", nr);
    return -22;
}

int pawdrm_pretend(DWORD code, void *data)
{
    if (!chip)
        for (uint32_t i = 0; i < num_amdgpu_devices; i++)
            if (!_stricmp(amdgpu_devices[i].name, getenv("PAWDRM_CHIP") ? getenv("PAWDRM_CHIP") : "raven")) chip = &amdgpu_devices[i];
    if (code == IOCTL_PAWDOOR_IOCTL)
    {
        struct pawdoor_ioctl *c = data;
        c->result = call(c->request, (void *)(uintptr_t)c->argument);
    }
    else if (code == IOCTL_PAWDOOR_MAP)
    {
        struct pawdoor_map *m = data;
        m->address = (uintptr_t)bos[m->offset >> 32].memory;
        m->result = m->address ? 0 : -22;
    }
    else if (code == IOCTL_PAWDOOR_INFO)
    {
        struct pawdoor_info i = {sizeof(i), 1, 0x1002, 0x15d8, 0, 0, 0xc2, 0, 4, 0, 0, 0, 128, "amdgpu"};
        *(struct pawdoor_info *)data = i;
    }
    return 0;
}
