#include "vfs.h"

#include <string.h>

/* Yangi virtual disk faylini yaratish va barcha bloklarni nol bilan to'ldirish */
VfsError disk_create(const char *path, uint32_t total_blocks, FILE **out_fp)
{
    if (!path || !out_fp || total_blocks < VFS_MIN_BLOCKS || total_blocks > VFS_MAX_BLOCKS) {
        return VFS_ERR_INVALID_ARG;
    }

    FILE *fp = fopen(path, "wb+");
    if (!fp) {
        return VFS_ERR_IO;
    }

    uint8_t zero_block[VFS_BLOCK_SIZE];
    memset(zero_block, 0, sizeof(zero_block));

    for (uint32_t i = 0; i < total_blocks; i++) {
        if (fwrite(zero_block, 1, VFS_BLOCK_SIZE, fp) != VFS_BLOCK_SIZE) {
            fclose(fp);
            return VFS_ERR_IO;
        }
    }

    if (fflush(fp) != 0) {
        fclose(fp);
        return VFS_ERR_IO;
    }

    *out_fp = fp;
    return VFS_OK;
}

/* Mavjud virtual disk faylini o'qish/yozish rejimida ochish */
VfsError disk_open(const char *path, FILE **out_fp)
{
    if (!path || !out_fp) {
        return VFS_ERR_INVALID_ARG;
    }

    FILE *fp = fopen(path, "rb+");
    if (!fp) {
        return VFS_ERR_IO;
    }

    *out_fp = fp;
    return VFS_OK;
}

/* Disk faylini buferni yozgan holda xavfsiz yopish */
void disk_close(FILE *fp)
{
    if (fp) {
        fflush(fp);
        fclose(fp);
    }
}

/* Ko'rsatilgan blok indeksidan 4096 bayt o'qish */
VfsError disk_read_block(FILE *fp, uint32_t block_idx, void *buf)
{
    if (!fp || !buf) {
        return VFS_ERR_INVALID_ARG;
    }

    long offset = (long)block_idx * (long)VFS_BLOCK_SIZE;
    if (fseek(fp, offset, SEEK_SET) != 0) {
        return VFS_ERR_IO;
    }

    if (fread(buf, 1, VFS_BLOCK_SIZE, fp) != VFS_BLOCK_SIZE) {
        return VFS_ERR_IO;
    }

    return VFS_OK;
}

/* Ko'rsatilgan blok indeksiga 4096 bayt yozish */
VfsError disk_write_block(FILE *fp, uint32_t block_idx, const void *buf)
{
    if (!fp || !buf) {
        return VFS_ERR_INVALID_ARG;
    }

    long offset = (long)block_idx * (long)VFS_BLOCK_SIZE;
    if (fseek(fp, offset, SEEK_SET) != 0) {
        return VFS_ERR_IO;
    }

    if (fwrite(buf, 1, VFS_BLOCK_SIZE, fp) != VFS_BLOCK_SIZE) {
        return VFS_ERR_IO;
    }

    /* C standarti bo'yicha rb+/wb+ oqimlarida read/write almashganda flush shart */
    if (fflush(fp) != 0) {
        return VFS_ERR_IO;
    }

    return VFS_OK;
}
