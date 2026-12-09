#ifndef VFS_H
#define VFS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* =========================================================================
 * MiniFS (Virtual File System) — Disk va Inode Arxitekturasi Konstantalari
 * ========================================================================= */

#define VFS_MAGIC             0x4D494E49U /* "MINI" imzosi */
#define VFS_VERSION           1U

#define VFS_BLOCK_SIZE        4096U       /* Har bir blok o'lchami: 4 KB */
#define VFS_MIN_BLOCKS        32U         /* Minimal disk hajmi: 128 KB */
#define VFS_MAX_BLOCKS        32768U      /* Maksimal disk hajmi: 128 MB (1 blok bitmap = 32768 bit) */
#define VFS_DEFAULT_BLOCKS    256U        /* Standart disk hajmi: 1 MB */

#define VFS_MAX_INODES        256U        /* Maksimal inode'lar soni (8 blok * 32 inode) */
#define VFS_DIRECT_BLOCKS     12U         /* To'g'ridan-to'g'ri blok ko'rsatkichlari */
#define VFS_PTRS_PER_BLOCK    (VFS_BLOCK_SIZE / (uint32_t)sizeof(uint32_t)) /* 1024 */
#define VFS_MAX_FILE_BLOCKS   (VFS_DIRECT_BLOCKS + VFS_PTRS_PER_BLOCK)      /* 1036 (~4.04 MB) */

#define VFS_SUPERBLOCK_IDX    0U
#define VFS_INODE_BITMAP_IDX  1U
#define VFS_BLOCK_BITMAP_IDX  2U
#define VFS_INODE_TABLE_START 3U
#define VFS_INODE_TABLE_BLOCKS 8U
#define VFS_DATA_START        11U
#define VFS_ROOT_INODE        0U

#define VFS_MAX_NAME          55U         /* Fayl/katalog nomi uchun maksimal uzunlik */
#define VFS_MAX_PATH          512U

/* Inode turlari */
typedef enum {
    VFS_TYPE_FREE = 0,
    VFS_TYPE_FILE = 1,
    VFS_TYPE_DIR  = 2
} VfsFileType;

/* Xatolik kodlari */
typedef enum {
    VFS_OK = 0,
    VFS_ERR_INVALID_ARG,
    VFS_ERR_IO,
    VFS_ERR_NOT_MOUNTED,
    VFS_ERR_BAD_MAGIC,
    VFS_ERR_NOT_FOUND,
    VFS_ERR_EXISTS,
    VFS_ERR_NO_SPACE,
    VFS_ERR_NO_INODES,
    VFS_ERR_NOT_DIR,
    VFS_ERR_IS_DIR,
    VFS_ERR_NOT_EMPTY,
    VFS_ERR_NAME_TOO_LONG,
    VFS_ERR_TOO_LARGE,
    VFS_ERR_INVALID_OP,
    VFS_ERR_MEMORY
} VfsError;

/* =========================================================================
 * Diskda saqlanadigan asosiy strukturalar (On-Disk Structures)
 * ========================================================================= */

/* Superblock (Block 0): Fayl tizimining umumiy metama'lumotlari */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t block_size;
    uint32_t total_blocks;
    uint32_t total_inodes;
    uint32_t free_blocks;
    uint32_t free_inodes;
    uint32_t inode_bitmap_block;
    uint32_t block_bitmap_block;
    uint32_t inode_table_start;
    uint32_t inode_table_blocks;
    uint32_t data_block_start;
    uint32_t root_inode;
    int64_t  created_at;
    char     volume_name[32];
} VfsSuperblock;

/* Inode (128 bayt): Har bir fayl va katalog haqidagi metama'lumot */
typedef struct {
    uint32_t id;
    uint32_t type;
    uint32_t size;
    uint32_t links;
    int64_t  created_at;
    int64_t  modified_at;
    uint32_t direct[VFS_DIRECT_BLOCKS];
    uint32_t indirect;
    uint32_t blocks_used;
    uint8_t  reserved[40];
} VfsInode;

/* Katalog yozuvi (64 bayt): Nom -> Inode ID bog'lanishi */
typedef struct {
    uint32_t inode_id;
    uint8_t  used;
    uint8_t  type;
    uint8_t  reserved[2];
    char     name[56];
} VfsDirEntry;

_Static_assert(sizeof(VfsSuperblock) <= VFS_BLOCK_SIZE, "VfsSuperblock 1 blokdan katta bo'lmasligi kerak");
_Static_assert(sizeof(VfsInode) == 128, "VfsInode aniq 128 bayt bo'lishi kerak");
_Static_assert(sizeof(VfsDirEntry) == 64, "VfsDirEntry aniq 64 bayt bo'lishi kerak");

/* Katalog ro'yxatini qaytarish uchun yordamchi struktura */
typedef struct {
    uint32_t inode_id;
    uint32_t type;
    uint32_t size;
    uint32_t blocks_used;
    int64_t  modified_at;
    char     name[56];
} VfsDirItem;

/* Disk va fragmentatsiya statistikasi */
typedef struct {
    uint32_t total_blocks;
    uint32_t used_blocks;
    uint32_t free_blocks;
    uint32_t data_blocks_total;
    uint32_t data_blocks_used;
    uint32_t total_inodes;
    uint32_t used_inodes;
    uint32_t free_inodes;
    uint64_t allocated_file_bytes; /* Fayllar egallagan bloklar hajmi (blok * 4096) */
    uint64_t actual_file_bytes;    /* Fayllarning haqiqiy foydali baytlari */
    uint32_t free_extents;         /* Bo'sh bloklarning uzluksiz bo'laklari soni */
} VfsStats;

/* Ishchi kontekst: ulangan virtual disk holati */
typedef struct {
    FILE          *fp;
    int            mounted;
    char           image_path[256];
    VfsSuperblock  sb;
    uint8_t        inode_bitmap[VFS_BLOCK_SIZE];
    uint8_t        block_bitmap[VFS_BLOCK_SIZE];
    uint32_t       cwd_inode;
    char           cwd_path[VFS_MAX_PATH];
} VfsContext;

/* =========================================================================
 * Past darajali Disk I/O funksiyalari (src/disk.c)
 * ========================================================================= */
VfsError disk_create(const char *path, uint32_t total_blocks, FILE **out_fp);
VfsError disk_open(const char *path, FILE **out_fp);
void     disk_close(FILE *fp);
VfsError disk_read_block(FILE *fp, uint32_t block_idx, void *buf);
VfsError disk_write_block(FILE *fp, uint32_t block_idx, const void *buf);

/* =========================================================================
 * Bitmap boshqaruvi funksiyalari (src/bitmap.c)
 * ========================================================================= */
int      bitmap_get(const uint8_t *bm, uint32_t bit_idx);
void     bitmap_set(uint8_t *bm, uint32_t bit_idx);
void     bitmap_clear(uint8_t *bm, uint32_t bit_idx);
int32_t  bitmap_find_free(const uint8_t *bm, uint32_t start_bit, uint32_t total_bits);
uint32_t bitmap_count_used(const uint8_t *bm, uint32_t start_bit, uint32_t total_bits);

/* =========================================================================
 * Yuqori darajali VFS API (src/fs.c)
 * ========================================================================= */
const char *vfs_strerror(VfsError err);

void     vfs_init(VfsContext *ctx);
VfsError vfs_mkfs(const char *image_path, uint32_t total_blocks, const char *volume_name);
VfsError vfs_mount(VfsContext *ctx, const char *image_path);
void     vfs_unmount(VfsContext *ctx);

VfsError vfs_mkdir(VfsContext *ctx, const char *path);
VfsError vfs_rmdir(VfsContext *ctx, const char *path);
VfsError vfs_chdir(VfsContext *ctx, const char *path);

VfsError vfs_touch(VfsContext *ctx, const char *path);
VfsError vfs_write_file(VfsContext *ctx, const char *path, const void *data, size_t len, int append);
VfsError vfs_read_file(VfsContext *ctx, const char *path, uint8_t **out_data, size_t *out_len);
VfsError vfs_rm(VfsContext *ctx, const char *path);

VfsError vfs_cp(VfsContext *ctx, const char *src_path, const char *dst_path);
VfsError vfs_mv(VfsContext *ctx, const char *src_path, const char *dst_path);

VfsError vfs_stat(VfsContext *ctx, const char *path, VfsInode *out_inode);
VfsError vfs_list_dir(VfsContext *ctx, const char *path, VfsDirItem **out_items, size_t *out_count);
VfsError vfs_get_stats(VfsContext *ctx, VfsStats *out_stats);
VfsError vfs_resolve(VfsContext *ctx, const char *path, uint32_t *out_inode);
VfsError vfs_read_inode_by_id(VfsContext *ctx, uint32_t inode_id, VfsInode *out_inode);

VfsError vfs_import(VfsContext *ctx, const char *host_path, const char *vfs_path);
VfsError vfs_export(VfsContext *ctx, const char *vfs_path, const char *host_path);

/* =========================================================================
 * Interaktiv Shell (src/shell.c)
 * ========================================================================= */
int vfs_shell_run(VfsContext *ctx);

#endif /* VFS_H */
