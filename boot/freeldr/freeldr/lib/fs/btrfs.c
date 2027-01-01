/*
 * PROJECT:     FreeLoader
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     BTRFS support for FreeLoader
 * COPYRIGHT:   Copyright 2018 Victor Perevertkin (victor@perevertkin.ru)
 */

/* Some code was taken from u-boot, https://github.com/u-boot/u-boot/tree/master/fs/btrfs */

#include <freeldr.h>
#include "fs/stat.h"
#include "fs/zstd.h"
#include <reactos/shieldnote.h>

#include <debug.h>
DBG_DEFAULT_CHANNEL(FILESYSTEM);

#define TAG_BTRFS_INFO 'IftB'
#define TAG_BTRFS_CHUNK_MAP 'CftB'
#define TAG_BTRFS_NODE  'NftB'
#define TAG_BTRFS_FILE  'FftB'
#define TAG_BTRFS_LINK  'LftB'

#define TAG_BTRFS_ZSTD  'ZftB'

/* Compressed extents never hold more than this, before or after compression */
#define BTRFS_MAX_COMPRESSED (128 * 1024)

#define INVALID_INODE _UI64_MAX
#define READ_ERROR _UI64_MAX

/* Most drives in a team that we can start from */
#define BTRFS_MAX_MEMBERS 16

typedef struct _BTRFS_MEMBER
{
    ULONG DeviceId;
    u64 devid;
    u64 generation;
} BTRFS_MEMBER;

typedef struct _BTRFS_INFO
{
    ULONG DeviceId;
    ULONG MemberCount;
    BTRFS_MEMBER Members[BTRFS_MAX_MEMBERS]; /* The most recently written ones first */
    struct btrfs_super_block SuperBlock;
    struct btrfs_chunk_map ChunkMap;
    struct btrfs_root_item FsRoot;
    struct btrfs_root_item ExtentRoot;
    u64 Subvolume; /* The one that FsRoot belongs to */
    BOOLEAN Trying; /* It's not the default one, but a new one that gets a try */
} BTRFS_INFO;

PBTRFS_INFO BtrFsVolumes[MAX_FDS];

/* The compressed extent that was read last, since files are often read in small steps */
static struct
{
    PBTRFS_INFO Volume;
    u64 Address;
    ULONG Length;
    PUCHAR Data;
} BtrFsUnpacked;

/* compare function used for bin_search */
typedef int (*cmp_func)(const void *ptr1, const void *ptr2);

/* simple but useful bin search, used for chunk search and btree search */
static int bin_search(void *ptr, int item_size, void *cmp_item, cmp_func func,
                      int min, int max, int *slot)
{
    int low = min;
    int high = max;
    int mid;
    int ret;
    unsigned long offset;
    UCHAR *item;

    while (low < high)
    {
        mid = (low + high) / 2;
        offset = mid * item_size;

        item = (UCHAR *) ptr + offset;
        ret = func((void *) item, cmp_item);

        if (ret < 0)
        {
            low = mid + 1;
        }
        else if (ret > 0)
        {
            high = mid;
        }
        else
        {
            *slot = mid;
            return 0;
        }
    }
    *slot = low;
    return 1;
}

static int btrfs_comp_chunk_map(struct btrfs_chunk_map_item *m1,
                                struct btrfs_chunk_map_item *m2)
{
    if (m1->logical > m2->logical)
        return 1;
    if (m1->logical < m2->logical)
        return -1;
    return 0;
}

/* insert a new chunk mapping item */
static void insert_chunk_item(struct btrfs_chunk_map *chunk_map, struct btrfs_chunk_map_item *item)
{
    int ret;
    int slot;
    int i;

    if (chunk_map->map == NULL)
    {
        /* first item */
        chunk_map->map_length = BTRFS_MAX_CHUNK_ENTRIES;
        chunk_map->map = FrLdrTempAlloc(chunk_map->map_length * sizeof(chunk_map->map[0]), TAG_BTRFS_CHUNK_MAP);
        chunk_map->map[0] = *item;
        chunk_map->cur_length = 1;
        return;
    }
    ret = bin_search(chunk_map->map, sizeof(*item), item,
                     (cmp_func) btrfs_comp_chunk_map, 0,
                     chunk_map->cur_length, &slot);
    if (ret == 0)/* already in map */
        return;

    if (chunk_map->cur_length == chunk_map->map_length)
    {
        /* A full drive has about one chunk for each GB */
        struct btrfs_chunk_map_item *map;

        map = FrLdrTempAlloc(2 * chunk_map->map_length * sizeof(*map), TAG_BTRFS_CHUNK_MAP);
        if (!map)
        {
            ERR("Out of memory for the chunk map\n");
            return;
        }
        RtlCopyMemory(map, chunk_map->map, chunk_map->cur_length * sizeof(*map));
        FrLdrTempFree(chunk_map->map, TAG_BTRFS_CHUNK_MAP);
        chunk_map->map = map;
        chunk_map->map_length *= 2;
    }

    for (i = chunk_map->cur_length; i > slot; i--)
        chunk_map->map[i] = chunk_map->map[i - 1];

    chunk_map->map[slot] = *item;
    chunk_map->cur_length++;
}

static inline void insert_map(struct btrfs_chunk_map *chunk_map,
                              const struct btrfs_disk_key *key,
                              struct btrfs_chunk *chunk)
{
    struct btrfs_stripe *stripe = &chunk->stripe;
    struct btrfs_chunk_map_item item;
    int i;

    if (chunk->num_stripes == 0)
        return;

    item.logical = key->offset;
    item.length = chunk->length;
    item.type = chunk->type;
    item.stripe_len = chunk->stripe_len;
    item.num_stripes = chunk->num_stripes;
    item.sub_stripes = chunk->sub_stripes;
    item.stripes = FrLdrTempAlloc(item.num_stripes * sizeof(*item.stripes), TAG_BTRFS_CHUNK_MAP);
    if (!item.stripes)
        return;

    for (i = 0; i < item.num_stripes; i++)
    {
        item.stripes[i].devid = stripe[i].devid;
        item.stripes[i].physical = stripe[i].offset;
        TRACE("chunk log: %llx len: %llx devid: %llx phys: %llx\n",
              item.logical, item.length, stripe[i].devid, stripe[i].offset);
    }
    insert_chunk_item(chunk_map, &item);
}

static inline unsigned long btrfs_chunk_item_size(int num_stripes)
{
    return sizeof(struct btrfs_chunk) +
           sizeof(struct btrfs_stripe) * (num_stripes - 1);
}

static inline void init_path(const struct btrfs_super_block *sb, struct btrfs_path *path)
{
    RtlZeroMemory(path, sizeof(*path));
    path->tree_buf = FrLdrTempAlloc(sb->nodesize, TAG_BTRFS_NODE);
}

static inline void free_path(struct btrfs_path *path)
{
    if (path->tree_buf) FrLdrTempFree(path->tree_buf, TAG_BTRFS_NODE);
}

static inline struct btrfs_item *path_current_item(struct btrfs_path *path)
{
    return &path->tree_buf->leaf.items[path->slots[0]];
}

static inline UCHAR *path_current_data(struct btrfs_path *path)
{
    return (UCHAR *) path->tree_buf->leaf.items + path_current_item(path)->offset;
}

static inline const struct btrfs_disk_key *path_current_disk_key(struct btrfs_path *path)
{
    return &path_current_item(path)->key;
}


static int btrfs_comp_keys(const struct btrfs_disk_key *k1,
                           const struct btrfs_disk_key *k2)
{
    if (k1->objectid > k2->objectid)
        return 1;
    if (k1->objectid < k2->objectid)
        return -1;
    if (k1->type > k2->type)
        return 1;
    if (k1->type < k2->type)
        return -1;
    if (k1->offset > k2->offset)
        return 1;
    if (k1->offset < k2->offset)
        return -1;
    return 0;
}

/* compare keys but ignore offset, is useful to enumerate all same kind keys */
static int btrfs_comp_keys_type(const struct btrfs_disk_key *k1,
                                const struct btrfs_disk_key *k2)
{
    if (k1->objectid > k2->objectid)
        return 1;
    if (k1->objectid < k2->objectid)
        return -1;
    if (k1->type > k2->type)
        return 1;
    if (k1->type < k2->type)
        return -1;
    return 0;
}

/* Finds the chunk that holds a logical address */
static struct btrfs_chunk_map_item *find_chunk(struct btrfs_chunk_map *chunk_map, u64 logical)
{
    struct btrfs_chunk_map_item item;
    int slot, ret;

    if (!chunk_map->map)
        return NULL;

    item.logical = logical;
    ret = bin_search(chunk_map->map, sizeof(chunk_map->map[0]), &item,
                     (cmp_func) btrfs_comp_chunk_map, 0,
                     chunk_map->cur_length, &slot);
    if (ret == 0)
        slot++;
    else if (slot == 0)
        return NULL;
    if (logical >= chunk_map->map[slot - 1].logical + chunk_map->map[slot - 1].length)
        return NULL;

    return &chunk_map->map[slot - 1];
}

static BOOLEAN disk_read(ULONG DeviceId, u64 physical, void *dest, u32 count)
{
    LARGE_INTEGER Position;
    ULONG Count;
    ARC_STATUS Status;

    if (!dest)
        return FALSE;

    Position.QuadPart = physical;
    Status = ArcSeek(DeviceId, &Position, SeekAbsolute);
    if (Status != ESUCCESS)
    {
        ERR("ArcSeek returned status %lu\n", Status);
        return FALSE;
    }

    Status = ArcRead(DeviceId, dest, count, &Count);
    if (Status != ESUCCESS || Count != count)
    {
        ERR("ArcRead returned status %lu\n", Status);
        return FALSE;
    }

    return TRUE;
}

/*
 * Reads from a logical address, which can be spread over several drives.
 * If there is more than one copy, the one on the most recently written drive
 * counts first, and "skip" passes over that many of them.
 */
static BOOLEAN logical_read(PBTRFS_INFO BtrFsInfo, u64 logical, void *dest, u32 count, u32 skip)
{
    struct btrfs_chunk_map_item *chunk;
    struct btrfs_chunk_map_stripe *stripe;
    u64 offset, physical;
    u32 piece, first, copies, groups, skipped, m, i;
    char *out = dest;
    BOOLEAN done;

    while (count > 0)
    {
        chunk = find_chunk(&BtrFsInfo->ChunkMap, logical);
        if (!chunk)
        {
            ERR("No chunk holds the address %llx\n", logical);
            return FALSE;
        }

        offset = logical - chunk->logical;
        first = 0;
        copies = chunk->num_stripes;

        if (chunk->type & BTRFS_BLOCK_GROUP_RAID56)
        {
            ERR("Starting from RAID 5 or 6 is not supported\n");
            return FALSE;
        }

        if (chunk->type & (BTRFS_BLOCK_GROUP_RAID0 | BTRFS_BLOCK_GROUP_RAID10))
        {
            u64 number;

            copies = (chunk->type & BTRFS_BLOCK_GROUP_RAID10) ? max(chunk->sub_stripes, 1) : 1;
            groups = chunk->num_stripes / copies;
            if (groups == 0 || chunk->stripe_len == 0)
                return FALSE;

            number = offset / chunk->stripe_len;
            piece = (u32)(chunk->stripe_len - offset % chunk->stripe_len);
            first = (u32)(number % groups) * copies;
            physical = (number / groups) * chunk->stripe_len + offset % chunk->stripe_len;
        }
        else
        {
            piece = (u32)min(chunk->length - offset, (u64)count);
            physical = offset;
        }
        piece = min(piece, count);

        done = FALSE;
        skipped = 0;
        for (m = 0; m < BtrFsInfo->MemberCount && !done; m++)
        {
            for (i = first; i < first + copies && !done; i++)
            {
                stripe = &chunk->stripes[i];
                if (BtrFsInfo->MemberCount > 1 && stripe->devid != BtrFsInfo->Members[m].devid)
                    continue;
                if (skipped++ < skip)
                    continue;
                done = disk_read(BtrFsInfo->Members[m].DeviceId, stripe->physical + physical, out, piece);
            }
        }
        if (!done)
            return FALSE;

        logical += piece;
        out += piece;
        count -= piece;
    }

    return TRUE;
}

/* Reads a tree node, and takes another copy if one is damaged */
static BOOLEAN read_tree_node(PBTRFS_INFO BtrFsInfo, u64 logical, int level, union tree_buf *buf)
{
    u32 nodesize = BtrFsInfo->SuperBlock.nodesize, skip;

    for (skip = 0; logical_read(BtrFsInfo, logical, &buf->header, nodesize, skip); skip++)
    {
        u32 crc = ~crc32c_le(~0U, (const char*)buf + BTRFS_CSUM_SIZE, nodesize - BTRFS_CSUM_SIZE);

        if (buf->header.bytenr == logical && buf->header.level == level &&
            (BtrFsInfo->SuperBlock.csum_type != 0 || !memcmp(buf->header.csum, &crc, sizeof(crc))))
        {
            return TRUE;
        }
        ERR("Copy %u of the tree node at %llx is damaged\n", skip, logical);
    }

    return FALSE;
}

static BOOLEAN
_BtrFsSearchTree(PBTRFS_INFO BtrFsInfo, u64 loffset, u8 level,
                 struct btrfs_disk_key *key, struct btrfs_path *path)
{
    union tree_buf *tree_buf = path->tree_buf;
    int slot, ret, lvl;
    u64 logical = loffset;

    TRACE("BtrFsSearchTree called: offset: 0x%llx, level: %u (%llu %u %llu)\n",
          loffset, level, key->objectid, key->type, key->offset);

    if (!tree_buf)
    {
        ERR("Path struct is not allocated\n");
        return FALSE;
    }

    for (lvl = level; lvl >= 0; lvl--)
    {
        if (!read_tree_node(BtrFsInfo, logical, lvl, tree_buf))
        {
            ERR("Error when reading tree node, loffset: 0x%llx, level: %u\n", logical, lvl);
            return FALSE;
        }

        TRACE("BtrFsSearchTree loop, level %u, loffset: 0x%llx\n", lvl, logical);

        if (lvl)
        {
            ret = bin_search(tree_buf->node.ptrs,
                             sizeof(struct btrfs_key_ptr),
                             key, (cmp_func) btrfs_comp_keys,
                             path->slots[lvl],
                             tree_buf->header.nritems, &slot);
            TRACE("Inner node, min=%lu max=%lu\n", path->slots[0], tree_buf->header.nritems);
            if (ret && slot > path->slots[lvl])
                --slot;
        }
        else
        {
            ret = bin_search(tree_buf->leaf.items,
                             sizeof(struct btrfs_item),
                             key, (cmp_func) btrfs_comp_keys,
                             path->slots[0],
                             tree_buf->header.nritems, &slot);
            TRACE("Leaf node, min=%lu max=%lu\n", path->slots[0], tree_buf->header.nritems);
            if (slot == tree_buf->header.nritems)
                --slot;
        }

        path->itemsnr[lvl] = tree_buf->header.nritems;
        path->offsets[lvl] = logical;
        path->slots[lvl] = slot;

        logical = tree_buf->node.ptrs[slot].blockptr;
    }

    TRACE("Found slot no=%lu\n", slot);

    TRACE("BtrFsSearchTree found item (%llu %u %llu) offset: %lu, size: %lu, returning %lu\n",
          path_current_disk_key(path)->objectid, path_current_disk_key(path)->type, path_current_disk_key(path)->offset,
          path_current_item(path)->offset, path_current_item(path)->size, !ret);

    return !ret;
}

static inline BOOLEAN
BtrFsSearchTree(PBTRFS_INFO BtrFsInfo, const struct btrfs_root_item *root,
                struct btrfs_disk_key *key, struct btrfs_path *path)
{
    return _BtrFsSearchTree(BtrFsInfo, root->bytenr, root->level, key, path);
}

static inline BOOLEAN
BtrFsSearchTreeType(PBTRFS_INFO BtrFsInfo, const struct btrfs_root_item *root,
                    u64 objectid, u8 type, struct btrfs_path *path)
{
    struct btrfs_disk_key key;

    key.objectid = objectid;
    key.type = type;
    key.offset = 0;

    if (!_BtrFsSearchTree(BtrFsInfo, root->bytenr, root->level, &key, path))
        return FALSE;

    if (path_current_disk_key(path)->objectid && !btrfs_comp_keys_type(&key, path_current_disk_key(path)))
        return TRUE;
    else
        return FALSE;
}

/* return 0 if slot found */
static int next_slot(PBTRFS_INFO BtrFsInfo,
                     struct btrfs_disk_key *key, struct btrfs_path *path)
{
    int slot, level = 1;

    if (!path->itemsnr[0])
        return 1;
    slot = path->slots[0] + 1;
    if (slot >= path->itemsnr[0])
    {
        /* jumping to next leaf */
        while (level < BTRFS_MAX_LEVEL)
        {
            if (!path->itemsnr[level]) /* no more nodes */
                return 1;
            slot = path->slots[level] + 1;
            if (slot >= path->itemsnr[level])
            {
                level++;
                continue;
            }
            path->slots[level] = slot;
            path->slots[level - 1] = 0; /* reset low level slots info */
            path->itemsnr[level - 1] = 0;
            path->offsets[level - 1] = 0;
            _BtrFsSearchTree(BtrFsInfo, path->offsets[level], level, key, path);
            break;
        }
        if (level == BTRFS_MAX_LEVEL)
            return 1;
        goto out;
    }
    path->slots[0] = slot;

out:
    if (path_current_disk_key(path)->objectid && !btrfs_comp_keys_type(key, path_current_disk_key(path)))
        return 0;
    else
        return 1;
}

static int prev_slot(struct btrfs_disk_key *key,
                     struct btrfs_path *path)
{
    if (!path->slots[0])
        return 1;
    --path->slots[0];
    if (path_current_disk_key(path)->objectid && !btrfs_comp_keys_type(key, path_current_disk_key(path)))
        return 0;
    else
        return 1;
}

/*
 * read chunk_array in super block
 */
static void btrfs_read_sys_chunk_array(PBTRFS_INFO BtrFsInfo)
{
    const struct btrfs_super_block *sb = &BtrFsInfo->SuperBlock;
    struct btrfs_disk_key *key;
    struct btrfs_chunk *chunk;
    u16 cur;

    /* read chunk array in superblock */
    TRACE("reading chunk array\n-----------------------------\n");
    cur = 0;
    while (cur < sb->sys_chunk_array_size)
    {
        key = (struct btrfs_disk_key *) (sb->sys_chunk_array + cur);
        TRACE("chunk key objectid: %llx, offset: %llx, type: %u\n",
              key->objectid, key->offset, key->type);
        cur += sizeof(*key);
        chunk = (struct btrfs_chunk *) (sb->sys_chunk_array + cur);
        TRACE("chunk length: %llx\n", chunk->length);
        TRACE("chunk owner: %llu\n", chunk->owner);
        TRACE("chunk stripe_len: %llx\n", chunk->stripe_len);
        TRACE("chunk type: %llu\n", chunk->type);
        TRACE("chunk io_align: %u\n", chunk->io_align);
        TRACE("chunk io_width: %u\n", chunk->io_width);
        TRACE("chunk sector_size: %u\n", chunk->sector_size);
        TRACE("chunk num_stripes: %u\n", chunk->num_stripes);
        TRACE("chunk sub_stripes: %u\n", chunk->sub_stripes);

        cur += btrfs_chunk_item_size(chunk->num_stripes);
        TRACE("read_sys_chunk_array() cur=%d\n", cur);
        insert_map(&BtrFsInfo->ChunkMap, key, chunk);
    }
}

/*
 * read chunk items from chunk_tree and insert them to chunk map
 * */
static void btrfs_read_chunk_tree(PBTRFS_INFO BtrFsInfo)
{
    const struct btrfs_super_block *sb = &BtrFsInfo->SuperBlock;
    struct btrfs_disk_key ignore_key;
    struct btrfs_disk_key search_key;
    struct btrfs_chunk *chunk;
    struct btrfs_path path;

    if (!(sb->flags & BTRFS_SUPER_FLAG_METADUMP))
    {
        ignore_key.objectid = BTRFS_DEV_ITEMS_OBJECTID;
        ignore_key.type = BTRFS_DEV_ITEM_KEY;

        /* read chunk from chunk_tree */
        search_key.objectid = BTRFS_FIRST_CHUNK_TREE_OBJECTID;
        search_key.type = BTRFS_CHUNK_ITEM_KEY;
        search_key.offset = 0;
        init_path(sb, &path);
        _BtrFsSearchTree(BtrFsInfo, sb->chunk_root, sb->chunk_root_level, &search_key, &path);
        do
        {
            /* skip information about underlying block
             * devices.
             */
            if (!btrfs_comp_keys_type(&ignore_key, path_current_disk_key(&path)))
                continue;
            if (btrfs_comp_keys_type(&search_key, path_current_disk_key(&path)))
                break;

            chunk = (struct btrfs_chunk *) (path_current_data(&path));
            insert_map(&BtrFsInfo->ChunkMap, path_current_disk_key(&path), chunk);
        } while (!next_slot(BtrFsInfo, &search_key, &path));
        free_path(&path);
    }
}

////////////////////////////////////////
///////////// DIR ITEM
////////////////////////////////////////

static BOOLEAN verify_dir_item(struct btrfs_dir_item *item, u32 start, u32 total)
{
    u16 max_len = BTRFS_NAME_MAX;
    u32 end;

    if (item->type >= BTRFS_FT_MAX)
    {
        ERR("Invalid dir item type: %i\n", item->type);
        return TRUE;
    }

    if (item->type == BTRFS_FT_XATTR)
        max_len = 255; /* XATTR_NAME_MAX */

    end = start + sizeof(*item) + item->name_len;
    if (item->name_len > max_len || end > total)
    {
        ERR("Invalid dir item name len: %u\n", item->name_len);
        return TRUE;
    }

    return FALSE;
}


static struct btrfs_dir_item *
BtrFsMatchDirItemName(struct btrfs_path *path, const char *name, int name_len)
{
    struct btrfs_dir_item *item = (struct btrfs_dir_item *) path_current_data(path);
    u32 cur = 0, this_len;
    const char *name_ptr;

    while (cur < path_current_item(path)->size)
    {
        this_len = sizeof(*item) + item->name_len + item->data_len;
        name_ptr = (const char *) item + sizeof(*item);

        if (verify_dir_item(item, cur, this_len))
            return NULL;
        if (item->name_len == name_len && !memcmp(name_ptr, name, name_len))
            return item;

        cur += this_len;
        item = (struct btrfs_dir_item *) ((u8 *) item + this_len);
    }

    return NULL;
}

static BOOLEAN
BtrFsLookupDirItem(PBTRFS_INFO BtrFsInfo,
                  const struct btrfs_root_item *root, u64 dir,
                  const char *name, int name_len,
                  struct btrfs_dir_item *item)
{
    struct btrfs_path path;
    struct btrfs_disk_key key;
    struct btrfs_dir_item *res = NULL;

    key.objectid = dir;
    key.type = BTRFS_DIR_ITEM_KEY;
    key.offset = btrfs_crc32c(name, name_len);
    init_path(&BtrFsInfo->SuperBlock, &path);

    if (!BtrFsSearchTree(BtrFsInfo, root, &key, &path))
    {
        free_path(&path);
        return FALSE;
    }

    res = BtrFsMatchDirItemName(&path, name, name_len);
    if (res)
        *item = *res;
    free_path(&path);

    return res != NULL;
}

static BOOLEAN
BtrFsLookupDirItemI(PBTRFS_INFO BtrFsInfo,
                   const struct btrfs_root_item *root, u64 dir_haystack,
                   const char *name, int name_len,
                   struct btrfs_dir_item *ret_item)
{
    struct btrfs_path path;
    struct btrfs_disk_key key;
    struct btrfs_dir_item *item;
    char *name_buf;
    BOOLEAN result = FALSE;

    key.objectid = dir_haystack;
    key.type = BTRFS_DIR_INDEX_KEY;
    key.offset = 0;
    init_path(&BtrFsInfo->SuperBlock, &path);

    BtrFsSearchTree(BtrFsInfo, root, &key, &path);

    if (btrfs_comp_keys_type(&key, path_current_disk_key(&path)))
        goto cleanup;

    do
    {
        item = (struct btrfs_dir_item *) path_current_data(&path);
        // TRACE("slot: %ld, KEY (%llu %u %llu) %.*s\n",
        //       path.slots[0], path.item.key.objectid, path.item.key.type,
        //       path.item.key.offset, item->name_len, (char *)item + sizeof(*item));

        if (verify_dir_item(item, 0, sizeof(*item) + item->name_len))
            continue;
        if (item->type == BTRFS_FT_XATTR)
            continue;

        name_buf = (char *) item + sizeof(*item);
        TRACE("Compare names %.*s and %.*s\n", name_len, name, item->name_len, name_buf);

        if (name_len == item->name_len && _strnicmp(name, name_buf, name_len) == 0)
        {
            *ret_item = *item;
            result = TRUE;
            goto cleanup;
        }

    } while (!next_slot(BtrFsInfo, &key, &path));

cleanup:
    free_path(&path);
    return result;
}

////////////////////////////////////////
///////////// EXTENTS
////////////////////////////////////////

static u64 btrfs_read_extent_inline(struct btrfs_path *path,
                                    struct btrfs_file_extent_item *extent,
                                    u64 offset, u64 size, char *out)
{
    u32 dlen;
    const char *cbuf;
    const int data_off = offsetof(
        struct btrfs_file_extent_item, disk_bytenr);

    cbuf = (const char *) extent + data_off;
    dlen = extent->ram_bytes;

    TRACE("read_extent_inline offset=%llu size=%llu gener=%llu\n", offset, size, extent->generation);

    if (offset > dlen)
    {
        ERR("Tried to read offset (%llu) beyond extent length (%lu)\n", offset, dlen);
        return READ_ERROR;
    }

    if (size > dlen - offset)
        size = dlen - offset;

    if (extent->compression == BTRFS_COMPRESS_NONE)
    {
        TRACE("read_extent_inline %lu, \n", data_off);
        memcpy(out, cbuf + offset, size);
        return size;
    }

    if (extent->compression == BTRFS_COMPRESS_ZSTD && dlen <= BTRFS_MAX_COMPRESSED)
    {
        const struct btrfs_item *item = path_current_item(path);
        PUCHAR unpacked = FrLdrTempAlloc(dlen, TAG_BTRFS_ZSTD);

        if (!unpacked)
            return READ_ERROR;

        if (item->size <= data_off ||
            FrLdrZstdDecompress(unpacked, dlen, cbuf, item->size - data_off) != dlen)
        {
            ERR("Broken compressed inline extent\n");
            size = READ_ERROR;
        }
        else
        {
            memcpy(out, unpacked + offset, size);
        }

        FrLdrTempFree(unpacked, TAG_BTRFS_ZSTD);
        return size;
    }

    ERR("Compression type %u is not supported\n", extent->compression);
    return READ_ERROR;
}

/* Reads a whole zstd extent into BtrFsUnpacked */
static BOOLEAN btrfs_unpack_extent(PBTRFS_INFO BtrFsInfo,
                                   struct btrfs_file_extent_item *extent)
{
    PUCHAR packed;
    ULONG length, skip;

    if (BtrFsUnpacked.Volume == BtrFsInfo && BtrFsUnpacked.Address == extent->disk_bytenr)
        return TRUE;

    BtrFsUnpacked.Volume = NULL;

    if (extent->disk_num_bytes > BTRFS_MAX_COMPRESSED || extent->ram_bytes > BTRFS_MAX_COMPRESSED)
        return FALSE;

    if (!BtrFsUnpacked.Data)
    {
        BtrFsUnpacked.Data = FrLdrTempAlloc(BTRFS_MAX_COMPRESSED, TAG_BTRFS_ZSTD);
        if (!BtrFsUnpacked.Data)
            return FALSE;
    }

    packed = FrLdrTempAlloc((SIZE_T)extent->disk_num_bytes, TAG_BTRFS_ZSTD);
    if (!packed)
        return FALSE;

    length = 0;
    for (skip = 0; length < extent->ram_bytes; skip++)
    {
        if (!logical_read(BtrFsInfo, extent->disk_bytenr, packed, (u32)extent->disk_num_bytes, skip))
            break;
        length = FrLdrZstdDecompress(BtrFsUnpacked.Data, BTRFS_MAX_COMPRESSED,
                                     packed, (ULONG)extent->disk_num_bytes);
    }

    FrLdrTempFree(packed, TAG_BTRFS_ZSTD);

    if (length < extent->ram_bytes)
        return FALSE;

    BtrFsUnpacked.Volume = BtrFsInfo;
    BtrFsUnpacked.Address = extent->disk_bytenr;
    BtrFsUnpacked.Length = length;
    return TRUE;
}

static u64 btrfs_read_extent_reg(PBTRFS_INFO BtrFsInfo,
                                 struct btrfs_path *path,
                                 struct btrfs_file_extent_item *extent,
                                 u64 offset, u64 size, char *out)
{
    u64 logical, dlen;
    char *temp_out;
    dlen = extent->num_bytes;

    if (offset > dlen)
    {
        ERR("Tried to read offset (%llu) beyond extent length (%lu)\n", offset, dlen);
        return READ_ERROR;
    }

    if (size > dlen - offset)
        size = dlen - offset;

    /* Handle sparse extent */
    if (extent->disk_bytenr == 0 && extent->disk_num_bytes == 0)
    {
        RtlZeroMemory(out, size);
        return size;
    }

    if (extent->compression == BTRFS_COMPRESS_NONE)
    {
        logical = extent->disk_bytenr + extent->offset + offset;

        /* If somebody tried to do unaligned access */
        if (logical & (SECTOR_SIZE - 1))
        {
            u32 shift;

            temp_out = FrLdrTempAlloc(SECTOR_SIZE, TAG_BTRFS_FILE);

            if (!logical_read(BtrFsInfo,
                           ALIGN_DOWN_BY(logical, SECTOR_SIZE),
                           temp_out, SECTOR_SIZE, 0))
            {
                FrLdrTempFree(temp_out, TAG_BTRFS_FILE);
                return READ_ERROR;
            }

            shift = (u32)(logical & (SECTOR_SIZE - 1));

            if (size <= SECTOR_SIZE - shift)
            {
                memcpy(out, temp_out + shift, size);
                FrLdrTempFree(temp_out, TAG_BTRFS_FILE);
                return size;
            }

            memcpy(out, temp_out + shift, SECTOR_SIZE - shift);
            FrLdrTempFree(temp_out, TAG_BTRFS_FILE);

            if (!logical_read(BtrFsInfo,
                           logical + SECTOR_SIZE - shift,
                           out + SECTOR_SIZE - shift,
                           size - SECTOR_SIZE + shift, 0))
            {
                return READ_ERROR;
            }
        } else
        {
            if (!logical_read(BtrFsInfo, logical, out, size, 0))
                return READ_ERROR;
        }

        return size;
    }

    if (extent->compression == BTRFS_COMPRESS_ZSTD)
    {
        if (!btrfs_unpack_extent(BtrFsInfo, extent))
        {
            ERR("Unable to unpack the extent at %llu\n", extent->disk_bytenr);
            return READ_ERROR;
        }

        /* extent->offset counts unpacked bytes */
        if (extent->offset + offset + size > BtrFsUnpacked.Length)
            return READ_ERROR;

        memcpy(out, BtrFsUnpacked.Data + extent->offset + offset, size);
        return size;
    }

    ERR("Compression type %u is not supported\n", extent->compression);
    return READ_ERROR;
}

static u64 btrfs_file_read(PBTRFS_INFO BtrFsInfo,
                           const struct btrfs_root_item *root,
                           u64 inr, u64 offset, u64 size, char *buf)
{
    struct btrfs_path path;
    struct btrfs_disk_key key;
    struct btrfs_file_extent_item *extent;
    int res = 0;
    u64 rd, seek_pointer = READ_ERROR, offset_in_extent;
    BOOLEAN find_res;

    TRACE("btrfs_file_read inr=%llu offset=%llu size=%llu\n", inr, offset, size);

    key.objectid = inr;
    key.type = BTRFS_EXTENT_DATA_KEY;
    key.offset = offset;
    init_path(&BtrFsInfo->SuperBlock, &path);

    find_res = BtrFsSearchTree(BtrFsInfo, root, &key, &path);

    /* if we found greater key, switch to the previous one */
    if (!find_res && btrfs_comp_keys(&key, path_current_disk_key(&path)) < 0)
    {
        if (prev_slot(&key, &path))
            goto out;

    } else if (btrfs_comp_keys_type(&key, path_current_disk_key(&path)))
    {
        goto out;
    }

    seek_pointer = offset;

    do
    {
        TRACE("Current extent: (%llu %u %llu) \n",
              path_current_disk_key(&path)->objectid,
              path_current_disk_key(&path)->type,
              path_current_disk_key(&path)->offset);

        extent = (struct btrfs_file_extent_item *) path_current_data(&path);

        offset_in_extent = seek_pointer;
        /* check if we need clean extent offset when switching to the next extent */
        if ((seek_pointer) >= path_current_disk_key(&path)->offset)
            offset_in_extent -= path_current_disk_key(&path)->offset;

        if (extent->type == BTRFS_FILE_EXTENT_INLINE)
        {
            rd = btrfs_read_extent_inline(&path, extent, offset_in_extent, size, buf);
        }
        else
        {
            rd = btrfs_read_extent_reg(BtrFsInfo, &path, extent, offset_in_extent, size, buf);
        }

        if (rd == READ_ERROR)
        {
            ERR("Error while reading extent\n");
            seek_pointer = READ_ERROR;
            goto out;
        }

        buf += rd;
        seek_pointer += rd;
        size -= rd;
        TRACE("file_read size=%llu rd=%llu seek_pointer=%llu\n", size, rd, seek_pointer);

        if (!size)
            break;
    } while (!(res = next_slot(BtrFsInfo, &key, &path)));

    if (res)
    {
        seek_pointer = READ_ERROR;
        goto out;
    }

    seek_pointer -= offset;
out:
    free_path(&path);
    return seek_pointer;
}

////////////////////////////////////////
///////////// INODE
////////////////////////////////////////


static u64 btrfs_lookup_inode_ref(PBTRFS_INFO BtrFsInfo,
                                  const struct btrfs_root_item *root, u64 inr,
                                  struct btrfs_inode_ref *refp, char *name)
{
    struct btrfs_path path;
    struct btrfs_inode_ref *ref;
    u64 ret = INVALID_INODE;
    init_path(&BtrFsInfo->SuperBlock, &path);

    if (BtrFsSearchTreeType(BtrFsInfo, root, inr, BTRFS_INODE_REF_KEY, &path))
    {
        ref = (struct btrfs_inode_ref *) path_current_data(&path);

        if (refp)
            *refp = *ref;
        ret = path_current_disk_key(&path)->offset;
    }

    free_path(&path);
    return ret;
}

static int btrfs_lookup_inode(PBTRFS_INFO BtrFsInfo,
                              const struct btrfs_root_item *root,
                              struct btrfs_disk_key *location,
                              struct btrfs_inode_item *item,
                              struct btrfs_root_item *new_root)
{
    const struct btrfs_root_item tmp_root = *root;
    struct btrfs_path path;
    int res = -1;

//    if (location->type == BTRFS_ROOT_ITEM_KEY) {
//        if (btrfs_find_root(location->objectid, &tmp_root, NULL))
//            return -1;
//
//        location->objectid = tmp_root.root_dirid;
//        location->type = BTRFS_INODE_ITEM_KEY;
//        location->offset = 0;
//    }
    init_path(&BtrFsInfo->SuperBlock, &path);
    TRACE("Searching inode (%llu %u %llu)\n", location->objectid, location->type, location->offset);

    if (BtrFsSearchTree(BtrFsInfo, &tmp_root, location, &path))
    {
        if (item)
            *item = *((struct btrfs_inode_item *) path_current_data(&path));

        if (new_root)
            *new_root = tmp_root;

        res = 0;
    }

    free_path(&path);
    return res;
}

static BOOLEAN btrfs_readlink(PBTRFS_INFO BtrFsInfo,
                              const struct btrfs_root_item *root,
                              u64 inr, char **target)
{
    struct btrfs_path path;
    struct btrfs_file_extent_item *extent;
    char *data_ptr;
    BOOLEAN res = FALSE;

    init_path(&BtrFsInfo->SuperBlock, &path);

    if (!BtrFsSearchTreeType(BtrFsInfo, root, inr, BTRFS_EXTENT_DATA_KEY, &path))
        goto out;

    extent = (struct btrfs_file_extent_item *) path_current_data(&path);
    if (extent->type != BTRFS_FILE_EXTENT_INLINE)
    {
        ERR("Extent for symlink %llu not of INLINE type\n", inr);
        goto out;
    }

    if (extent->compression != BTRFS_COMPRESS_NONE)
    {
        ERR("Symlink %llu extent data compressed!\n", inr);
        goto out;
    }
    else if (extent->encryption != 0)
    {
        ERR("Symlink %llu extent data encrypted!\n", inr);
        goto out;
    }
    else if (extent->ram_bytes >= BtrFsInfo->SuperBlock.sectorsize)
    {
        ERR("Symlink %llu extent data too long (%llu)!\n", inr, extent->ram_bytes);
        goto out;
    }

    data_ptr = (char *) extent + offsetof(
        struct btrfs_file_extent_item, disk_bytenr);

    *target = FrLdrTempAlloc(extent->ram_bytes + 1, TAG_BTRFS_LINK);
    if (!*target)
    {
        ERR("Cannot allocate %llu bytes\n", extent->ram_bytes + 1);
        goto out;
    }

    memcpy(*target, data_ptr, extent->ram_bytes);
    (*target)[extent->ram_bytes] = '\0';

    res = TRUE;

out:
    free_path(&path);
    return res;
}

/* inr must be a directory (for regular files with multiple hard links this
   function returns only one of the parents of the file) */
static u64 get_parent_inode(PBTRFS_INFO BtrFsInfo,
                            const struct btrfs_root_item *root, u64 inr,
                            struct btrfs_inode_item *inode_item)
{
    struct btrfs_disk_key key;
    u64 res;

    if (inr == BTRFS_FIRST_FREE_OBJECTID)
    {
//        if (root->objectid != btrfs_info.fs_root.objectid) {
//            u64 parent;
//            struct btrfs_root_ref ref;
//
//            parent = btrfs_lookup_root_ref(root->objectid, &ref,
//                                           NULL);
//            if (parent == -1ULL)
//                return -1ULL;
//
//            if (btrfs_find_root(parent, root, NULL))
//                return -1ULL;
//
//            inr = ref.dirid;
//        }

        if (inode_item)
        {
            key.objectid = inr;
            key.type = BTRFS_INODE_ITEM_KEY;
            key.offset = 0;

            if (btrfs_lookup_inode(BtrFsInfo, root, &key, inode_item, NULL))
                return INVALID_INODE;
        }

        return inr;
    }

    res = btrfs_lookup_inode_ref(BtrFsInfo, root, inr, NULL, NULL);
    if (res == INVALID_INODE)
        return INVALID_INODE;

    if (inode_item)
    {
        key.objectid = res;
        key.type = BTRFS_INODE_ITEM_KEY;
        key.offset = 0;

        if (btrfs_lookup_inode(BtrFsInfo, root, &key, inode_item, NULL))
            return INVALID_INODE;
    }

    return res;
}

static inline int next_length(const char *path)
{
    int res = 0;
    while (*path != '\0' && *path != '/' && *path != '\\' && res <= BTRFS_NAME_MAX)
        ++res, ++path;
    return res;
}

static inline const char *skip_current_directories(const char *cur)
{
    while (1)
    {
        if (cur[0] == '/' || cur[0] == '\\')
            ++cur;
        else if (cur[0] == '.' && (cur[1] == '/' || cur[1] == '\\'))
            cur += 2;
        else
            break;
    }

    return cur;
}

static u64 btrfs_lookup_path(PBTRFS_INFO BtrFsInfo,
                             const struct btrfs_root_item *root, u64 inr, const char *path,
                             u8 *type_p, struct btrfs_inode_item *inode_item_p, int symlink_limit,
                             _Out_opt_ PCHAR filename_buffer, _Inout_ PULONG filename_length)
{
    struct btrfs_dir_item item;
    struct btrfs_inode_item inode_item;
    u8 type = BTRFS_FT_DIR;
    int len, have_inode = 0;
    const char *cur = path;
    const char *last_elem;
    int last_elem_len;

    if (*cur == '/' || *cur == '\\')
    {
        ++cur;
        inr = root->root_dirid;
    }

    do
    {
        cur = skip_current_directories(cur);

        len = next_length(cur);
        if (len > BTRFS_NAME_MAX)
        {
            ERR("%s: Name too long at \"%.*s\"\n", BTRFS_NAME_MAX, cur);
            return INVALID_INODE;
        }

        /* Save the pointer/length of the current path element */
        last_elem = cur;
        last_elem_len = len;

        if (len == 1 && cur[0] == '.')
            break;

        if (len == 2 && cur[0] == '.' && cur[1] == '.')
        {
            cur += 2;
            inr = get_parent_inode(BtrFsInfo, root, inr, &inode_item);
            if (inr == INVALID_INODE)
                return INVALID_INODE;

            type = BTRFS_FT_DIR;
            continue;
        }

        if (!*cur)
            break;

        if (!BtrFsLookupDirItem(BtrFsInfo, root, inr, cur, len, &item))
        {
            TRACE("Try to find case-insensitive, path=%s inr=%llu s=%.*s\n", path, inr, len, cur);
            if (!BtrFsLookupDirItemI(BtrFsInfo, root, inr, cur, len, &item))
                return INVALID_INODE;
        }

        type = item.type;
        have_inode = 1;
        if (btrfs_lookup_inode(BtrFsInfo, root, &item.location, &inode_item, NULL))
            return INVALID_INODE;

        if (type == BTRFS_FT_SYMLINK && symlink_limit >= 0)
        {
            char *link_target = NULL;

            if (!symlink_limit)
            {
                TRACE("%s: Too much symlinks!\n");
                return INVALID_INODE;
            }

            /* btrfs_readlink allocates link_target by itself */
            if (!btrfs_readlink(BtrFsInfo, root, item.location.objectid, &link_target))
                return INVALID_INODE;

            inr = btrfs_lookup_path(BtrFsInfo, root, inr, link_target,
                                    &type, &inode_item, symlink_limit - 1,
                                    NULL, NULL);

            FrLdrTempFree(link_target, TAG_BTRFS_LINK);

            if (inr == INVALID_INODE)
                return INVALID_INODE;
        } else if (type != BTRFS_FT_DIR && cur[len])
        {
            TRACE("%s: \"%.*s\" not a directory\n", (int) (cur - path + len), path);
            return INVALID_INODE;
        } else
        {
            inr = item.location.objectid;
        }

        cur += len;
    } while (*cur);

    if (type_p)
        *type_p = type;

    if (inode_item_p)
    {
        if (!have_inode)
        {
            struct btrfs_disk_key key;
            key.objectid = inr;
            key.type = BTRFS_INODE_ITEM_KEY;
            key.offset = 0;

            if (btrfs_lookup_inode(BtrFsInfo, root, &key, &inode_item, NULL))
                return INVALID_INODE;
        }

        *inode_item_p = inode_item;
    }

    if (filename_buffer)
    {
        /* Copy the file name, perhaps truncated */
        *filename_length = min(*filename_length, last_elem_len);
        RtlCopyMemory(filename_buffer, last_elem, *filename_length);
    }

    return inr;
}


ARC_STATUS BtrFsClose(ULONG FileId)
{
    pbtrfs_file_info phandle = FsGetDeviceSpecific(FileId);
    TRACE("BtrFsClose %lu\n", FileId);

    FrLdrTempFree(phandle, TAG_BTRFS_FILE);
    return ESUCCESS;
}

ARC_STATUS BtrFsGetFileInformation(ULONG FileId, FILEINFORMATION *Information)
{
    pbtrfs_file_info phandle = FsGetDeviceSpecific(FileId);

    RtlZeroMemory(Information, sizeof(*Information));
    Information->EndingAddress.QuadPart = phandle->inode.size;
    Information->CurrentAddress.QuadPart = phandle->position;

    /* Set the ARC file attributes */
    Information->Attributes = phandle->Attributes;

    /* Copy the file name, perhaps truncated, and NUL-terminated */
    Information->FileNameLength = min(phandle->FileNameLength, sizeof(Information->FileName) - 1);
    RtlCopyMemory(Information->FileName, phandle->FileName, Information->FileNameLength);
    Information->FileName[Information->FileNameLength] = ANSI_NULL;

    TRACE("BtrFsGetFileInformation(%lu) -> FileSize = %llu, FilePointer = 0x%llx\n",
          FileId, Information->EndingAddress.QuadPart, Information->CurrentAddress.QuadPart);

    return ESUCCESS;
}

ARC_STATUS BtrFsOpen(CHAR *Path, OPENMODE OpenMode, ULONG *FileId)
{
    PBTRFS_INFO BtrFsInfo;
    ULONG DeviceId;
    ULONG FileNameLength;
    u64 inr;
    u8 type;

    btrfs_file_info temp_file_info;
    pbtrfs_file_info phandle;

    TRACE("BtrFsOpen %s\n", Path);

    /* Check parameters */
    if (OpenMode != OpenReadOnly)
        return EACCES;

    /* Get underlying device */
    DeviceId = FsGetDeviceId(*FileId);
    BtrFsInfo = BtrFsVolumes[DeviceId];

    temp_file_info.FileNameLength = 0;
    temp_file_info.FileName[0] = ANSI_NULL;
    FileNameLength = sizeof(temp_file_info.FileName) - 1;

    inr = btrfs_lookup_path(BtrFsInfo, &BtrFsInfo->FsRoot,
                            BtrFsInfo->FsRoot.root_dirid,
                            Path, &type, &temp_file_info.inode, 40,
                            temp_file_info.FileName, &FileNameLength);
    if (inr == INVALID_INODE)
    {
        TRACE("Cannot lookup file %s\n", Path);
        return ENOENT;
    }
    if (type != BTRFS_FT_REG_FILE)
    {
        TRACE("Not a regular file: %s\n", Path);
        return EISDIR;
    }

    temp_file_info.FileNameLength = FileNameLength;

    /* Map the attributes to ARC file attributes. NOTE: We don't look
     * at the "user.DOSATTRIB" (EA_DOSATTRIB) WinBtrfs-compatible XATTR. */
    temp_file_info.Attributes = 0;
    if (!(temp_file_info.inode.mode & (_S_IWUSR | _S_IWGRP | _S_IWOTH)))
        temp_file_info.Attributes |= ReadOnlyFile;
    if (_S_ISDIR(temp_file_info.inode.mode))
        temp_file_info.Attributes |= DirectoryFile;

    /* Set hidden attribute for all entries starting with '.' */
    if ((temp_file_info.FileNameLength >= 2 && temp_file_info.FileName[0] == '.') &&
         ((temp_file_info.FileNameLength == 2 && temp_file_info.FileName[1] != '.') ||
           temp_file_info.FileNameLength >= 3))
    {
        temp_file_info.Attributes |= HiddenFile;
    }

    TRACE("found inode inr=%llu size=%llu\n", inr, temp_file_info.inode.size);

    temp_file_info.inr = inr;
    temp_file_info.position = 0;

    phandle = FrLdrTempAlloc(sizeof(btrfs_file_info), TAG_BTRFS_FILE);
    if (!phandle)
        return ENOMEM;

    RtlCopyMemory(phandle, &temp_file_info, sizeof(btrfs_file_info));
    phandle->Volume = BtrFsInfo;

    FsSetDeviceSpecific(*FileId, phandle);
    return ESUCCESS;
}

ARC_STATUS BtrFsRead(ULONG FileId, VOID *Buffer, ULONG Size, ULONG *BytesRead)
{
    pbtrfs_file_info phandle = FsGetDeviceSpecific(FileId);
    u64 rd;

    TRACE("BtrFsRead %lu, size=%lu \n", FileId, Size);

    if (!Size)
        Size = phandle->inode.size;

    if (Size > phandle->inode.size)
        Size = phandle->inode.size;

    rd = btrfs_file_read(phandle->Volume, &phandle->Volume->FsRoot,
                         phandle->inr, phandle->position, Size, Buffer);
    if (rd == READ_ERROR)
    {
        TRACE("An error occured while reading file %lu\n", FileId);
        return ENOENT;
    }

    phandle->position += rd;
    *BytesRead = rd;
    return ESUCCESS;
}

ARC_STATUS BtrFsSeek(ULONG FileId, LARGE_INTEGER *Position, SEEKMODE SeekMode)
{
    pbtrfs_file_info phandle = FsGetDeviceSpecific(FileId);
    LARGE_INTEGER NewPosition = *Position;

    switch (SeekMode)
    {
        case SeekAbsolute:
            break;
        case SeekRelative:
            NewPosition.QuadPart += phandle->position;
            break;
        default:
            ASSERT(FALSE);
            return EINVAL;
    }

    if (NewPosition.QuadPart >= phandle->inode.size)
        return EINVAL;

    phandle->position = NewPosition.QuadPart;
    return ESUCCESS;
}


/**
 * @brief
 * Returns the size of the BTRFS volume laid on the storage media device
 * opened via @p DeviceId.
 **/
ULONGLONG
BtrFsGetVolumeSize(
    _In_ ULONG DeviceId)
{
    PBTRFS_INFO Volume = BtrFsVolumes[DeviceId];
    ASSERT(Volume);

    /* NOTE: BytesPerSector is given by Volume->SuperBlock.sectorsize */
    return Volume->SuperBlock.total_bytes;
}


const DEVVTBL BtrFsFuncTable =
{
    BtrFsClose,
    BtrFsGetFileInformation,
    BtrFsOpen,
    BtrFsRead,
    BtrFsSeek,
    L"btrfs",
};

/*
 * Reads the newest good superblock of a drive. A power cut can leave the first
 * one half written, the others are written after it.
 */
static BOOLEAN read_super_block(ULONG DeviceId, struct btrfs_super_block *SuperBlock)
{
    static const u64 Places[] = { BTRFS_SUPER_INFO_OFFSET, 0x4000000ULL, 0x4000000000ULL };
    struct btrfs_super_block *Block;
    FILEINFORMATION Info;
    BOOLEAN Found = FALSE;
    ULONG i;

    Block = FrLdrTempAlloc(BTRFS_SUPER_INFO_SIZE, TAG_BTRFS_INFO);
    if (!Block)
        return FALSE;

    btrfs_init_crc32c();

    for (i = 0; i < _countof(Places); i++)
    {
        /* Only look for the copies where there is something to rescue */
        if (i > 0 && (Found || ArcGetFileInformation(DeviceId, &Info) != ESUCCESS ||
                      (u64)Info.EndingAddress.QuadPart - Info.StartingAddress.QuadPart < Places[i] + BTRFS_SUPER_INFO_SIZE))
        {
            break;
        }

        if (!disk_read(DeviceId, Places[i], Block, BTRFS_SUPER_INFO_SIZE))
            break;

        if (Block->magic != BTRFS_MAGIC_N)
            break;

        if (Block->csum_type == 0)
        {
            u32 crc = ~crc32c_le(~0U, (const char*)Block + BTRFS_CSUM_SIZE, BTRFS_SUPER_INFO_SIZE - BTRFS_CSUM_SIZE);

            if (memcmp(Block->csum, &crc, sizeof(crc)))
            {
                ERR("Superblock %lu is damaged\n", i);
                continue;
            }
        }

        RtlCopyMemory(SuperBlock, Block, sizeof(*SuperBlock));
        Found = TRUE;
    }

    FrLdrTempFree(Block, TAG_BTRFS_INFO);
    return Found;
}

/* Finds the drives that belong to a file system, and sorts the newest ones first */
static ULONG
find_members(
    _In_ const u8 *Id,
    _Out_ BTRFS_MEMBER *Members,
    _Out_opt_ struct btrfs_super_block *Newest)
{
    struct btrfs_super_block *Block;
    ULONG Count = 0, DeviceId, i, j;
    PCSTR Name;

    Block = FrLdrTempAlloc(sizeof(*Block), TAG_BTRFS_INFO);
    if (!Block)
        return 0;

    for (i = 0; Count < BTRFS_MAX_MEMBERS && (Name = FsEnumDevices(i)); i++)
    {
        if (!strstr(Name, "rdisk(") || !strstr(Name, "partition(") || strstr(Name, "partition(0)"))
            continue;

        if (ArcOpen((PSTR)Name, OpenReadOnly, &DeviceId) != ESUCCESS)
            continue;

        if (!read_super_block(DeviceId, Block) || memcmp(Block->fsid, Id, BTRFS_FSID_SIZE))
        {
            ArcClose(DeviceId);
            continue;
        }

        if (Newest && (Count == 0 || Block->generation > Members[0].generation))
            *Newest = *Block;

        for (j = Count; j > 0 && Members[j - 1].generation < Block->generation; j--)
            Members[j] = Members[j - 1];
        Members[j].DeviceId = DeviceId;
        Members[j].devid = Block->dev_item.devid;
        Members[j].generation = Block->generation;
        Count++;
        TRACE("%s is drive %llu, generation %llx\n", Name, Block->dev_item.devid, Block->generation);
    }

    FrLdrTempFree(Block, TAG_BTRFS_INFO);
    return Count;
}

/*
 * A team of drives has a name of its own, btrfs(xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx),
 * so that it starts no matter which of the drives are there.
 */
static ARC_STATUS TeamClose(ULONG FileId)
{
    return ArcClose((ULONG)(ULONG_PTR)FsGetDeviceSpecific(FileId));
}

static ARC_STATUS TeamGetFileInformation(ULONG FileId, FILEINFORMATION *Information)
{
    return ArcGetFileInformation((ULONG)(ULONG_PTR)FsGetDeviceSpecific(FileId), Information);
}

static ARC_STATUS TeamOpen(CHAR *Path, OPENMODE OpenMode, ULONG *FileId)
{
    BTRFS_MEMBER Members[BTRFS_MAX_MEMBERS];
    u8 Id[BTRFS_FSID_SIZE] = { 0 };
    ULONG Digits = 0, Count, i;
    PCSTR p;

    if (OpenMode != OpenReadOnly)
        return EACCES;

    p = strchr(Path, '(');
    if (!p)
        return EINVAL;

    for (++p; *p && *p != ')'; ++p)
    {
        u8 Digit;

        if (*p == '-')
            continue;
        if (*p >= '0' && *p <= '9')
            Digit = *p - '0';
        else if ((*p | 0x20) >= 'a' && (*p | 0x20) <= 'f')
            Digit = (*p | 0x20) - 'a' + 10;
        else
            return EINVAL;

        if (Digits >= 2 * BTRFS_FSID_SIZE)
            return EINVAL;
        Id[Digits / 2] |= (Digits % 2) ? Digit : (Digit << 4);
        Digits++;
    }
    if (Digits != 2 * BTRFS_FSID_SIZE)
        return EINVAL;

    Count = find_members(Id, Members, NULL);
    if (Count == 0)
        return ENODEV;

    for (i = 1; i < Count; i++)
        ArcClose(Members[i].DeviceId);

    FsSetDeviceSpecific(*FileId, (PVOID)(ULONG_PTR)Members[0].DeviceId);
    return ESUCCESS;
}

static ARC_STATUS TeamRead(ULONG FileId, VOID *Buffer, ULONG Size, ULONG *BytesRead)
{
    return ArcRead((ULONG)(ULONG_PTR)FsGetDeviceSpecific(FileId), Buffer, Size, BytesRead);
}

static ARC_STATUS TeamSeek(ULONG FileId, LARGE_INTEGER *Position, SEEKMODE SeekMode)
{
    return ArcSeek((ULONG)(ULONG_PTR)FsGetDeviceSpecific(FileId), Position, SeekMode);
}

const DEVVTBL BtrFsTeamVtbl =
{
    TeamClose,
    TeamGetFileInformation,
    TeamOpen,
    TeamRead,
    TeamSeek,
};

/*
 * A file system can hold several complete trees of files. The root tree names the one to start with, "default".
 * Going back to an earlier day changes that name (PawOS Backup, FSCTL_BTRFS_SET_DEFAULT_SUBVOL in the driver).
 */
static u64 find_default_subvolume(PBTRFS_INFO BtrFsInfo, const struct btrfs_root_item *RootTree)
{
    struct btrfs_dir_item Item;

    if (!(BtrFsInfo->SuperBlock.incompat_flags & BTRFS_FEATURE_INCOMPAT_DEFAULT_SUBVOL))
        return BTRFS_FS_TREE_OBJECTID;

    if (!BtrFsLookupDirItem(BtrFsInfo, RootTree, BtrFsInfo->SuperBlock.root_dir_objectid, "default", 7, &Item) ||
        Item.location.type != BTRFS_ROOT_ITEM_KEY)
    {
        ERR("The default subvolume is not named\n");
        return BTRFS_FS_TREE_OBJECTID;
    }

    return Item.location.objectid;
}

/*
 * The key of the first tree has the offset 0, that of a snapshot when it was made. So look for the place right behind the last
 * possible one: what is searched is then just before it, and always in the same leaf.
 */
static BOOLEAN find_root_item(PBTRFS_INFO BtrFsInfo, const struct btrfs_root_item *RootTree, u64 Subvolume, struct btrfs_path *path)
{
    struct btrfs_disk_key key;

    key.objectid = Subvolume;
    key.type = BTRFS_ROOT_ITEM_KEY;
    key.offset = (u64)-1;

    if (!BtrFsSearchTree(BtrFsInfo, RootTree, &key, path))
    {
        if (path->itemsnr[0] == 0)
            return FALSE;
        /* At the end of a leaf it gives the last item, which is before it already */
        if (btrfs_comp_keys(&key, path_current_disk_key(path)) < 0)
        {
            if (path->slots[0] == 0)
                return FALSE;
            path->slots[0]--;
        }
    }

    return !btrfs_comp_keys_type(&key, path_current_disk_key(path));
}

/* What this start of the PC does about the note in pawtry.h. Drives get mounted many times, and all of it has to come
 * from the same tree. */
static enum { TryLook, TryTaken, TryNot } BtrFsTryState = TryLook;
static PAWTRY BtrFsTry;

/* The new tree that an update left to be tried, or 0 */
static u64 find_try(ULONG DeviceId, const u8 *FsId)
{
    PAWTRY *Try;
    PUCHAR Sector;
    u64 Subvolume = 0;

    if (BtrFsTryState == TryNot || !MachVtbl.DiskWriteReserved)
        return 0;
    if (BtrFsTryState == TryTaken)
        return memcmp(BtrFsTry.FsId, FsId, sizeof(BtrFsTry.FsId)) ? 0 : BtrFsTry.Subvolume;

    /* As much as the largest sector */
    Sector = FrLdrTempAlloc(4096, TAG_BTRFS_INFO);
    if (!Sector)
        return 0;
    Try = (PAWTRY *)Sector;
    if (disk_read(DeviceId, PAWTRY_OFFSET, Sector, 4096) &&
        Try->Magic == PAWTRY_MAGIC && Try->Check == PawTry_Check(Try) &&
        Try->Tries != 0 && Try->Tries <= PAWTRY_MOST && !memcmp(Try->FsId, FsId, sizeof(Try->FsId)))
    {
        Subvolume = Try->Subvolume;
    }
    FrLdrTempFree(Sector, TAG_BTRFS_INFO);
    return Subvolume;
}

static BOOLEAN set_subvolume(PBTRFS_INFO BtrFsInfo, u64 Subvolume)
{
    struct btrfs_root_item RootTree;
    struct btrfs_path path;
    BOOLEAN Found;

    RootTree.bytenr = BtrFsInfo->SuperBlock.root;
    RootTree.level = BtrFsInfo->SuperBlock.root_level;
    init_path(&BtrFsInfo->SuperBlock, &path);
    Found = find_root_item(BtrFsInfo, &RootTree, Subvolume, &path);
    if (Found)
    {
        BtrFsInfo->FsRoot = *(struct btrfs_root_item *)path_current_data(&path);
        BtrFsInfo->Subvolume = Subvolume;
    }
    free_path(&path);
    return Found;
}

VOID
BtrFsUseTry(
    _In_ ULONG DeviceId)
{
    PBTRFS_INFO BtrFsInfo = DeviceId < _countof(BtrFsVolumes) ? BtrFsVolumes[DeviceId] : NULL;
    struct btrfs_root_item RootTree;
    BOOLEAN Written = TRUE;
    ULONG i;

    if (!BtrFsInfo || !BtrFsInfo->Trying || BtrFsTryState != TryLook)
        return;

    BtrFsTry.Magic = PAWTRY_MAGIC;
    BtrFsTry.Subvolume = BtrFsInfo->Subvolume;
    RtlCopyMemory(BtrFsTry.FsId, BtrFsInfo->SuperBlock.fsid, sizeof(BtrFsTry.FsId));
    BtrFsTry.Tries = 0;
    BtrFsTry.Check = PawTry_Check(&BtrFsTry);

    /* On every drive of a team, whichever is read next time */
    for (i = 0; i < BtrFsInfo->MemberCount; i++)
    {
        if (!MachVtbl.DiskWriteReserved(BtrFsInfo->Members[i].DeviceId, PAWTRY_OFFSET, &BtrFsTry, sizeof(BtrFsTry)))
            Written = FALSE;
    }
    if (Written)
    {
        TRACE("Trying the subvolume %I64x\n", BtrFsTry.Subvolume);
        BtrFsTryState = TryTaken;
        return;
    }

    /* Without the note it would be tried for ever, also if it can't start. So rather the old one. */
    ERR("The try can't be written down, using the default subvolume\n");
    BtrFsTryState = TryNot;
    BtrFsInfo->Trying = FALSE;
    RootTree.bytenr = BtrFsInfo->SuperBlock.root;
    RootTree.level = BtrFsInfo->SuperBlock.root_level;
    set_subvolume(BtrFsInfo, find_default_subvolume(BtrFsInfo, &RootTree));
}

SHIELD_NOTE
BtrFsTakeShieldNote(
    _In_ ULONG DeviceId)
{
    PBTRFS_INFO BtrFsInfo = DeviceId < _countof(BtrFsVolumes) ? BtrFsVolumes[DeviceId] : NULL;
    SHIELD_NOTE Answer = ShieldNoNote;
    PAWTRY Note;
    PUCHAR Sector;
    ULONG i;

    if (!BtrFsInfo || !MachVtbl.DiskWriteReserved)
        return ShieldNoNote;

    Sector = FrLdrTempAlloc(4096, TAG_BTRFS_INFO);
    if (!Sector)
        return ShieldNoNote;
    RtlZeroMemory(&Note, sizeof(Note));
    if (disk_read(BtrFsInfo->Members[0].DeviceId, SHIELDNOTE_OFFSET, Sector, 4096))
        RtlCopyMemory(&Note, Sector, sizeof(Note));
    FrLdrTempFree(Sector, TAG_BTRFS_INFO);

    if (Note.Magic != SHIELDNOTE_MAGIC || Note.Check != PawTry_Check(&Note) ||
        Note.Subvolume != BtrFsInfo->Subvolume || memcmp(Note.FsId, BtrFsInfo->SuperBlock.fsid, sizeof(Note.FsId)))
    {
        return ShieldNoNote;
    }
    if (Note.Tries == 0)
        return ShieldFailed;

    /* If it can't be taken back on every drive, nobody would notice trouble: then not early */
    Note.Tries = 0;
    Note.Check = PawTry_Check(&Note);
    Answer = ShieldEarly;
    for (i = 0; i < BtrFsInfo->MemberCount; i++)
    {
        if (!MachVtbl.DiskWriteReserved(BtrFsInfo->Members[i].DeviceId, SHIELDNOTE_OFFSET, &Note, sizeof(Note)))
            Answer = ShieldNoNote;
    }
    return Answer;
}

/* TRUE from the moment this start of the PC is the one that an update gets */
BOOLEAN
BtrFsIsTrying(VOID)
{
    return BtrFsTryState == TryTaken;
}

ULONGLONG
BtrFsGetSubvolume(
    _In_ ULONG DeviceId)
{
    if (DeviceId >= _countof(BtrFsVolumes) || !BtrFsVolumes[DeviceId])
        return 0;
    return BtrFsVolumes[DeviceId]->Subvolume;
}

const DEVVTBL *BtrFsMount(ULONG DeviceId)
{
    PBTRFS_INFO BtrFsInfo;
    struct btrfs_root_item fs_root_item;
    u64 Try;

    TRACE("Enter BtrFsMount(%lu)\n", DeviceId);

    BtrFsInfo = FrLdrTempAlloc(sizeof(BTRFS_INFO), TAG_BTRFS_INFO);
    if (!BtrFsInfo)
        return NULL;
    RtlZeroMemory(BtrFsInfo, sizeof(BTRFS_INFO));

    /* Check if SuperBlock is valid. If yes, return BTRFS function table */
    if (!read_super_block(DeviceId, &BtrFsInfo->SuperBlock))
    {
        FrLdrTempFree(BtrFsInfo, TAG_BTRFS_INFO);
        return NULL;
    }

    BtrFsInfo->DeviceId = DeviceId;
    TRACE("BtrFsMount(%lu) superblock magic ok\n", DeviceId);

    /* The other drives of the team, and the superblock of the most recent one */
    if (BtrFsInfo->SuperBlock.num_devices > 1)
    {
        u8 Id[BTRFS_FSID_SIZE];

        RtlCopyMemory(Id, BtrFsInfo->SuperBlock.fsid, sizeof(Id));
        BtrFsInfo->MemberCount = find_members(Id, BtrFsInfo->Members, &BtrFsInfo->SuperBlock);
    }

    if (BtrFsInfo->MemberCount == 0)
    {
        BtrFsInfo->MemberCount = 1;
        BtrFsInfo->Members[0].DeviceId = DeviceId;
        BtrFsInfo->Members[0].devid = BtrFsInfo->SuperBlock.dev_item.devid;
        BtrFsInfo->Members[0].generation = BtrFsInfo->SuperBlock.generation;
    }

    btrfs_read_sys_chunk_array(BtrFsInfo);
    btrfs_read_chunk_tree(BtrFsInfo);

    /* setup roots */
    fs_root_item.bytenr = BtrFsInfo->SuperBlock.root;
    fs_root_item.level = BtrFsInfo->SuperBlock.root_level;

    Try = find_try(BtrFsInfo->Members[0].DeviceId, BtrFsInfo->SuperBlock.fsid);
    BtrFsInfo->Trying = (Try != 0 && set_subvolume(BtrFsInfo, Try));
    if (!BtrFsInfo->Trying &&
        !set_subvolume(BtrFsInfo, find_default_subvolume(BtrFsInfo, &fs_root_item)))
    {
        FrLdrTempFree(BtrFsInfo, TAG_BTRFS_INFO);
        return NULL;
    }

    /* Remember BTRFS volume information */
    BtrFsVolumes[DeviceId] = BtrFsInfo;

    TRACE("BtrFsMount(%lu) success\n", DeviceId);
    return &BtrFsFuncTable;
}
