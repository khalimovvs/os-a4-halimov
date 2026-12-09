#include "vfs.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_IMG "test_minifs_disk.img"
#define TINY_IMG "test_minifs_tiny.img"
#define BAD_IMG  "test_minifs_bad.img"
#define HOST_IN  "test_host_in.bin"
#define HOST_OUT "test_host_out.bin"

static int tests_passed = 0;

#define RUN_TEST(fn)                                                \
    do {                                                            \
        printf("[RUN ] %s\n", #fn);                                 \
        fn();                                                       \
        tests_passed++;                                             \
        printf("[PASS] %s\n", #fn);                                 \
    } while (0)

static void cleanup_files(void)
{
    remove(TEST_IMG);
    remove(TINY_IMG);
    remove(BAD_IMG);
    remove(HOST_IN);
    remove(HOST_OUT);
}

/* 1. Formatlash, ulash va diskda saqlanib qolish (persistence) testi */
static void test_mkfs_mount_persistence(void)
{
    cleanup_files();
    assert(vfs_mkfs(TEST_IMG, 256, "TestVol") == VFS_OK);

    VfsContext ctx;
    vfs_init(&ctx);
    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);
    assert(ctx.mounted == 1);
    assert(ctx.sb.magic == VFS_MAGIC);
    assert(ctx.sb.total_blocks == 256);
    assert(ctx.sb.free_blocks == 256 - VFS_DATA_START - 1); /* root dir 1 blok oladi */
    assert(ctx.sb.free_inodes == VFS_MAX_INODES - 1);       /* root inode = 0 */

    vfs_unmount(&ctx);
    assert(ctx.mounted == 0);

    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);
    assert(strcmp(ctx.sb.volume_name, "TestVol") == 0);
    vfs_unmount(&ctx);
}

/* 2. Kataloglar yaratish, cd, .. va rmdir testi */
static void test_directories_and_navigation(void)
{
    assert(vfs_mkfs(TEST_IMG, 256, "DirTest") == VFS_OK);

    VfsContext ctx;
    vfs_init(&ctx);
    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);

    assert(vfs_mkdir(&ctx, "/a") == VFS_OK);
    assert(vfs_mkdir(&ctx, "/a/b") == VFS_OK);
    assert(vfs_mkdir(&ctx, "/a/b/c") == VFS_OK);
    assert(vfs_mkdir(&ctx, "/a/b") == VFS_ERR_EXISTS);

    assert(vfs_chdir(&ctx, "/a/b/c") == VFS_OK);
    assert(strcmp(ctx.cwd_path, "/a/b/c") == 0);

    assert(vfs_chdir(&ctx, "../..") == VFS_OK);
    assert(strcmp(ctx.cwd_path, "/a") == 0);

    /* Bo'sh bo'lmagan katalogni o'chirib bo'lmaydi */
    assert(vfs_rmdir(&ctx, "/a/b") == VFS_ERR_NOT_EMPTY);
    /* Ildiz va joriy katalogni o'chirib bo'lmaydi */
    assert(vfs_rmdir(&ctx, "/") == VFS_ERR_INVALID_OP);
    assert(vfs_rmdir(&ctx, "/a") == VFS_ERR_INVALID_OP);

    assert(vfs_rmdir(&ctx, "/a/b/c") == VFS_OK);
    assert(vfs_rmdir(&ctx, "/a/b") == VFS_OK);
    assert(vfs_chdir(&ctx, "/") == VFS_OK);
    assert(vfs_rmdir(&ctx, "/a") == VFS_OK);

    vfs_unmount(&ctx);
}

/* 3. Fayl yozish, qo'shish (append), blok chegarasidan oshish va remount testi */
static void test_file_write_append_remount(void)
{
    assert(vfs_mkfs(TEST_IMG, 256, "FileTest") == VFS_OK);

    VfsContext ctx;
    vfs_init(&ctx);
    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);

    assert(vfs_touch(&ctx, "/hello.txt") == VFS_OK);

    /* 4096 bayt chegarasidan oshadigan yozuv + append */
    size_t part1_len = 3500;
    size_t part2_len = 1500;
    char *part1 = (char *)malloc(part1_len);
    char *part2 = (char *)malloc(part2_len);
    assert(part1 && part2);
    memset(part1, 'X', part1_len);
    memset(part2, 'Y', part2_len);

    assert(vfs_write_file(&ctx, "/hello.txt", part1, part1_len, 0) == VFS_OK);
    assert(vfs_write_file(&ctx, "/hello.txt", part2, part2_len, 1) == VFS_OK);

    vfs_unmount(&ctx);
    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);

    uint8_t *out = NULL;
    size_t out_len = 0;
    assert(vfs_read_file(&ctx, "/hello.txt", &out, &out_len) == VFS_OK);
    assert(out_len == part1_len + part2_len);
    assert(memcmp(out, part1, part1_len) == 0);
    assert(memcmp(out + part1_len, part2, part2_len) == 0);

    VfsInode st;
    assert(vfs_stat(&ctx, "/hello.txt", &st) == VFS_OK);
    assert(st.blocks_used == 2);

    free(out);
    free(part1);
    free(part2);
    vfs_unmount(&ctx);
}

/* 4. Katta fayl (12 direct + indirect bloklar) va o'chirgandan keyin blok sizib chiqmasligi testi */
static void test_indirect_blocks_and_leak_free(void)
{
    assert(vfs_mkfs(TEST_IMG, 256, "IndirectTest") == VFS_OK);

    VfsContext ctx;
    vfs_init(&ctx);
    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);

    VfsStats before;
    assert(vfs_get_stats(&ctx, &before) == VFS_OK);

    /* 20 ta blok (~80 KB) = 12 direct + 8 indirect + 1 indirect pointer block = 21 blok */
    size_t big_len = 20 * VFS_BLOCK_SIZE + 123;
    uint8_t *big_data = (uint8_t *)malloc(big_len);
    assert(big_data != NULL);
    for (size_t i = 0; i < big_len; i++) {
        big_data[i] = (uint8_t)((i * 37U + 13U) & 0xFFU);
    }

    assert(vfs_write_file(&ctx, "/big.bin", big_data, big_len, 0) == VFS_OK);

    VfsInode st;
    assert(vfs_stat(&ctx, "/big.bin", &st) == VFS_OK);
    assert(st.indirect != 0);
    assert(st.blocks_used == 21);

    uint8_t *read_back = NULL;
    size_t read_len = 0;
    assert(vfs_read_file(&ctx, "/big.bin", &read_back, &read_len) == VFS_OK);
    assert(read_len == big_len);
    assert(memcmp(read_back, big_data, big_len) == 0);
    free(read_back);
    free(big_data);

    assert(vfs_rm(&ctx, "/big.bin") == VFS_OK);

    VfsStats after;
    assert(vfs_get_stats(&ctx, &after) == VFS_OK);
    assert(after.free_blocks == before.free_blocks);
    assert(after.free_inodes == before.free_inodes);

    vfs_unmount(&ctx);
}

/* 5. cp, mv va bo'shatilgan blok/inode qayta ishlatilishi testi */
static void test_cp_mv_and_reuse(void)
{
    assert(vfs_mkfs(TEST_IMG, 128, "CpMvTest") == VFS_OK);

    VfsContext ctx;
    vfs_init(&ctx);
    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);

    assert(vfs_mkdir(&ctx, "/src") == VFS_OK);
    assert(vfs_mkdir(&ctx, "/dst") == VFS_OK);
    assert(vfs_mkdir(&ctx, "/src/sub") == VFS_OK);

    const char *msg = "Nusxalash va ko'chirish testi";
    assert(vfs_write_file(&ctx, "/src/a.txt", msg, strlen(msg), 0) == VFS_OK);

    /* Mavjud katalogga nusxalash */
    assert(vfs_cp(&ctx, "/src/a.txt", "/dst") == VFS_OK);
    uint8_t *buf = NULL;
    size_t len = 0;
    assert(vfs_read_file(&ctx, "/dst/a.txt", &buf, &len) == VFS_OK);
    assert(len == strlen(msg) && memcmp(buf, msg, len) == 0);
    free(buf);

    /* Qayta nomlash va ko'chirish */
    assert(vfs_mv(&ctx, "/dst/a.txt", "/dst/renamed.txt") == VFS_OK);
    assert(vfs_stat(&ctx, "/dst/a.txt", &(VfsInode){0}) == VFS_ERR_NOT_FOUND);

    /* Katalogni o'z ichiga ko'chirish taqiqlangan */
    assert(vfs_mv(&ctx, "/src", "/src/sub") == VFS_ERR_INVALID_OP);

    /* Katalogni boshqa papkaga ko'chirish va '..' yangilanishi */
    assert(vfs_mv(&ctx, "/src/sub", "/dst") == VFS_OK);
    assert(vfs_chdir(&ctx, "/dst/sub") == VFS_OK);
    assert(vfs_chdir(&ctx, "..") == VFS_OK);
    assert(strcmp(ctx.cwd_path, "/dst") == 0);

    /* O'chirgandan so'ng inode va blok qayta ishlatilishi */
    VfsInode old_in;
    assert(vfs_stat(&ctx, "/dst/renamed.txt", &old_in) == VFS_OK);
    uint32_t old_id = old_in.id;
    assert(vfs_rm(&ctx, "/dst/renamed.txt") == VFS_OK);
    assert(vfs_write_file(&ctx, "/new.txt", "qayta", 5, 0) == VFS_OK);

    VfsInode new_in;
    assert(vfs_stat(&ctx, "/new.txt", &new_in) == VFS_OK);
    assert(new_in.id == old_id);

    vfs_unmount(&ctx);
}

/* 6. Host <-> VFS import va export testi */
static void test_import_export(void)
{
    assert(vfs_mkfs(TEST_IMG, 128, "IoTest") == VFS_OK);

    uint8_t payload[6000];
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)(i & 0xFFU);
    }

    FILE *f = fopen(HOST_IN, "wb");
    assert(f != NULL);
    assert(fwrite(payload, 1, sizeof(payload), f) == sizeof(payload));
    fclose(f);

    VfsContext ctx;
    vfs_init(&ctx);
    assert(vfs_mount(&ctx, TEST_IMG) == VFS_OK);

    assert(vfs_import(&ctx, HOST_IN, "/imported.bin") == VFS_OK);
    assert(vfs_export(&ctx, "/imported.bin", HOST_OUT) == VFS_OK);

    FILE *fo = fopen(HOST_OUT, "rb");
    assert(fo != NULL);
    uint8_t out_buf[6000];
    assert(fread(out_buf, 1, sizeof(out_buf), fo) == sizeof(out_buf));
    fclose(fo);

    assert(memcmp(payload, out_buf, sizeof(payload)) == 0);
    vfs_unmount(&ctx);
}

/* 7. Xatolik holatlari (bad magic, no space, is_dir, not_found) testi */
static void test_error_conditions(void)
{
    /* Noto'g'ri magic faylni mount qilish */
    FILE *bad = fopen(BAD_IMG, "wb");
    assert(bad != NULL);
    uint8_t garbage[VFS_BLOCK_SIZE];
    memset(garbage, 0xAB, sizeof(garbage));
    fwrite(garbage, 1, sizeof(garbage), bad);
    fclose(bad);

    VfsContext ctx;
    vfs_init(&ctx);
    assert(vfs_mount(&ctx, BAD_IMG) == VFS_ERR_BAD_MAGIC);

    /* Minimal 32 blokli diskda joy tugashi testi */
    assert(vfs_mkfs(TINY_IMG, VFS_MIN_BLOCKS, "Tiny") == VFS_OK);
    assert(vfs_mount(&ctx, TINY_IMG) == VFS_OK);
    assert(vfs_mkdir(&ctx, "/dir") == VFS_OK);

    assert(vfs_rm(&ctx, "/dir") == VFS_ERR_IS_DIR);
    uint8_t *dummy = NULL;
    size_t dlen = 0;
    assert(vfs_read_file(&ctx, "/dir", &dummy, &dlen) == VFS_ERR_IS_DIR);
    assert(vfs_read_file(&ctx, "/missing", &dummy, &dlen) == VFS_ERR_NOT_FOUND);

    uint8_t huge[25 * VFS_BLOCK_SIZE];
    memset(huge, 'Z', sizeof(huge));
    assert(vfs_write_file(&ctx, "/overflow.bin", huge, sizeof(huge), 0) == VFS_ERR_NO_SPACE);

    vfs_unmount(&ctx);
}

int main(void)
{
    printf("=== MiniFS Unit Testlar To'plami ===\n");
    RUN_TEST(test_mkfs_mount_persistence);
    RUN_TEST(test_directories_and_navigation);
    RUN_TEST(test_file_write_append_remount);
    RUN_TEST(test_indirect_blocks_and_leak_free);
    RUN_TEST(test_cp_mv_and_reuse);
    RUN_TEST(test_import_export);
    RUN_TEST(test_error_conditions);

    cleanup_files();
    printf("\nJami %d ta test muvaffaqiyatli o'tdi!\n", tests_passed);
    return 0;
}
