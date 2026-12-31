/*
 * PROJECT:     PawOS, additions to the WinBtrfs driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What the Disk Defragmenter needs: a map of the free room, where a file lies, moving pieces
 *              of a file, and telling an SSD which room is free
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Moving copies the bytes as they lie on the disk (compressed data stays compressed), checks them against their
 * checksums, and then points the file to the copy. Btrfs keeps the old place until the next commit is on the disk,
 * so a power cut at any moment leaves a whole file behind. Contents, dates and the cache don't change.
 *
 * What a snapshot or another file shares is never moved: it would have to exist twice from then on.
 */

#include "btrfs_drv.h"
#include "btrfsioctl.h"

// One call holds the file's lock, so keep it short
#define MAX_MOVE 0x4000000 // 64 MB
#define COPY_UNIT 0x100000 // 1 MB

typedef struct {
    LIST_ENTRY list_entry;
    uint64_t file_offset;
    uint64_t num_bytes;
    uint64_t src;
    uint64_t dest;
    uint64_t disk_bytes;
    uint64_t old_bytenr;
    uint64_t ram_bytes;
    uint64_t offset;
    uint8_t compression;
    uint8_t type;
    bool again; // the same compressed extent as an earlier piece, already copied
    void* csum;
} move_piece;

static bool may_defrag(PIRP Irp) {
    return SeSinglePrivilegeCheck(RtlConvertLongToLuid(SE_MANAGE_VOLUME_PRIVILEGE), Irp->RequestorMode);
}

static uint32_t chunk_data_stripes(chunk* c) {
    uint64_t type = c->chunk_item->type;
    uint32_t n = c->chunk_item->num_stripes;

    if (type & BTRFS_BLOCK_GROUP_RAID0)
        return max(1, n);
    else if (type & BTRFS_BLOCK_GROUP_RAID10)
        return max(1, n / max(1, c->chunk_item->sub_stripes));
    else if (type & BTRFS_BLOCK_GROUP_RAID5)
        return n > 1 ? n - 1 : 1;
    else if (type & BTRFS_BLOCK_GROUP_RAID6)
        return n > 2 ? n - 2 : 1;
    else
        return 1;
}

static bool chunk_takes_files(device_extension* Vcb, chunk* c) {
    return !c->readonly && !c->reloc && c->chunk_item->type == Vcb->data_flags;
}

static NTSTATUS load_chunk_space(device_extension* Vcb, chunk* c, PIRP Irp) {
    NTSTATUS Status;

    if (c->cache_loaded)
        return STATUS_SUCCESS;

    Status = load_cache_chunk(Vcb, c, Irp);
    if (!NT_SUCCESS(Status))
        ERR("load_cache_chunk returned %08lx\n", Status);

    return Status;
}

NTSTATUS defrag_get_space_map(device_extension* Vcb, void* buf, ULONG inlen, ULONG outlen, ULONG_PTR* retlen, PIRP Irp) {
    NTSTATUS Status;
    btrfs_space_map_in in;
    btrfs_space_map* map = buf;
    LIST_ENTRY* le;
    chunk* c = NULL;
    uint32_t room, i;

    if (!buf || inlen < sizeof(btrfs_space_map_in))
        return STATUS_INVALID_PARAMETER;

    if (outlen < sizeof(btrfs_space_map))
        return STATUS_BUFFER_TOO_SMALL;

    if (!may_defrag(Irp))
        return STATUS_PRIVILEGE_NOT_HELD;

    in = *(btrfs_space_map_in*)buf;
    room = (outlen - offsetof(btrfs_space_map, free[0])) / sizeof(btrfs_space_range);

    ExAcquireResourceSharedLite(&Vcb->tree_lock, true);
    ExAcquireResourceSharedLite(&Vcb->chunk_lock, true);

    le = Vcb->chunks.Flink; // in the order of their addresses
    while (le != &Vcb->chunks) {
        chunk* c2 = CONTAINING_RECORD(le, chunk, list_entry);

        if (c2->offset >= in.address && (!c || c2->offset < c->offset))
            c = c2;

        le = le->Flink;
    }

    if (!c) {
        Status = STATUS_NO_MORE_ENTRIES;
        goto end;
    }

    acquire_chunk_lock(c, Vcb);

    Status = load_chunk_space(Vcb, c, Irp);
    if (!NT_SUCCESS(Status)) {
        release_chunk_lock(c, Vcb);
        goto end;
    }

    RtlZeroMemory(map, offsetof(btrfs_space_map, free[0]));
    map->address = c->offset;
    map->length = c->chunk_item->length;
    map->type = c->chunk_item->type;
    map->num_stripes = c->chunk_item->num_stripes;
    map->data_stripes = chunk_data_stripes(c);
    map->can_move_here = chunk_takes_files(Vcb, c);

    for (i = 0; i < c->chunk_item->num_stripes && i < BTRFS_SPACE_MAP_STRIPES; i++) {
        map->stripes[i].dev_id = c->chunk_item->stripe[i].devid;
        map->stripes[i].offset = c->chunk_item->stripe[i].offset;
    }

    le = c->space.Flink;
    while (le != &c->space) {
        space* s = CONTAINING_RECORD(le, space, list_entry);

        if (map->total_free >= in.skip && map->num_free < room) {
            map->free[map->num_free].address = s->address;
            map->free[map->num_free].length = s->size;
            map->num_free++;
        }

        map->total_free++;
        le = le->Flink;
    }

    release_chunk_lock(c, Vcb);

    *retlen = offsetof(btrfs_space_map, free[0]) + (map->num_free * sizeof(btrfs_space_range));
    Status = STATUS_SUCCESS;

end:
    ExReleaseResourceLite(&Vcb->chunk_lock);
    ExReleaseResourceLite(&Vcb->tree_lock);

    return Status;
}

static NTSTATUS check_file(device_extension* Vcb, PFILE_OBJECT FileObject, PIRP Irp) {
    fcb* fcb = FileObject ? FileObject->FsContext : NULL;

    if (!fcb || !FileObject->FsContext2 || fcb == Vcb->volume_fcb || fcb->ads || fcb->type != BTRFS_FT_REG_FILE)
        return STATUS_INVALID_PARAMETER;

    if (!may_defrag(Irp))
        return STATUS_PRIVILEGE_NOT_HELD;

    return STATUS_SUCCESS;
}

static bool can_move_file(device_extension* Vcb, fcb* fcb, PIRP Irp) {
    // the paging file is written without taking any locks
    return !Vcb->readonly && !fcb->deleted && !(fcb->Header.Flags2 & FSRTL_FLAG2_IS_PAGING_FILE) &&
           !is_subvol_readonly(fcb->subvol, Irp);
}

NTSTATUS defrag_get_layout(device_extension* Vcb, PFILE_OBJECT FileObject, void* buf, ULONG inlen, ULONG outlen, ULONG_PTR* retlen, PIRP Irp) {
    NTSTATUS Status;
    fcb* fcb;
    btrfs_layout* layout = buf;
    uint64_t start;
    uint32_t room;
    LIST_ENTRY* le;

    if (!buf || inlen < sizeof(uint64_t))
        return STATUS_INVALID_PARAMETER;

    if (outlen < sizeof(btrfs_layout))
        return STATUS_BUFFER_TOO_SMALL;

    Status = check_file(Vcb, FileObject, Irp);
    if (!NT_SUCCESS(Status))
        return Status;

    fcb = FileObject->FsContext;
    start = *(uint64_t*)buf;
    room = (outlen - offsetof(btrfs_layout, extents[0])) / sizeof(btrfs_layout_extent);

    RtlZeroMemory(layout, offsetof(btrfs_layout, extents[0]));

    ExAcquireResourceSharedLite(&Vcb->tree_lock, true);
    ExAcquireResourceSharedLite(fcb->Header.Resource, true);

    layout->can_move = can_move_file(Vcb, fcb, Irp);

    le = fcb->extents.Flink;
    while (le != &fcb->extents) {
        extent* ext = CONTAINING_RECORD(le, extent, list_entry);
        struct btrfs_file_extent_item* ed = &ext->extent_data;

        if (!ext->ignore && ext->offset >= start && ed->type != BTRFS_FILE_EXTENT_INLINE && ed->disk_num_bytes != 0) {
            btrfs_layout_extent* e;

            if (layout->num_extents == room) {
                layout->more = true;
                break;
            }

            e = &layout->extents[layout->num_extents++];
            RtlZeroMemory(e, sizeof(*e));
            e->file_offset = ext->offset;
            e->num_bytes = ed->num_bytes;

            if (ed->compression == BTRFS_COMPRESS_NONE) {
                e->address = ed->disk_bytenr + ed->offset;
                e->disk_bytes = ed->num_bytes;
            } else {
                e->address = ed->disk_bytenr;
                e->disk_bytes = ed->disk_num_bytes;
                e->flags |= BTRFS_LAYOUT_COMPRESSED;
            }

            if (!ext->unique)
                e->flags |= BTRFS_LAYOUT_SHARED;

            if (ed->type == BTRFS_FILE_EXTENT_PREALLOC)
                e->flags |= BTRFS_LAYOUT_PREALLOC;
        }

        le = le->Flink;
    }

    ExReleaseResourceLite(fcb->Header.Resource);
    ExReleaseResourceLite(&Vcb->tree_lock);

    *retlen = offsetof(btrfs_layout, extents[0]) + (layout->num_extents * sizeof(btrfs_layout_extent));

    return STATUS_SUCCESS;
}

static ULONG csum_bytes(device_extension* Vcb, uint64_t length) {
    return (ULONG)((length >> Vcb->sector_shift) * Vcb->csum_size);
}

// Which parts of the disk belong to the range, and where they are going to be
static NTSTATUS collect_pieces(device_extension* Vcb, fcb* fcb, const btrfs_move_extents* bme, LIST_ENTRY* pieces, uint64_t* total) {
    uint64_t end = bme->file_offset + bme->length;
    LIST_ENTRY* le;

    *total = 0;

    le = fcb->extents.Flink;
    while (le != &fcb->extents) {
        extent* ext = CONTAINING_RECORD(le, extent, list_entry);
        struct btrfs_file_extent_item* ed = &ext->extent_data;
        move_piece* p;
        uint64_t skip, len;
        LIST_ENTRY* le2;
        chunk* c;

        le = le->Flink;

        if (ext->ignore)
            continue;

        if (ed->type == BTRFS_FILE_EXTENT_INLINE)
            return STATUS_NOT_SUPPORTED;

        if (ext->offset + ed->num_bytes <= bme->file_offset || ed->disk_num_bytes == 0)
            continue;

        if (ext->offset >= end)
            break;

        if (!ext->unique || ed->encryption || ed->other_encoding)
            return STATUS_NOT_SUPPORTED;

        c = get_chunk_from_address(Vcb, ed->disk_bytenr);
        if (!c || c->reloc || c->readonly) // somebody else is moving it
            return STATUS_DEVICE_BUSY;

        skip = bme->file_offset > ext->offset ? bme->file_offset - ext->offset : 0;
        len = min(ext->offset + ed->num_bytes, end) - ext->offset - skip;

        if (ed->compression != BTRFS_COMPRESS_NONE && len != ed->num_bytes)
            return STATUS_INVALID_PARAMETER;

        p = ExAllocatePoolWithTag(PagedPool, sizeof(move_piece), ALLOC_TAG);
        if (!p) {
            ERR("out of memory\n");
            return STATUS_INSUFFICIENT_RESOURCES;
        }

        p->file_offset = ext->offset + skip;
        p->num_bytes = len;
        p->old_bytenr = ed->disk_bytenr;
        p->compression = ed->compression;
        p->type = ed->type;
        p->again = false;
        p->csum = ext->csum;

        if (ed->compression == BTRFS_COMPRESS_NONE) {
            p->src = ed->disk_bytenr + ed->offset + skip;
            p->disk_bytes = p->ram_bytes = len;
            p->offset = 0;

            if (p->csum)
                p->csum = (uint8_t*)p->csum + csum_bytes(Vcb, skip);
        } else {
            p->src = ed->disk_bytenr;
            p->disk_bytes = ed->disk_num_bytes;
            p->ram_bytes = ed->ram_bytes;
            p->offset = ed->offset;

            // Overwriting the middle of a compressed extent leaves two pointers to it
            le2 = pieces->Blink;
            while (le2 != pieces) {
                move_piece* p2 = CONTAINING_RECORD(le2, move_piece, list_entry);

                if (p2->compression != BTRFS_COMPRESS_NONE && p2->old_bytenr == p->old_bytenr) {
                    p->again = true;
                    p->dest = p2->dest;
                    break;
                }

                // all pointers to an extent lie within its unpacked size
                if (p2->file_offset + 0x100000 < p->file_offset)
                    break;

                le2 = le2->Blink;
            }
        }

        if (!p->again) {
            p->dest = bme->target + *total;
            *total += p->disk_bytes;
        }

        InsertTailList(pieces, &p->list_entry);

        if (*total > MAX_MOVE)
            return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS copy_pieces(device_extension* Vcb, chunk* c, LIST_ENTRY* pieces, PIRP Irp) {
    NTSTATUS Status = STATUS_SUCCESS;
    uint8_t* data;
    LIST_ENTRY* le;

    data = ExAllocatePoolWithTag(PagedPool, COPY_UNIT, ALLOC_TAG);
    if (!data) {
        ERR("out of memory\n");
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    le = pieces->Flink;
    while (le != pieces) {
        move_piece* p = CONTAINING_RECORD(le, move_piece, list_entry);
        uint64_t pos = 0;

        while (!p->again && pos < p->disk_bytes) {
            uint32_t len = (uint32_t)min(COPY_UNIT, p->disk_bytes - pos);

            Status = read_data(Vcb, p->src + pos, len, p->csum ? (uint8_t*)p->csum + csum_bytes(Vcb, pos) : NULL, false,
                               data, NULL, NULL, Irp, 0, false, NormalPagePriority);
            if (!NT_SUCCESS(Status)) {
                WARN("read_data returned %08lx\n", Status);
                goto end;
            }

            Status = write_data_complete(Vcb, p->dest + pos, data, len, Irp, c, false, 0, NormalPagePriority);
            if (!NT_SUCCESS(Status)) {
                ERR("write_data_complete returned %08lx\n", Status);
                goto end;
            }

            pos += len;
        }

        le = le->Flink;
    }

end:
    ExFreePool(data);

    return Status;
}

static bool pieces_join(const move_piece* p, const move_piece* next, uint64_t length) {
    return p->compression == BTRFS_COMPRESS_NONE && next->compression == BTRFS_COMPRESS_NONE && p->type == next->type &&
           p->file_offset + p->num_bytes == next->file_offset && p->dest + p->disk_bytes == next->dest &&
           !p->csum == !next->csum && length + next->num_bytes <= MAX_EXTENT_SIZE;
}

static NTSTATUS point_to_copy(device_extension* Vcb, fcb* fcb, chunk* c, const btrfs_move_extents* bme, LIST_ENTRY* pieces, PIRP Irp,
                              LIST_ENTRY* rollback) {
    NTSTATUS Status;
    LIST_ENTRY* le;

    // The checksums belong to the old extents. They stay in memory until the rollback list is cleared.
    Status = excise_extents(Vcb, fcb, bme->file_offset, bme->file_offset + bme->length, Irp, rollback);
    if (!NT_SUCCESS(Status)) {
        ERR("excise_extents returned %08lx\n", Status);
        return Status;
    }

    le = pieces->Flink;
    while (le != pieces) {
        move_piece* first = CONTAINING_RECORD(le, move_piece, list_entry);
        move_piece* last = first;
        struct btrfs_file_extent_item ed;
        uint64_t length = first->num_bytes, disk_bytes = first->disk_bytes;
        void* csum = NULL;

        le = le->Flink;
        while (le != pieces && pieces_join(last, CONTAINING_RECORD(le, move_piece, list_entry), length)) {
            last = CONTAINING_RECORD(le, move_piece, list_entry);
            length += last->num_bytes;
            disk_bytes += last->disk_bytes;
            le = le->Flink;
        }

        if (first->csum) {
            LIST_ENTRY* le2 = &first->list_entry;
            ULONG pos = 0;

            csum = ExAllocatePoolWithTag(PagedPool, csum_bytes(Vcb, disk_bytes), ALLOC_TAG);
            if (!csum) {
                ERR("out of memory\n");
                return STATUS_INSUFFICIENT_RESOURCES;
            }

            while (le2 != le) {
                move_piece* p = CONTAINING_RECORD(le2, move_piece, list_entry);

                RtlCopyMemory((uint8_t*)csum + pos, p->csum, csum_bytes(Vcb, p->disk_bytes));
                pos += csum_bytes(Vcb, p->disk_bytes);
                le2 = le2->Flink;
            }
        }

        ed.generation = Vcb->superblock.generation;
        ed.ram_bytes = first->compression == BTRFS_COMPRESS_NONE ? length : first->ram_bytes;
        ed.compression = first->compression;
        ed.encryption = 0;
        ed.other_encoding = 0;
        ed.type = first->type;
        ed.disk_bytenr = first->dest;
        ed.disk_num_bytes = disk_bytes;
        ed.offset = first->offset;
        ed.num_bytes = length;

        Status = add_extent_to_fcb(fcb, first->file_offset, &ed, sizeof(ed), true, csum, rollback);
        if (!NT_SUCCESS(Status)) {
            ERR("add_extent_to_fcb returned %08lx\n", Status);

            if (csum)
                ExFreePool(csum);

            return Status;
        }

        if (first->again) {
            Status = update_changed_extent_ref(Vcb, c, ed.disk_bytenr, ed.disk_num_bytes, fcb->subvol->id, fcb->inode,
                                               first->file_offset - ed.offset, 1, fcb->inode_item.flags & BTRFS_INODE_NODATASUM,
                                               false, Irp, rollback);
        } else {
            ExAcquireResourceExclusiveLite(&c->changed_extents_lock, true);
            Status = add_changed_extent_ref(c, ed.disk_bytenr, ed.disk_num_bytes, fcb->subvol->id, fcb->inode,
                                            first->file_offset - ed.offset, 1, fcb->inode_item.flags & BTRFS_INODE_NODATASUM,
                                            rollback);
            ExReleaseResourceLite(&c->changed_extents_lock);
        }

        if (!NT_SUCCESS(Status)) {
            ERR("adding the reference returned %08lx\n", Status);
            return Status;
        }

        fcb->inode_item.nbytes += length;
    }

    return STATUS_SUCCESS;
}

NTSTATUS defrag_move_extents(device_extension* Vcb, PFILE_OBJECT FileObject, void* buf, ULONG inlen, ULONG outlen, ULONG_PTR* retlen, PIRP Irp) {
    NTSTATUS Status;
    btrfs_move_extents bme;
    fcb* fcb;
    chunk* c = NULL;
    uint64_t total, nbytes;
    LIST_ENTRY pieces, rollback, *le;
    bool reserved = false;

    if (!buf || inlen < sizeof(btrfs_move_extents))
        return STATUS_INVALID_PARAMETER;

    if (outlen < sizeof(uint64_t))
        return STATUS_BUFFER_TOO_SMALL;

    Status = check_file(Vcb, FileObject, Irp);
    if (!NT_SUCCESS(Status))
        return Status;

    fcb = FileObject->FsContext;
    bme = *(btrfs_move_extents*)buf;

    if (bme.length == 0 || bme.file_offset + bme.length < bme.file_offset ||
        ((bme.file_offset | bme.length | bme.target) & (Vcb->superblock.sectorsize - 1)))
        return STATUS_INVALID_PARAMETER;

    InitializeListHead(&pieces);
    InitializeListHead(&rollback);

    FsRtlEnterFileSystem();

    // No commit while the copy is on its way, and nobody writes to the file
    ExAcquireResourceSharedLite(&Vcb->tree_lock, true);
    ExAcquireResourceExclusiveLite(fcb->Header.Resource, true);

    nbytes = fcb->inode_item.nbytes;

    if (!can_move_file(Vcb, fcb, Irp)) {
        Status = STATUS_NOT_SUPPORTED;
        goto end;
    }

    Status = fcb_load_csums(Vcb, fcb, Irp);
    if (!NT_SUCCESS(Status)) {
        ERR("fcb_load_csums returned %08lx\n", Status);
        goto end;
    }

    Status = collect_pieces(Vcb, fcb, &bme, &pieces, &total);
    if (!NT_SUCCESS(Status))
        goto end;

    if (total == 0) {
        *(uint64_t*)buf = 0;
        *retlen = sizeof(uint64_t);
        goto end;
    }

    // Take the new place, if it still is free

    c = get_chunk_from_address(Vcb, bme.target);
    if (!c || !chunk_takes_files(Vcb, c) || bme.target + total > c->offset + c->chunk_item->length) {
        Status = STATUS_ALREADY_COMMITTED;
        goto end;
    }

    acquire_chunk_lock(c, Vcb);

    Status = load_chunk_space(Vcb, c, Irp);
    if (NT_SUCCESS(Status)) {
        Status = STATUS_ALREADY_COMMITTED;

        le = c->space.Flink;
        while (le != &c->space) {
            space* s = CONTAINING_RECORD(le, space, list_entry);

            if (s->address <= bme.target && s->address + s->size >= bme.target + total) {
                Status = space_list_subtract(c, bme.target, total, &rollback);
                if (NT_SUCCESS(Status)) {
                    c->used += total;
                    reserved = true;
                }
                break;
            }

            le = le->Flink;
        }
    }

    release_chunk_lock(c, Vcb);

    if (!NT_SUCCESS(Status))
        goto end;

    Status = copy_pieces(Vcb, c, &pieces, Irp);
    if (!NT_SUCCESS(Status))
        goto end;

    Status = point_to_copy(Vcb, fcb, c, &bme, &pieces, Irp, &rollback);
    if (!NT_SUCCESS(Status))
        goto end;

    fcb->extents_changed = true;
    fcb->inode_item_changed = true;
    mark_fcb_dirty(fcb);

    *(uint64_t*)buf = total;
    *retlen = sizeof(uint64_t);

end:
    if (NT_SUCCESS(Status))
        clear_rollback(&rollback);
    else {
        do_rollback(Vcb, &rollback);
        fcb->inode_item.nbytes = nbytes;

        if (reserved) {
            acquire_chunk_lock(c, Vcb);
            c->used -= total;
            release_chunk_lock(c, Vcb);
        }
    }

    while (!IsListEmpty(&pieces)) {
        ExFreePool(CONTAINING_RECORD(RemoveHeadList(&pieces), move_piece, list_entry));
    }

    ExReleaseResourceLite(fcb->Header.Resource);
    ExReleaseResourceLite(&Vcb->tree_lock);

    FsRtlExitFileSystem();

    return Status;
}

// Only after a commit the places that were moved away from are free again
NTSTATUS defrag_commit(device_extension* Vcb, PIRP Irp) {
    NTSTATUS Status = STATUS_SUCCESS;

    if (!may_defrag(Irp))
        return STATUS_PRIVILEGE_NOT_HELD;

    FsRtlEnterFileSystem();
    ExAcquireResourceExclusiveLite(&Vcb->tree_lock, true);

    if (Vcb->need_write && !Vcb->readonly)
        Status = do_write(Vcb, Irp);

    free_trees(Vcb);

    ExReleaseResourceLite(&Vcb->tree_lock);
    FsRtlExitFileSystem();

    return Status;
}

static bool can_trim(device* dev) {
    return dev && dev->devobj && !dev->readonly && dev->trim;
}

static NTSTATUS trim_chunk(device_extension* Vcb, chunk* c, btrfs_trim_out* out, PIRP Irp) {
    NTSTATUS Status;
    LIST_ENTRY* le;
    uint16_t i;

    if (c->trimmed) {
        out->was_clean = true;
        return STATUS_SUCCESS;
    }

    if (c->chunk_item->type & (BTRFS_BLOCK_GROUP_RAID5 | BTRFS_BLOCK_GROUP_RAID6))
        return STATUS_NOT_SUPPORTED;

    for (i = 0; i < c->chunk_item->num_stripes; i++) {
        if (!can_trim(c->devices[i]))
            return STATUS_NOT_SUPPORTED;
    }

    // What was freed since the last commit isn't in c->space yet: until then a power cut could bring it back

    Status = load_chunk_space(Vcb, c, Irp);
    if (!NT_SUCCESS(Status))
        return Status;

    add_trim_entries_chunk(Vcb, c, &c->space);

    le = Vcb->devices.Flink;
    while (le != &Vcb->devices) {
        NTSTATUS Status2 = send_trim_list(CONTAINING_RECORD(le, device, list_entry), &out->bytes);

        if (!NT_SUCCESS(Status2))
            Status = Status2;

        le = le->Flink;
    }

    if (NT_SUCCESS(Status))
        c->trimmed = true;

    return Status;
}

static NTSTATUS trim_unallocated(device_extension* Vcb, btrfs_trim_out* out, PIRP Irp) {
    NTSTATUS Status = STATUS_SUCCESS;
    LIST_ENTRY* le;

    if (Vcb->unalloc_trimmed) {
        out->was_clean = true;
        return STATUS_SUCCESS;
    }

    // New chunks have to be in the device tree, or their room would look free
    if (Vcb->need_write) {
        Status = do_write(Vcb, Irp);
        free_trees(Vcb);

        if (!NT_SUCCESS(Status))
            return Status;
    }

    le = Vcb->devices.Flink;
    while (le != &Vcb->devices) {
        device* dev = CONTAINING_RECORD(le, device, list_entry);

        if (!can_trim(dev))
            Status = STATUS_NOT_SUPPORTED;
        else if (NT_SUCCESS(Status))
            Status = trim_unalloc_space(Vcb, dev, &out->bytes);

        le = le->Flink;
    }

    if (NT_SUCCESS(Status))
        Vcb->unalloc_trimmed = true;

    return Status;
}

// Tells the drive which room is free. It never moves or writes any data, and does nothing at all if the drive
// already knows: freed room is reported at every commit, so one round after starting the PC is enough.
NTSTATUS defrag_trim(device_extension* Vcb, void* buf, ULONG inlen, ULONG outlen, ULONG_PTR* retlen, PIRP Irp) {
    NTSTATUS Status;
    btrfs_trim_out* out = buf;
    uint64_t address;

    if (!buf || inlen < sizeof(uint64_t))
        return STATUS_INVALID_PARAMETER;

    if (outlen < sizeof(btrfs_trim_out))
        return STATUS_BUFFER_TOO_SMALL;

    if (!may_defrag(Irp))
        return STATUS_PRIVILEGE_NOT_HELD;

    address = *(uint64_t*)buf;
    RtlZeroMemory(out, sizeof(*out));

    if (Vcb->readonly)
        return STATUS_MEDIA_WRITE_PROTECTED;

    if (!Vcb->trim || Vcb->options.no_trim)
        return STATUS_NOT_SUPPORTED;

    FsRtlEnterFileSystem();

    // Exclusive: no room can be handed out before the drive has forgotten what was there
    ExAcquireResourceExclusiveLite(&Vcb->tree_lock, true);

    if (address == BTRFS_TRIM_UNALLOCATED)
        Status = trim_unallocated(Vcb, out, Irp);
    else {
        chunk* c = get_chunk_from_address(Vcb, address);

        if (!c)
            Status = STATUS_NOT_FOUND;
        else {
            acquire_chunk_lock(c, Vcb);
            Status = trim_chunk(Vcb, c, out, Irp);
            release_chunk_lock(c, Vcb);
        }
    }

    ExReleaseResourceLite(&Vcb->tree_lock);
    FsRtlExitFileSystem();

    if (NT_SUCCESS(Status))
        *retlen = sizeof(*out);

    return Status;
}
