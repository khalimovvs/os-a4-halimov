#include "vfs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_cli_usage(const char *prog)
{
    printf("MiniFS - Virtual File System (Halimov Sarvarbek, SRM002-2)\n\n");
    printf("Foydalanish:\n");
    printf("  %s                      Interaktiv shellni ishga tushirish\n", prog);
    printf("  %s <disk.img>           Mavjud virtual diskni ulab shellni ochish\n", prog);
    printf("  %s -c <disk.img> [KB]   Yangi virtual disk yaratib ulash (standart: 1024 KB)\n", prog);
    printf("  %s --help               Ushbu yordam xabarini ko'rsatish\n", prog);
}

int main(int argc, char *argv[])
{
    VfsContext ctx;
    vfs_init(&ctx);

    if (argc >= 2) {
        if (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0) {
            print_cli_usage(argv[0]);
            return 0;
        }

        if (strcmp(argv[1], "-c") == 0) {
            if (argc < 3) {
                fprintf(stderr, "Xato: disk fayli nomi ko'rsatilmadi.\n");
                print_cli_usage(argv[0]);
                return 1;
            }
            uint32_t blocks = VFS_DEFAULT_BLOCKS;
            if (argc >= 4) {
                long kb = strtol(argv[3], NULL, 10);
                if (kb < 128 || kb > 131072) {
                    fprintf(stderr, "Xato: hajm 128 KB dan 131072 KB gacha bo'lishi kerak.\n");
                    return 1;
                }
                blocks = (uint32_t)(kb / 4L);
                if (blocks < VFS_MIN_BLOCKS) {
                    blocks = VFS_MIN_BLOCKS;
                }
            }
            VfsError err = vfs_mkfs(argv[2], blocks, "MiniFS");
            if (err != VFS_OK) {
                fprintf(stderr, "Disk yaratishda xato: %s\n", vfs_strerror(err));
                return 1;
            }
            err = vfs_mount(&ctx, argv[2]);
            if (err != VFS_OK) {
                fprintf(stderr, "Diskni ulashda xato: %s\n", vfs_strerror(err));
                return 1;
            }
        } else {
            VfsError err = vfs_mount(&ctx, argv[1]);
            if (err != VFS_OK) {
                fprintf(stderr, "Diskni ulashda xato: %s\n", vfs_strerror(err));
                return 1;
            }
        }
    }

    int rc = vfs_shell_run(&ctx);
    vfs_unmount(&ctx);
    return rc;
}
