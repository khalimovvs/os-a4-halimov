#include "vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define INODES_PER_BLOCK  (VFS_BLOCK_SIZE / (uint32_t)sizeof(VfsInode))   /* 32 */
#define ENTRIES_PER_BLOCK (VFS_BLOCK_SIZE / (uint32_t)sizeof(VfsDirEntry)) /* 64 */

const char *vfs_strerror(VfsError err)
{
    switch (err) {
        case VFS_OK:                return "Muvaffaqiyatli";
        case VFS_ERR_INVALID_ARG:   return "Noto'g'ri argument";
        case VFS_ERR_IO:            return "Disk kirish/chiqish (I/O) xatoligi";
        case VFS_ERR_NOT_MOUNTED:   return "Virtual disk ulanmagan (mount qilinmagan)";
        case VFS_ERR_BAD_MAGIC:     return "Noto'g'ri disk formati (MiniFS magic topilmadi)";
        case VFS_ERR_NOT_FOUND:     return "Fayl yoki katalog topilmadi";
        case VFS_ERR_EXISTS:        return "Bunday nomli fayl yoki katalog allaqachon mavjud";
        case VFS_ERR_NO_SPACE:      return "Diskda bo'sh bloklar qolmadi";
        case VFS_ERR_NO_INODES:     return "Diskda bo'sh inode qolmadi";
        case VFS_ERR_NOT_DIR:       return "Yo'l katalog emas";
        case VFS_ERR_IS_DIR:        return "Ko'rsatilgan obyekt katalog (fayl emas)";
        case VFS_ERR_NOT_EMPTY:     return "Katalog bo'sh emas";
        case VFS_ERR_NAME_TOO_LONG: return "Nom juda uzun (maksimal 55 belgi)";
        case VFS_ERR_TOO_LARGE:     return "Fayl hajmi maksimal ruxsat etilgan chegaradan oshdi";
        case VFS_ERR_INVALID_OP:    return "Ruxsat etilmagan amal";
        case VFS_ERR_MEMORY:        return "Operativ xotira yetarli emas";
        default:                    return "Noma'lum xatolik";
    }
}

/* =========================================================================
 * Ichki yordamchi funksiyalar (Metadata, Inode, Bloklar)
 * ========================================================================= */

static VfsError fs_read_inode(VfsContext *ctx, uint32_t id, VfsInode *out)
{
    if (!ctx || !ctx->fp || !out || id >= ctx->sb.total_inodes) {
        return VFS_ERR_INVALID_ARG;
    }

    uint32_t blk = ctx->sb.inode_table_start + (id / INODES_PER_BLOCK);
    uint32_t idx = id % INODES_PER_BLOCK;

    uint8_t buf[VFS_BLOCK_SIZE];
    VfsError err = disk_read_block(ctx->fp, blk, buf);
    if (err != VFS_OK) {
        return err;
    }

    memcpy(out, buf + idx * sizeof(VfsInode), sizeof(VfsInode));
    return VFS_OK;
}

static VfsError fs_write_inode(VfsContext *ctx, uint32_t id, const VfsInode *in)
{
    if (!ctx || !ctx->fp || !in || id >= ctx->sb.total_inodes) {
        return VFS_ERR_INVALID_ARG;
    }

    uint32_t blk = ctx->sb.inode_table_start + (id / INODES_PER_BLOCK);
    uint32_t idx = id % INODES_PER_BLOCK;

    uint8_t buf[VFS_BLOCK_SIZE];
    VfsError err = disk_read_block(ctx->fp, blk, buf);
    if (err != VFS_OK) {
        return err;
    }

    memcpy(buf + idx * sizeof(VfsInode), in, sizeof(VfsInode));
    return disk_write_block(ctx->fp, blk, buf);
}

/* Superblock va bitmaplarni diskka sinxronlash */
static VfsError fs_sync_metadata(VfsContext *ctx)
{
    if (!ctx || !ctx->fp) {
        return VFS_ERR_INVALID_ARG;
    }

    uint8_t sb_buf[VFS_BLOCK_SIZE];
    memset(sb_buf, 0, sizeof(sb_buf));
    memcpy(sb_buf, &ctx->sb, sizeof(VfsSuperblock));

    VfsError err = disk_write_block(ctx->fp, ctx->sb.inode_bitmap_block, ctx->inode_bitmap);
    if (err != VFS_OK) {
        return err;
    }
    err = disk_write_block(ctx->fp, ctx->sb.block_bitmap_block, ctx->block_bitmap);
    if (err != VFS_OK) {
        return err;
    }
    return disk_write_block(ctx->fp, VFS_SUPERBLOCK_IDX, sb_buf);
}

static VfsError fs_alloc_inode(VfsContext *ctx, uint32_t *out_id)
{
    int32_t id = bitmap_find_free(ctx->inode_bitmap, 0, ctx->sb.total_inodes);
    if (id < 0) {
        return VFS_ERR_NO_INODES;
    }
    bitmap_set(ctx->inode_bitmap, (uint32_t)id);
    if (ctx->sb.free_inodes > 0) {
        ctx->sb.free_inodes--;
    }
    *out_id = (uint32_t)id;
    return VFS_OK;
}

static void fs_free_inode(VfsContext *ctx, uint32_t id)
{
    if (id >= ctx->sb.total_inodes || !bitmap_get(ctx->inode_bitmap, id)) {
        return;
    }
    bitmap_clear(ctx->inode_bitmap, id);
    ctx->sb.free_inodes++;

    VfsInode blank;
    memset(&blank, 0, sizeof(blank));
    blank.id = id;
    blank.type = VFS_TYPE_FREE;
    (void)fs_write_inode(ctx, id, &blank);
}

/* Bo'sh ma'lumot blokini ajratadi va diskda nol bilan tozalaydi */
static VfsError fs_alloc_block(VfsContext *ctx, uint32_t *out_blk)
{
    int32_t blk = bitmap_find_free(ctx->block_bitmap, ctx->sb.data_block_start, ctx->sb.total_blocks);
    if (blk < 0) {
        return VFS_ERR_NO_SPACE;
    }

    uint8_t zero[VFS_BLOCK_SIZE];
    memset(zero, 0, sizeof(zero));
    VfsError err = disk_write_block(ctx->fp, (uint32_t)blk, zero);
    if (err != VFS_OK) {
        return err;
    }

    bitmap_set(ctx->block_bitmap, (uint32_t)blk);
    if (ctx->sb.free_blocks > 0) {
        ctx->sb.free_blocks--;
    }
    *out_blk = (uint32_t)blk;
    return VFS_OK;
}

static void fs_free_block(VfsContext *ctx, uint32_t blk)
{
    if (blk < ctx->sb.data_block_start || blk >= ctx->sb.total_blocks) {
        return;
    }
    if (!bitmap_get(ctx->block_bitmap, blk)) {
        return;
    }
    bitmap_clear(ctx->block_bitmap, blk);
    ctx->sb.free_blocks++;
}

/* Mantiqiy blok indeksidan (0..1035) fizik blok raqamini oladi */
static VfsError fs_get_inode_block(VfsContext *ctx, const VfsInode *in, uint32_t logical_idx, uint32_t *out_phys)
{
    if (logical_idx < VFS_DIRECT_BLOCKS) {
        *out_phys = in->direct[logical_idx];
        return VFS_OK;
    }

    uint32_t ind_idx = logical_idx - VFS_DIRECT_BLOCKS;
    if (ind_idx >= VFS_PTRS_PER_BLOCK) {
        return VFS_ERR_TOO_LARGE;
    }
    if (in->indirect == 0) {
        *out_phys = 0;
        return VFS_OK;
    }

    uint32_t ptrs[VFS_PTRS_PER_BLOCK];
    VfsError err = disk_read_block(ctx->fp, in->indirect, ptrs);
    if (err != VFS_OK) {
        return err;
    }

    *out_phys = ptrs[ind_idx];
    return VFS_OK;
}

/* Mantiqiy blok indeksiga fizik blok raqamini bog'laydi (kerak bo'lsa indirect blok ochadi) */
static VfsError fs_set_inode_block(VfsContext *ctx, VfsInode *in, uint32_t logical_idx, uint32_t phys_blk)
{
    if (logical_idx < VFS_DIRECT_BLOCKS) {
        in->direct[logical_idx] = phys_blk;
        return VFS_OK;
    }

    uint32_t ind_idx = logical_idx - VFS_DIRECT_BLOCKS;
    if (ind_idx >= VFS_PTRS_PER_BLOCK) {
        return VFS_ERR_TOO_LARGE;
    }

    if (in->indirect == 0) {
        uint32_t ind_blk = 0;
        VfsError err = fs_alloc_block(ctx, &ind_blk);
        if (err != VFS_OK) {
            return err;
        }
        in->indirect = ind_blk;
    }

    uint32_t ptrs[VFS_PTRS_PER_BLOCK];
    VfsError err = disk_read_block(ctx->fp, in->indirect, ptrs);
    if (err != VFS_OK) {
        return err;
    }

    ptrs[ind_idx] = phys_blk;
    return disk_write_block(ctx->fp, in->indirect, ptrs);
}

/* Inode egallagan barcha ma'lumot va indirect bloklarini bo'shatadi */
static VfsError fs_truncate_inode(VfsContext *ctx, VfsInode *in)
{
    for (uint32_t i = 0; i < VFS_DIRECT_BLOCKS; i++) {
        if (in->direct[i] != 0) {
            fs_free_block(ctx, in->direct[i]);
            in->direct[i] = 0;
        }
    }

    if (in->indirect != 0) {
        uint32_t ptrs[VFS_PTRS_PER_BLOCK];
        VfsError err = disk_read_block(ctx->fp, in->indirect, ptrs);
        if (err != VFS_OK) {
            return err;
        }
        for (uint32_t i = 0; i < VFS_PTRS_PER_BLOCK; i++) {
            if (ptrs[i] != 0) {
                fs_free_block(ctx, ptrs[i]);
            }
        }
        fs_free_block(ctx, in->indirect);
        in->indirect = 0;
    }

    in->size = 0;
    in->blocks_used = 0;
    in->modified_at = (int64_t)time(NULL);
    return VFS_OK;
}

/* =========================================================================
 * Katalog (Directory) operatsiyalari
 * ========================================================================= */

static VfsError dir_lookup(VfsContext *ctx, const VfsInode *dir, const char *name,
                           uint32_t *out_inode, uint8_t *out_type)
{
    if (dir->type != VFS_TYPE_DIR) {
        return VFS_ERR_NOT_DIR;
    }

    VfsDirEntry entries[ENTRIES_PER_BLOCK];
    for (uint32_t b = 0; b < dir->blocks_used; b++) {
        uint32_t phys = 0;
        VfsError err = fs_get_inode_block(ctx, dir, b, &phys);
        if (err != VFS_OK) {
            return err;
        }
        if (phys == 0) {
            continue;
        }

        err = disk_read_block(ctx->fp, phys, entries);
        if (err != VFS_OK) {
            return err;
        }

        for (uint32_t i = 0; i < ENTRIES_PER_BLOCK; i++) {
            if (entries[i].used && strcmp(entries[i].name, name) == 0) {
                if (out_inode) {
                    *out_inode = entries[i].inode_id;
                }
                if (out_type) {
                    *out_type = entries[i].type;
                }
                return VFS_OK;
            }
        }
    }

    return VFS_ERR_NOT_FOUND;
}

static VfsError dir_add_entry(VfsContext *ctx, VfsInode *dir, const char *name,
                              uint32_t child_inode, uint8_t child_type)
{
    if (dir->type != VFS_TYPE_DIR) {
        return VFS_ERR_NOT_DIR;
    }
    if (strlen(name) > VFS_MAX_NAME) {
        return VFS_ERR_NAME_TOO_LONG;
    }

    VfsDirEntry entries[ENTRIES_PER_BLOCK];

    /* Mavjud bloklardan bo'sh uyacha qidirish */
    for (uint32_t b = 0; b < dir->blocks_used; b++) {
        uint32_t phys = 0;
        VfsError err = fs_get_inode_block(ctx, dir, b, &phys);
        if (err != VFS_OK) {
            return err;
        }
        if (phys == 0) {
            continue;
        }

        err = disk_read_block(ctx->fp, phys, entries);
        if (err != VFS_OK) {
            return err;
        }

        for (uint32_t i = 0; i < ENTRIES_PER_BLOCK; i++) {
            if (!entries[i].used) {
                memset(&entries[i], 0, sizeof(VfsDirEntry));
                entries[i].inode_id = child_inode;
                entries[i].used = 1;
                entries[i].type = child_type;
                strncpy(entries[i].name, name, VFS_MAX_NAME);
                entries[i].name[VFS_MAX_NAME] = '\0';

                err = disk_write_block(ctx->fp, phys, entries);
                if (err != VFS_OK) {
                    return err;
                }
                dir->size += (uint32_t)sizeof(VfsDirEntry);
                dir->modified_at = (int64_t)time(NULL);
                return fs_write_inode(ctx, dir->id, dir);
            }
        }
    }

    /* Barcha bloklar to'la bo'lsa, katalog uchun yangi blok ajratamiz */
    if (dir->blocks_used >= VFS_MAX_FILE_BLOCKS) {
        return VFS_ERR_TOO_LARGE;
    }

    uint32_t new_blk = 0;
    VfsError err = fs_alloc_block(ctx, &new_blk);
    if (err != VFS_OK) {
        return err;
    }

    err = fs_set_inode_block(ctx, dir, dir->blocks_used, new_blk);
    if (err != VFS_OK) {
        fs_free_block(ctx, new_blk);
        return err;
    }

    memset(entries, 0, sizeof(entries));
    entries[0].inode_id = child_inode;
    entries[0].used = 1;
    entries[0].type = child_type;
    strncpy(entries[0].name, name, VFS_MAX_NAME);
    entries[0].name[VFS_MAX_NAME] = '\0';

    err = disk_write_block(ctx->fp, new_blk, entries);
    if (err != VFS_OK) {
        return err;
    }

    dir->blocks_used++;
    dir->size += (uint32_t)sizeof(VfsDirEntry);
    dir->modified_at = (int64_t)time(NULL);
    return fs_write_inode(ctx, dir->id, dir);
}

static VfsError dir_remove_entry(VfsContext *ctx, VfsInode *dir, const char *name)
{
    if (dir->type != VFS_TYPE_DIR) {
        return VFS_ERR_NOT_DIR;
    }

    VfsDirEntry entries[ENTRIES_PER_BLOCK];
    for (uint32_t b = 0; b < dir->blocks_used; b++) {
        uint32_t phys = 0;
        VfsError err = fs_get_inode_block(ctx, dir, b, &phys);
        if (err != VFS_OK) {
            return err;
        }
        if (phys == 0) {
            continue;
        }

        err = disk_read_block(ctx->fp, phys, entries);
        if (err != VFS_OK) {
            return err;
        }

        for (uint32_t i = 0; i < ENTRIES_PER_BLOCK; i++) {
            if (entries[i].used && strcmp(entries[i].name, name) == 0) {
                memset(&entries[i], 0, sizeof(VfsDirEntry));
                err = disk_write_block(ctx->fp, phys, entries);
                if (err != VFS_OK) {
                    return err;
                }
                if (dir->size >= (uint32_t)sizeof(VfsDirEntry)) {
                    dir->size -= (uint32_t)sizeof(VfsDirEntry);
                }
                dir->modified_at = (int64_t)time(NULL);
                return fs_write_inode(ctx, dir->id, dir);
            }
        }
    }

    return VFS_ERR_NOT_FOUND;
}

static VfsError dir_update_dotdot(VfsContext *ctx, VfsInode *dir, uint32_t new_parent_inode)
{
    VfsDirEntry entries[ENTRIES_PER_BLOCK];
    for (uint32_t b = 0; b < dir->blocks_used; b++) {
        uint32_t phys = 0;
        VfsError err = fs_get_inode_block(ctx, dir, b, &phys);
        if (err != VFS_OK) {
            return err;
        }
        if (phys == 0) {
            continue;
        }

        err = disk_read_block(ctx->fp, phys, entries);
        if (err != VFS_OK) {
            return err;
        }

        for (uint32_t i = 0; i < ENTRIES_PER_BLOCK; i++) {
            if (entries[i].used && strcmp(entries[i].name, "..") == 0) {
                entries[i].inode_id = new_parent_inode;
                return disk_write_block(ctx->fp, phys, entries);
            }
        }
    }
    return VFS_ERR_NOT_FOUND;
}

/* Katalog ichida faqat '.' va '..' qolgan bo'lsa 1 qaytaradi */
static VfsError dir_is_empty(VfsContext *ctx, const VfsInode *dir, int *out_empty)
{
    VfsDirEntry entries[ENTRIES_PER_BLOCK];
    for (uint32_t b = 0; b < dir->blocks_used; b++) {
        uint32_t phys = 0;
        VfsError err = fs_get_inode_block(ctx, dir, b, &phys);
        if (err != VFS_OK) {
            return err;
        }
        if (phys == 0) {
            continue;
        }

        err = disk_read_block(ctx->fp, phys, entries);
        if (err != VFS_OK) {
            return err;
        }

        for (uint32_t i = 0; i < ENTRIES_PER_BLOCK; i++) {
            if (entries[i].used &&
                strcmp(entries[i].name, ".") != 0 &&
                strcmp(entries[i].name, "..") != 0) {
                *out_empty = 0;
                return VFS_OK;
            }
        }
    }

    *out_empty = 1;
    return VFS_OK;
}

/* =========================================================================
 * Yo'l (Path) tahlili va yordamchi funksiyalar
 * ========================================================================= */

static VfsError fs_resolve_path(VfsContext *ctx, const char *path, uint32_t *out_inode)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!path || path[0] == '\0') {
        return VFS_ERR_INVALID_ARG;
    }

    char copy[VFS_MAX_PATH];
    if (strlen(path) >= sizeof(copy)) {
        return VFS_ERR_NAME_TOO_LONG;
    }
    strcpy(copy, path);

    uint32_t curr = (copy[0] == '/') ? ctx->sb.root_inode : ctx->cwd_inode;
    char *p = copy;

    while (*p != '\0') {
        while (*p == '/') {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        char *start = p;
        while (*p != '\0' && *p != '/') {
            p++;
        }
        if (*p == '/') {
            *p = '\0';
            p++;
        }

        if (strlen(start) > VFS_MAX_NAME) {
            return VFS_ERR_NAME_TOO_LONG;
        }

        VfsInode curr_in;
        VfsError err = fs_read_inode(ctx, curr, &curr_in);
        if (err != VFS_OK) {
            return err;
        }
        if (curr_in.type != VFS_TYPE_DIR) {
            return VFS_ERR_NOT_DIR;
        }

        uint32_t next_id = 0;
        err = dir_lookup(ctx, &curr_in, start, &next_id, NULL);
        if (err != VFS_OK) {
            return err;
        }
        curr = next_id;
    }

    *out_inode = curr;
    return VFS_OK;
}

/* Oxirgi komponent nomi va uning ota katalogi inode'ini ajratib beradi */
static VfsError fs_resolve_parent(VfsContext *ctx, const char *path,
                                  uint32_t *out_parent, char *out_name)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!path || path[0] == '\0') {
        return VFS_ERR_INVALID_ARG;
    }

    char copy[VFS_MAX_PATH];
    if (strlen(path) >= sizeof(copy)) {
        return VFS_ERR_NAME_TOO_LONG;
    }
    strcpy(copy, path);

    /* Oxiridagi ortiqcha '/' belgilarini olib tashlash */
    size_t len = strlen(copy);
    while (len > 1 && copy[len - 1] == '/') {
        copy[--len] = '\0';
    }

    if (strcmp(copy, "/") == 0) {
        return VFS_ERR_INVALID_OP;
    }

    char *last_slash = strrchr(copy, '/');
    const char *base = NULL;
    uint32_t parent_id = ctx->cwd_inode;

    if (!last_slash) {
        base = copy;
    } else if (last_slash == copy) {
        parent_id = ctx->sb.root_inode;
        base = last_slash + 1;
    } else {
        *last_slash = '\0';
        base = last_slash + 1;
        VfsError err = fs_resolve_path(ctx, copy, &parent_id);
        if (err != VFS_OK) {
            return err;
        }
    }

    if (!base || base[0] == '\0' || strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
        return VFS_ERR_INVALID_ARG;
    }
    if (strlen(base) > VFS_MAX_NAME) {
        return VFS_ERR_NAME_TOO_LONG;
    }

    VfsInode parent_in;
    VfsError err = fs_read_inode(ctx, parent_id, &parent_in);
    if (err != VFS_OK) {
        return err;
    }
    if (parent_in.type != VFS_TYPE_DIR) {
        return VFS_ERR_NOT_DIR;
    }

    *out_parent = parent_id;
    strcpy(out_name, base);
    return VFS_OK;
}

/* candidate_inode ancestor_inode ning ichida (yoki o'zi) ekanligini tekshiradi */
static int fs_is_descendant(VfsContext *ctx, uint32_t ancestor_inode, uint32_t candidate_inode)
{
    uint32_t curr = candidate_inode;
    for (uint32_t step = 0; step <= ctx->sb.total_inodes; step++) {
        if (curr == ancestor_inode) {
            return 1;
        }
        if (curr == ctx->sb.root_inode) {
            return 0;
        }

        VfsInode in;
        if (fs_read_inode(ctx, curr, &in) != VFS_OK || in.type != VFS_TYPE_DIR) {
            return 0;
        }

        uint32_t parent = 0;
        if (dir_lookup(ctx, &in, "..", &parent, NULL) != VFS_OK) {
            return 0;
        }
        if (parent == curr) {
            return 0;
        }
        curr = parent;
    }
    return 0;
}

/* cwd_inode dan ildizgacha '..' orqali ko'tarilib toza cwd_path ni tiklaydi */
static VfsError fs_rebuild_cwd_path(VfsContext *ctx)
{
    if (ctx->cwd_inode == ctx->sb.root_inode) {
        strcpy(ctx->cwd_path, "/");
        return VFS_OK;
    }

    char segments[64][VFS_MAX_NAME + 1];
    int depth = 0;
    uint32_t curr = ctx->cwd_inode;

    while (curr != ctx->sb.root_inode && depth < 64) {
        VfsInode curr_in;
        VfsError err = fs_read_inode(ctx, curr, &curr_in);
        if (err != VFS_OK) {
            return err;
        }

        uint32_t parent = 0;
        err = dir_lookup(ctx, &curr_in, "..", &parent, NULL);
        if (err != VFS_OK) {
            return err;
        }

        VfsInode parent_in;
        err = fs_read_inode(ctx, parent, &parent_in);
        if (err != VFS_OK) {
            return err;
        }

        int found = 0;
        VfsDirEntry entries[ENTRIES_PER_BLOCK];
        for (uint32_t b = 0; b < parent_in.blocks_used && !found; b++) {
            uint32_t phys = 0;
            err = fs_get_inode_block(ctx, &parent_in, b, &phys);
            if (err != VFS_OK) {
                return err;
            }
            if (phys == 0) {
                continue;
            }
            err = disk_read_block(ctx->fp, phys, entries);
            if (err != VFS_OK) {
                return err;
            }
            for (uint32_t i = 0; i < ENTRIES_PER_BLOCK; i++) {
                if (entries[i].used && entries[i].inode_id == curr &&
                    strcmp(entries[i].name, ".") != 0 &&
                    strcmp(entries[i].name, "..") != 0) {
                    strncpy(segments[depth], entries[i].name, VFS_MAX_NAME);
                    segments[depth][VFS_MAX_NAME] = '\0';
                    depth++;
                    found = 1;
                    break;
                }
            }
        }

        if (!found) {
            break;
        }
        curr = parent;
    }

    ctx->cwd_path[0] = '\0';
    for (int i = depth - 1; i >= 0; i--) {
        if (strlen(ctx->cwd_path) + 1 + strlen(segments[i]) + 1 < sizeof(ctx->cwd_path)) {
            strcat(ctx->cwd_path, "/");
            strcat(ctx->cwd_path, segments[i]);
        }
    }
    if (ctx->cwd_path[0] == '\0') {
        strcpy(ctx->cwd_path, "/");
    }
    return VFS_OK;
}

static const char *fs_basename(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

/* =========================================================================
 * Ommaviy VFS API funksiyalari
 * ========================================================================= */

void vfs_init(VfsContext *ctx)
{
    if (!ctx) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    strcpy(ctx->cwd_path, "/");
}

VfsError vfs_mkfs(const char *image_path, uint32_t total_blocks, const char *volume_name)
{
    if (!image_path || total_blocks < VFS_MIN_BLOCKS || total_blocks > VFS_MAX_BLOCKS) {
        return VFS_ERR_INVALID_ARG;
    }

    FILE *fp = NULL;
    VfsError err = disk_create(image_path, total_blocks, &fp);
    if (err != VFS_OK) {
        return err;
    }

    VfsContext tmp;
    vfs_init(&tmp);
    tmp.fp = fp;

    /* Superblockni sozlash */
    tmp.sb.magic              = VFS_MAGIC;
    tmp.sb.version            = VFS_VERSION;
    tmp.sb.block_size         = VFS_BLOCK_SIZE;
    tmp.sb.total_blocks       = total_blocks;
    tmp.sb.total_inodes       = VFS_MAX_INODES;
    tmp.sb.inode_bitmap_block = VFS_INODE_BITMAP_IDX;
    tmp.sb.block_bitmap_block = VFS_BLOCK_BITMAP_IDX;
    tmp.sb.inode_table_start  = VFS_INODE_TABLE_START;
    tmp.sb.inode_table_blocks = VFS_INODE_TABLE_BLOCKS;
    tmp.sb.data_block_start   = VFS_DATA_START;
    tmp.sb.root_inode         = VFS_ROOT_INODE;
    tmp.sb.free_blocks        = total_blocks - VFS_DATA_START;
    tmp.sb.free_inodes        = VFS_MAX_INODES;
    tmp.sb.created_at         = (int64_t)time(NULL);

    const char *vname = (volume_name && volume_name[0]) ? volume_name : "MiniFS";
    strncpy(tmp.sb.volume_name, vname, sizeof(tmp.sb.volume_name) - 1);

    /* Tizim bloklarini (0..10) band deb belgilash */
    for (uint32_t b = 0; b < VFS_DATA_START; b++) {
        bitmap_set(tmp.block_bitmap, b);
    }

    /* Ildiz katalog (inode 0) va uning ilk ma'lumot blokini yaratish */
    uint32_t root_id = 0;
    err = fs_alloc_inode(&tmp, &root_id);
    if (err != VFS_OK) {
        disk_close(fp);
        return err;
    }

    uint32_t root_blk = 0;
    err = fs_alloc_block(&tmp, &root_blk);
    if (err != VFS_OK) {
        disk_close(fp);
        return err;
    }

    int64_t now = (int64_t)time(NULL);
    VfsInode root;
    memset(&root, 0, sizeof(root));
    root.id          = root_id;
    root.type        = VFS_TYPE_DIR;
    root.size        = (uint32_t)(2 * sizeof(VfsDirEntry));
    root.links       = 2;
    root.created_at  = now;
    root.modified_at = now;
    root.direct[0]   = root_blk;
    root.blocks_used = 1;

    VfsDirEntry entries[ENTRIES_PER_BLOCK];
    memset(entries, 0, sizeof(entries));

    entries[0].inode_id = root_id;
    entries[0].used     = 1;
    entries[0].type     = VFS_TYPE_DIR;
    strcpy(entries[0].name, ".");

    entries[1].inode_id = root_id;
    entries[1].used     = 1;
    entries[1].type     = VFS_TYPE_DIR;
    strcpy(entries[1].name, "..");

    err = disk_write_block(fp, root_blk, entries);
    if (err == VFS_OK) {
        err = fs_write_inode(&tmp, root_id, &root);
    }
    if (err == VFS_OK) {
        err = fs_sync_metadata(&tmp);
    }

    disk_close(fp);
    return err;
}

VfsError vfs_mount(VfsContext *ctx, const char *image_path)
{
    if (!ctx || !image_path) {
        return VFS_ERR_INVALID_ARG;
    }

    vfs_unmount(ctx);

    FILE *fp = NULL;
    VfsError err = disk_open(image_path, &fp);
    if (err != VFS_OK) {
        return err;
    }

    uint8_t sb_buf[VFS_BLOCK_SIZE];
    err = disk_read_block(fp, VFS_SUPERBLOCK_IDX, sb_buf);
    if (err != VFS_OK) {
        disk_close(fp);
        return err;
    }

    VfsSuperblock sb;
    memcpy(&sb, sb_buf, sizeof(VfsSuperblock));
    if (sb.magic != VFS_MAGIC || sb.version != VFS_VERSION ||
        sb.block_size != VFS_BLOCK_SIZE ||
        sb.total_blocks < VFS_MIN_BLOCKS || sb.total_blocks > VFS_MAX_BLOCKS) {
        disk_close(fp);
        return VFS_ERR_BAD_MAGIC;
    }

    err = disk_read_block(fp, sb.inode_bitmap_block, ctx->inode_bitmap);
    if (err != VFS_OK) {
        disk_close(fp);
        return err;
    }
    err = disk_read_block(fp, sb.block_bitmap_block, ctx->block_bitmap);
    if (err != VFS_OK) {
        disk_close(fp);
        return err;
    }

    ctx->fp        = fp;
    ctx->sb        = sb;
    ctx->mounted   = 1;
    ctx->cwd_inode = sb.root_inode;
    strcpy(ctx->cwd_path, "/");
    strncpy(ctx->image_path, image_path, sizeof(ctx->image_path) - 1);
    ctx->image_path[sizeof(ctx->image_path) - 1] = '\0';

    return VFS_OK;
}

void vfs_unmount(VfsContext *ctx)
{
    if (!ctx) {
        return;
    }
    if (ctx->mounted && ctx->fp) {
        (void)fs_sync_metadata(ctx);
        disk_close(ctx->fp);
    }
    vfs_init(ctx);
}

VfsError vfs_mkdir(VfsContext *ctx, const char *path)
{
    uint32_t parent_id = 0;
    char name[VFS_MAX_NAME + 1];
    VfsError err = fs_resolve_parent(ctx, path, &parent_id, name);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode parent;
    err = fs_read_inode(ctx, parent_id, &parent);
    if (err != VFS_OK) {
        return err;
    }

    if (dir_lookup(ctx, &parent, name, NULL, NULL) == VFS_OK) {
        return VFS_ERR_EXISTS;
    }

    uint32_t new_id = 0;
    err = fs_alloc_inode(ctx, &new_id);
    if (err != VFS_OK) {
        return err;
    }

    uint32_t new_blk = 0;
    err = fs_alloc_block(ctx, &new_blk);
    if (err != VFS_OK) {
        fs_free_inode(ctx, new_id);
        (void)fs_sync_metadata(ctx);
        return err;
    }

    int64_t now = (int64_t)time(NULL);
    VfsInode dir_in;
    memset(&dir_in, 0, sizeof(dir_in));
    dir_in.id          = new_id;
    dir_in.type        = VFS_TYPE_DIR;
    dir_in.size        = (uint32_t)(2 * sizeof(VfsDirEntry));
    dir_in.links       = 2;
    dir_in.created_at  = now;
    dir_in.modified_at = now;
    dir_in.direct[0]   = new_blk;
    dir_in.blocks_used = 1;

    VfsDirEntry entries[ENTRIES_PER_BLOCK];
    memset(entries, 0, sizeof(entries));

    entries[0].inode_id = new_id;
    entries[0].used     = 1;
    entries[0].type     = VFS_TYPE_DIR;
    strcpy(entries[0].name, ".");

    entries[1].inode_id = parent_id;
    entries[1].used     = 1;
    entries[1].type     = VFS_TYPE_DIR;
    strcpy(entries[1].name, "..");

    err = disk_write_block(ctx->fp, new_blk, entries);
    if (err != VFS_OK) {
        fs_free_block(ctx, new_blk);
        fs_free_inode(ctx, new_id);
        (void)fs_sync_metadata(ctx);
        return err;
    }

    err = fs_write_inode(ctx, new_id, &dir_in);
    if (err != VFS_OK) {
        fs_free_block(ctx, new_blk);
        fs_free_inode(ctx, new_id);
        (void)fs_sync_metadata(ctx);
        return err;
    }

    err = dir_add_entry(ctx, &parent, name, new_id, VFS_TYPE_DIR);
    if (err != VFS_OK) {
        fs_free_block(ctx, new_blk);
        fs_free_inode(ctx, new_id);
        (void)fs_sync_metadata(ctx);
        return err;
    }

    parent.links++;
    (void)fs_write_inode(ctx, parent_id, &parent);
    return fs_sync_metadata(ctx);
}

VfsError vfs_rmdir(VfsContext *ctx, const char *path)
{
    uint32_t parent_id = 0;
    char name[VFS_MAX_NAME + 1];
    VfsError err = fs_resolve_parent(ctx, path, &parent_id, name);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode parent;
    err = fs_read_inode(ctx, parent_id, &parent);
    if (err != VFS_OK) {
        return err;
    }

    uint32_t target_id = 0;
    err = dir_lookup(ctx, &parent, name, &target_id, NULL);
    if (err != VFS_OK) {
        return err;
    }

    if (target_id == ctx->sb.root_inode || fs_is_descendant(ctx, target_id, ctx->cwd_inode)) {
        return VFS_ERR_INVALID_OP;
    }

    VfsInode target;
    err = fs_read_inode(ctx, target_id, &target);
    if (err != VFS_OK) {
        return err;
    }
    if (target.type != VFS_TYPE_DIR) {
        return VFS_ERR_NOT_DIR;
    }

    int empty = 0;
    err = dir_is_empty(ctx, &target, &empty);
    if (err != VFS_OK) {
        return err;
    }
    if (!empty) {
        return VFS_ERR_NOT_EMPTY;
    }

    err = dir_remove_entry(ctx, &parent, name);
    if (err != VFS_OK) {
        return err;
    }

    if (parent.links > 2) {
        parent.links--;
        (void)fs_write_inode(ctx, parent_id, &parent);
    }

    (void)fs_truncate_inode(ctx, &target);
    fs_free_inode(ctx, target_id);
    return fs_sync_metadata(ctx);
}

VfsError vfs_chdir(VfsContext *ctx, const char *path)
{
    uint32_t target_id = 0;
    VfsError err = fs_resolve_path(ctx, path, &target_id);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode target;
    err = fs_read_inode(ctx, target_id, &target);
    if (err != VFS_OK) {
        return err;
    }
    if (target.type != VFS_TYPE_DIR) {
        return VFS_ERR_NOT_DIR;
    }

    ctx->cwd_inode = target_id;
    return fs_rebuild_cwd_path(ctx);
}

VfsError vfs_touch(VfsContext *ctx, const char *path)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }

    uint32_t existing_id = 0;
    VfsError err = fs_resolve_path(ctx, path, &existing_id);
    if (err == VFS_OK) {
        VfsInode existing;
        err = fs_read_inode(ctx, existing_id, &existing);
        if (err != VFS_OK) {
            return err;
        }
        if (existing.type == VFS_TYPE_DIR) {
            return VFS_ERR_IS_DIR;
        }
        existing.modified_at = (int64_t)time(NULL);
        return fs_write_inode(ctx, existing_id, &existing);
    }

    uint32_t parent_id = 0;
    char name[VFS_MAX_NAME + 1];
    err = fs_resolve_parent(ctx, path, &parent_id, name);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode parent;
    err = fs_read_inode(ctx, parent_id, &parent);
    if (err != VFS_OK) {
        return err;
    }

    uint32_t new_id = 0;
    err = fs_alloc_inode(ctx, &new_id);
    if (err != VFS_OK) {
        return err;
    }

    int64_t now = (int64_t)time(NULL);
    VfsInode file_in;
    memset(&file_in, 0, sizeof(file_in));
    file_in.id          = new_id;
    file_in.type        = VFS_TYPE_FILE;
    file_in.size        = 0;
    file_in.links       = 1;
    file_in.created_at  = now;
    file_in.modified_at = now;
    file_in.blocks_used = 0;

    err = fs_write_inode(ctx, new_id, &file_in);
    if (err != VFS_OK) {
        fs_free_inode(ctx, new_id);
        return err;
    }

    err = dir_add_entry(ctx, &parent, name, new_id, VFS_TYPE_FILE);
    if (err != VFS_OK) {
        fs_free_inode(ctx, new_id);
        (void)fs_sync_metadata(ctx);
        return err;
    }

    return fs_sync_metadata(ctx);
}

VfsError vfs_write_file(VfsContext *ctx, const char *path, const void *data, size_t len, int append)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!path || (!data && len > 0)) {
        return VFS_ERR_INVALID_ARG;
    }

    uint32_t file_id = 0;
    VfsError err = fs_resolve_path(ctx, path, &file_id);
    if (err == VFS_ERR_NOT_FOUND) {
        err = vfs_touch(ctx, path);
        if (err != VFS_OK) {
            return err;
        }
        err = fs_resolve_path(ctx, path, &file_id);
    }
    if (err != VFS_OK) {
        return err;
    }

    VfsInode file_in;
    err = fs_read_inode(ctx, file_id, &file_in);
    if (err != VFS_OK) {
        return err;
    }
    if (file_in.type == VFS_TYPE_DIR) {
        return VFS_ERR_IS_DIR;
    }

    size_t start_offset = append ? (size_t)file_in.size : 0;
    size_t new_size = start_offset + len;
    if (new_size > (size_t)VFS_MAX_FILE_BLOCKS * VFS_BLOCK_SIZE) {
        return VFS_ERR_TOO_LARGE;
    }

    if (!append) {
        err = fs_truncate_inode(ctx, &file_in);
        if (err != VFS_OK) {
            return err;
        }
    }

    const uint8_t *bytes = (const uint8_t *)data;
    size_t written = 0;
    uint8_t blk_buf[VFS_BLOCK_SIZE];

    while (written < len) {
        size_t pos = start_offset + written;
        uint32_t logical_blk = (uint32_t)(pos / VFS_BLOCK_SIZE);
        uint32_t blk_offset  = (uint32_t)(pos % VFS_BLOCK_SIZE);
        uint32_t chunk       = VFS_BLOCK_SIZE - blk_offset;
        if (chunk > len - written) {
            chunk = (uint32_t)(len - written);
        }

        uint32_t phys_blk = 0;
        err = fs_get_inode_block(ctx, &file_in, logical_blk, &phys_blk);
        if (err != VFS_OK) {
            (void)fs_write_inode(ctx, file_id, &file_in);
            (void)fs_sync_metadata(ctx);
            return err;
        }

        if (phys_blk == 0) {
            err = fs_alloc_block(ctx, &phys_blk);
            if (err != VFS_OK) {
                (void)fs_write_inode(ctx, file_id, &file_in);
                (void)fs_sync_metadata(ctx);
                return err;
            }
            err = fs_set_inode_block(ctx, &file_in, logical_blk, phys_blk);
            if (err != VFS_OK) {
                fs_free_block(ctx, phys_blk);
                (void)fs_write_inode(ctx, file_id, &file_in);
                (void)fs_sync_metadata(ctx);
                return err;
            }
            file_in.blocks_used = logical_blk + 1;
            memset(blk_buf, 0, sizeof(blk_buf));
        } else {
            err = disk_read_block(ctx->fp, phys_blk, blk_buf);
            if (err != VFS_OK) {
                return err;
            }
        }

        memcpy(blk_buf + blk_offset, bytes + written, chunk);
        err = disk_write_block(ctx->fp, phys_blk, blk_buf);
        if (err != VFS_OK) {
            return err;
        }

        written += chunk;
    }

    file_in.size = (uint32_t)new_size;
    file_in.blocks_used = (new_size == 0)
        ? 0
        : (uint32_t)((new_size + VFS_BLOCK_SIZE - 1) / VFS_BLOCK_SIZE);
    file_in.modified_at = (int64_t)time(NULL);

    err = fs_write_inode(ctx, file_id, &file_in);
    if (err != VFS_OK) {
        return err;
    }
    return fs_sync_metadata(ctx);
}

VfsError vfs_read_file(VfsContext *ctx, const char *path, uint8_t **out_data, size_t *out_len)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!path || !out_data || !out_len) {
        return VFS_ERR_INVALID_ARG;
    }

    uint32_t file_id = 0;
    VfsError err = fs_resolve_path(ctx, path, &file_id);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode file_in;
    err = fs_read_inode(ctx, file_id, &file_in);
    if (err != VFS_OK) {
        return err;
    }
    if (file_in.type == VFS_TYPE_DIR) {
        return VFS_ERR_IS_DIR;
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)file_in.size + 1);
    if (!buf) {
        return VFS_ERR_MEMORY;
    }

    size_t read_total = 0;
    uint8_t blk_buf[VFS_BLOCK_SIZE];

    while (read_total < file_in.size) {
        uint32_t logical_blk = (uint32_t)(read_total / VFS_BLOCK_SIZE);
        size_t remain = (size_t)file_in.size - read_total;
        size_t chunk  = (remain > VFS_BLOCK_SIZE) ? VFS_BLOCK_SIZE : remain;

        uint32_t phys_blk = 0;
        err = fs_get_inode_block(ctx, &file_in, logical_blk, &phys_blk);
        if (err != VFS_OK) {
            free(buf);
            return err;
        }

        if (phys_blk == 0) {
            memset(buf + read_total, 0, chunk);
        } else {
            err = disk_read_block(ctx->fp, phys_blk, blk_buf);
            if (err != VFS_OK) {
                free(buf);
                return err;
            }
            memcpy(buf + read_total, blk_buf, chunk);
        }
        read_total += chunk;
    }

    buf[file_in.size] = '\0';
    *out_data = buf;
    *out_len  = file_in.size;
    return VFS_OK;
}

VfsError vfs_rm(VfsContext *ctx, const char *path)
{
    uint32_t parent_id = 0;
    char name[VFS_MAX_NAME + 1];
    VfsError err = fs_resolve_parent(ctx, path, &parent_id, name);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode parent;
    err = fs_read_inode(ctx, parent_id, &parent);
    if (err != VFS_OK) {
        return err;
    }

    uint32_t target_id = 0;
    err = dir_lookup(ctx, &parent, name, &target_id, NULL);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode target;
    err = fs_read_inode(ctx, target_id, &target);
    if (err != VFS_OK) {
        return err;
    }
    if (target.type == VFS_TYPE_DIR) {
        return VFS_ERR_IS_DIR;
    }

    err = dir_remove_entry(ctx, &parent, name);
    if (err != VFS_OK) {
        return err;
    }

    (void)fs_truncate_inode(ctx, &target);
    fs_free_inode(ctx, target_id);
    return fs_sync_metadata(ctx);
}

VfsError vfs_cp(VfsContext *ctx, const char *src_path, const char *dst_path)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!src_path || !dst_path) {
        return VFS_ERR_INVALID_ARG;
    }

    uint32_t src_id = 0;
    VfsError err = fs_resolve_path(ctx, src_path, &src_id);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode src_in;
    err = fs_read_inode(ctx, src_id, &src_in);
    if (err != VFS_OK) {
        return err;
    }
    if (src_in.type == VFS_TYPE_DIR) {
        return VFS_ERR_IS_DIR;
    }

    /* Agar manzil mavjud katalog bo'lsa, manba fayl nomi saqlanib o'sha papka ichiga nusxalanadi */
    char final_dst[VFS_MAX_PATH];
    uint32_t dst_id = 0;
    if (fs_resolve_path(ctx, dst_path, &dst_id) == VFS_OK) {
        VfsInode dst_in;
        if (fs_read_inode(ctx, dst_id, &dst_in) == VFS_OK && dst_in.type == VFS_TYPE_DIR) {
            const char *base = fs_basename(src_path);
            int n = snprintf(final_dst, sizeof(final_dst), "%s/%s", dst_path, base);
            if (n < 0 || (size_t)n >= sizeof(final_dst)) {
                return VFS_ERR_NAME_TOO_LONG;
            }
        } else {
            strncpy(final_dst, dst_path, sizeof(final_dst) - 1);
            final_dst[sizeof(final_dst) - 1] = '\0';
        }
    } else {
        strncpy(final_dst, dst_path, sizeof(final_dst) - 1);
        final_dst[sizeof(final_dst) - 1] = '\0';
    }

    uint8_t *data = NULL;
    size_t len = 0;
    err = vfs_read_file(ctx, src_path, &data, &len);
    if (err != VFS_OK) {
        return err;
    }

    err = vfs_write_file(ctx, final_dst, data, len, 0);
    free(data);
    return err;
}

VfsError vfs_mv(VfsContext *ctx, const char *src_path, const char *dst_path)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!src_path || !dst_path) {
        return VFS_ERR_INVALID_ARG;
    }

    uint32_t src_parent_id = 0;
    char src_name[VFS_MAX_NAME + 1];
    VfsError err = fs_resolve_parent(ctx, src_path, &src_parent_id, src_name);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode src_parent;
    err = fs_read_inode(ctx, src_parent_id, &src_parent);
    if (err != VFS_OK) {
        return err;
    }

    uint32_t src_id = 0;
    err = dir_lookup(ctx, &src_parent, src_name, &src_id, NULL);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode src_in;
    err = fs_read_inode(ctx, src_id, &src_in);
    if (err != VFS_OK) {
        return err;
    }

    /* Manzil yo'lini aniqlash (mavjud katalog ichiga yoki yangi nom bilan) */
    uint32_t dst_parent_id = 0;
    char dst_name[VFS_MAX_NAME + 1];

    uint32_t existing_dst_id = 0;
    if (fs_resolve_path(ctx, dst_path, &existing_dst_id) == VFS_OK) {
        if (existing_dst_id == src_id) {
            return VFS_OK;
        }
        VfsInode existing_dst;
        err = fs_read_inode(ctx, existing_dst_id, &existing_dst);
        if (err != VFS_OK) {
            return err;
        }
        if (existing_dst.type == VFS_TYPE_DIR) {
            dst_parent_id = existing_dst_id;
            strcpy(dst_name, src_name);
        } else {
            return VFS_ERR_EXISTS;
        }
    } else {
        err = fs_resolve_parent(ctx, dst_path, &dst_parent_id, dst_name);
        if (err != VFS_OK) {
            return err;
        }
    }

    /* Katalogni o'zining ichiga ko'chirishni bloklash */
    if (src_in.type == VFS_TYPE_DIR && fs_is_descendant(ctx, src_id, dst_parent_id)) {
        return VFS_ERR_INVALID_OP;
    }

    VfsInode dst_parent;
    err = fs_read_inode(ctx, dst_parent_id, &dst_parent);
    if (err != VFS_OK) {
        return err;
    }

    if (dir_lookup(ctx, &dst_parent, dst_name, NULL, NULL) == VFS_OK) {
        return VFS_ERR_EXISTS;
    }

    err = dir_add_entry(ctx, &dst_parent, dst_name, src_id, (uint8_t)src_in.type);
    if (err != VFS_OK) {
        return err;
    }

    /* Agar manba va manzil bitta papkada bo'lsa, yangi yozuv qo'shilgandan keyin qayta o'qiymiz */
    if (src_parent_id == dst_parent_id) {
        err = fs_read_inode(ctx, src_parent_id, &src_parent);
        if (err != VFS_OK) {
            return err;
        }
    }

    err = dir_remove_entry(ctx, &src_parent, src_name);
    if (err != VFS_OK) {
        return err;
    }

    if (src_in.type == VFS_TYPE_DIR && src_parent_id != dst_parent_id) {
        (void)dir_update_dotdot(ctx, &src_in, dst_parent_id);

        if (fs_read_inode(ctx, src_parent_id, &src_parent) == VFS_OK && src_parent.links > 2) {
            src_parent.links--;
            (void)fs_write_inode(ctx, src_parent_id, &src_parent);
        }
        if (fs_read_inode(ctx, dst_parent_id, &dst_parent) == VFS_OK) {
            dst_parent.links++;
            (void)fs_write_inode(ctx, dst_parent_id, &dst_parent);
        }
    }

    src_in.modified_at = (int64_t)time(NULL);
    (void)fs_write_inode(ctx, src_id, &src_in);
    (void)fs_rebuild_cwd_path(ctx);
    return fs_sync_metadata(ctx);
}

VfsError vfs_stat(VfsContext *ctx, const char *path, VfsInode *out_inode)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!path || !out_inode) {
        return VFS_ERR_INVALID_ARG;
    }

    uint32_t id = 0;
    VfsError err = fs_resolve_path(ctx, path, &id);
    if (err != VFS_OK) {
        return err;
    }
    return fs_read_inode(ctx, id, out_inode);
}

VfsError vfs_resolve(VfsContext *ctx, const char *path, uint32_t *out_inode)
{
    return fs_resolve_path(ctx, path, out_inode);
}

VfsError vfs_read_inode_by_id(VfsContext *ctx, uint32_t inode_id, VfsInode *out_inode)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    return fs_read_inode(ctx, inode_id, out_inode);
}

VfsError vfs_list_dir(VfsContext *ctx, const char *path, VfsDirItem **out_items, size_t *out_count)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!out_items || !out_count) {
        return VFS_ERR_INVALID_ARG;
    }

    const char *target_path = (path && path[0]) ? path : ".";
    uint32_t dir_id = 0;
    VfsError err = fs_resolve_path(ctx, target_path, &dir_id);
    if (err != VFS_OK) {
        return err;
    }

    VfsInode dir;
    err = fs_read_inode(ctx, dir_id, &dir);
    if (err != VFS_OK) {
        return err;
    }
    if (dir.type != VFS_TYPE_DIR) {
        return VFS_ERR_NOT_DIR;
    }

    size_t cap = (size_t)dir.blocks_used * ENTRIES_PER_BLOCK;
    VfsDirItem *items = (cap > 0) ? (VfsDirItem *)calloc(cap, sizeof(VfsDirItem)) : NULL;
    if (cap > 0 && !items) {
        return VFS_ERR_MEMORY;
    }

    size_t count = 0;
    VfsDirEntry entries[ENTRIES_PER_BLOCK];

    for (uint32_t b = 0; b < dir.blocks_used; b++) {
        uint32_t phys = 0;
        err = fs_get_inode_block(ctx, &dir, b, &phys);
        if (err != VFS_OK) {
            free(items);
            return err;
        }
        if (phys == 0) {
            continue;
        }

        err = disk_read_block(ctx->fp, phys, entries);
        if (err != VFS_OK) {
            free(items);
            return err;
        }

        for (uint32_t i = 0; i < ENTRIES_PER_BLOCK; i++) {
            if (!entries[i].used) {
                continue;
            }
            VfsInode child;
            if (fs_read_inode(ctx, entries[i].inode_id, &child) != VFS_OK) {
                continue;
            }
            items[count].inode_id    = child.id;
            items[count].type        = child.type;
            items[count].size        = child.size;
            items[count].blocks_used = child.blocks_used;
            items[count].modified_at = child.modified_at;
            strncpy(items[count].name, entries[i].name, VFS_MAX_NAME);
            items[count].name[VFS_MAX_NAME] = '\0';
            count++;
        }
    }

    *out_items = items;
    *out_count = count;
    return VFS_OK;
}

VfsError vfs_get_stats(VfsContext *ctx, VfsStats *out_stats)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!out_stats) {
        return VFS_ERR_INVALID_ARG;
    }

    memset(out_stats, 0, sizeof(*out_stats));

    uint32_t used_blocks = bitmap_count_used(ctx->block_bitmap, 0, ctx->sb.total_blocks);
    uint32_t used_inodes = bitmap_count_used(ctx->inode_bitmap, 0, ctx->sb.total_inodes);

    out_stats->total_blocks      = ctx->sb.total_blocks;
    out_stats->used_blocks       = used_blocks;
    out_stats->free_blocks       = ctx->sb.total_blocks - used_blocks;
    out_stats->data_blocks_total = ctx->sb.total_blocks - ctx->sb.data_block_start;
    out_stats->data_blocks_used  = bitmap_count_used(ctx->block_bitmap,
                                                     ctx->sb.data_block_start,
                                                     ctx->sb.total_blocks);
    out_stats->total_inodes      = ctx->sb.total_inodes;
    out_stats->used_inodes       = used_inodes;
    out_stats->free_inodes       = ctx->sb.total_inodes - used_inodes;

    /* Ichki fragmentatsiya (Internal Fragmentation) ko'rsatkichlari */
    for (uint32_t id = 0; id < ctx->sb.total_inodes; id++) {
        if (!bitmap_get(ctx->inode_bitmap, id)) {
            continue;
        }
        VfsInode in;
        if (fs_read_inode(ctx, id, &in) == VFS_OK && in.type == VFS_TYPE_FILE) {
            out_stats->actual_file_bytes    += (uint64_t)in.size;
            out_stats->allocated_file_bytes += (uint64_t)in.blocks_used * VFS_BLOCK_SIZE;
        }
    }

    /* Tashqi bo'laklanish (Free Extents): bo'sh bloklar nechta uzluksiz oraliqqa bo'lingan */
    int in_free_run = 0;
    for (uint32_t b = ctx->sb.data_block_start; b < ctx->sb.total_blocks; b++) {
        int used = bitmap_get(ctx->block_bitmap, b);
        if (!used && !in_free_run) {
            out_stats->free_extents++;
            in_free_run = 1;
        } else if (used) {
            in_free_run = 0;
        }
    }

    return VFS_OK;
}

VfsError vfs_import(VfsContext *ctx, const char *host_path, const char *vfs_path)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!host_path || !vfs_path) {
        return VFS_ERR_INVALID_ARG;
    }

    FILE *hf = fopen(host_path, "rb");
    if (!hf) {
        return VFS_ERR_IO;
    }

    if (fseek(hf, 0, SEEK_END) != 0) {
        fclose(hf);
        return VFS_ERR_IO;
    }
    long fsize = ftell(hf);
    if (fsize < 0) {
        fclose(hf);
        return VFS_ERR_IO;
    }
    if ((uint64_t)fsize > (uint64_t)VFS_MAX_FILE_BLOCKS * VFS_BLOCK_SIZE) {
        fclose(hf);
        return VFS_ERR_TOO_LARGE;
    }
    rewind(hf);

    uint8_t *buf = (fsize > 0) ? (uint8_t *)malloc((size_t)fsize) : NULL;
    if (fsize > 0 && !buf) {
        fclose(hf);
        return VFS_ERR_MEMORY;
    }

    if (fsize > 0 && fread(buf, 1, (size_t)fsize, hf) != (size_t)fsize) {
        free(buf);
        fclose(hf);
        return VFS_ERR_IO;
    }
    fclose(hf);

    VfsError err = vfs_write_file(ctx, vfs_path, buf, (size_t)fsize, 0);
    free(buf);
    return err;
}

VfsError vfs_export(VfsContext *ctx, const char *vfs_path, const char *host_path)
{
    if (!ctx || !ctx->mounted) {
        return VFS_ERR_NOT_MOUNTED;
    }
    if (!vfs_path || !host_path) {
        return VFS_ERR_INVALID_ARG;
    }

    uint8_t *buf = NULL;
    size_t len = 0;
    VfsError err = vfs_read_file(ctx, vfs_path, &buf, &len);
    if (err != VFS_OK) {
        return err;
    }

    FILE *hf = fopen(host_path, "wb");
    if (!hf) {
        free(buf);
        return VFS_ERR_IO;
    }

    if (len > 0 && fwrite(buf, 1, len, hf) != len) {
        fclose(hf);
        free(buf);
        return VFS_ERR_IO;
    }

    fclose(hf);
    free(buf);
    return VFS_OK;
}
