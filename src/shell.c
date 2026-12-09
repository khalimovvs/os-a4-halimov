#include "vfs.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SHELL_MAX_LINE 2048
#define SHELL_MAX_ARGS 16

static void format_time(int64_t ts, char *buf, size_t len)
{
    if (ts <= 0) {
        snprintf(buf, len, "-");
        return;
    }
    time_t t = (time_t)ts;
    struct tm *tm_info = localtime(&t);
    if (!tm_info) {
        snprintf(buf, len, "-");
        return;
    }
    strftime(buf, len, "%Y-%m-%d %H:%M:%S", tm_info);
}

/* Qo'shtirnoqlar va \n, \t, \", \\ kabi belgilarni qo'llab-quvvatlovchi parser */
static int parse_command_line(char *line, char *argv[], int max_args)
{
    int argc = 0;
    char *p = line;

    while (*p != '\0' && argc < max_args) {
        while (*p != '\0' && isspace((unsigned char)*p)) {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        char *arg_start = p;
        char *dst = p;
        int in_quotes = 0;

        if (*p == '"') {
            in_quotes = 1;
            p++;
        }

        while (*p != '\0') {
            if (in_quotes) {
                if (*p == '\\' && *(p + 1) != '\0') {
                    p++;
                    switch (*p) {
                        case 'n':  *dst++ = '\n'; break;
                        case 't':  *dst++ = '\t'; break;
                        case '\\': *dst++ = '\\'; break;
                        case '"':  *dst++ = '"';  break;
                        default:   *dst++ = *p;   break;
                    }
                    p++;
                } else if (*p == '"') {
                    in_quotes = 0;
                    p++;
                    break;
                } else {
                    *dst++ = *p++;
                }
            } else {
                if (isspace((unsigned char)*p)) {
                    p++;
                    break;
                } else if (*p == '"') {
                    in_quotes = 1;
                    p++;
                } else {
                    *dst++ = *p++;
                }
            }
        }

        *dst = '\0';
        argv[argc++] = arg_start;
    }

    return argc;
}

static void print_banner(void)
{
    printf("+--------------------------------------------------------------------+\n");
    printf("|  MiniFS v1.0 - Virtual File System (C11, ext2 uslubida)            |\n");
    printf("|  Muallif: Halimov Sarvarbek | Guruh: SRM002-2                      |\n");
    printf("|  Buyruqlar ro'yxati uchun 'help' deb yozing.                       |\n");
    printf("+--------------------------------------------------------------------+\n");
}

static void cmd_help(void)
{
    printf("\nMavjud buyruqlar:\n");
    printf("  DISK:\n");
    printf("    mkfs <fayl> [hajm_kb]   Yangi virtual disk yaratish (standart: 1024 KB)\n");
    printf("    mount <fayl>            Mavjud virtual diskni ulash\n");
    printf("    unmount                 Ulangan diskni xavfsiz uzish\n");
    printf("    df                      Disk, inode va fragmentatsiya statistikasi\n");
    printf("    map                     Disk bloklarining vizual xaritasi (S/I/B/D/.)\n");
    printf("  KATALOG VA FAYLLAR:\n");
    printf("    ls [-l] [yo'l]          Katalog tarkibini ko'rish\n");
    printf("    cd <yo'l>               Ishchi katalogni o'zgartirish\n");
    printf("    pwd                     Joriy ishchi yo'lni chiqarish\n");
    printf("    mkdir <yo'l>            Yangi katalog yaratish\n");
    printf("    rmdir <yo'l>            Bo'sh katalogni o'chirish\n");
    printf("    tree [yo'l]             Katalog daraxtini chizish\n");
    printf("    touch <yo'l>            Bo'sh fayl yaratish\n");
    printf("    write <yo'l> \"<matn>\"   Faylga yozish (ustidan yozadi)\n");
    printf("    append <yo'l> \"<matn>\"  Fayl oxiriga matn qo'shish\n");
    printf("    cat <yo'l>              Fayl tarkibini ekranga chiqarish\n");
    printf("    cp <manba> <manzil>     Faylni nusxalash\n");
    printf("    mv <manba> <manzil>     Fayl/katalogni ko'chirish yoki nomlash\n");
    printf("    rm <yo'l>               Faylni o'chirish\n");
    printf("    stat <yo'l>             Inode metama'lumotlari va blok raqamlari\n");
    printf("  TASHQI FAYLLAR & DEMO:\n");
    printf("    import <host> <vfs>     Kompyuterdagi faylni VFS ichiga yuklash\n");
    printf("    export <vfs> <host>     VFS faylini kompyuterga saqlash\n");
    printf("    demo                    Namoyish uchun namunaviy tuzilma yaratish\n");
    printf("    clear                   Ekranni tozalash\n");
    printf("    exit | quit             Dasturdan chiqish\n\n");
}

static int ensure_mounted(const VfsContext *ctx)
{
    if (!ctx->mounted) {
        printf("Xato: %s. Avval 'mkfs' yoki 'mount' bajaring.\n", vfs_strerror(VFS_ERR_NOT_MOUNTED));
        return 0;
    }
    return 1;
}

static int cmp_dir_items(const void *a, const void *b)
{
    const VfsDirItem *ia = (const VfsDirItem *)a;
    const VfsDirItem *ib = (const VfsDirItem *)b;
    if (strcmp(ia->name, ".") == 0) return -1;
    if (strcmp(ib->name, ".") == 0) return 1;
    if (strcmp(ia->name, "..") == 0) return -1;
    if (strcmp(ib->name, "..") == 0) return 1;
    if (ia->type != ib->type) {
        return (ia->type == VFS_TYPE_DIR) ? -1 : 1;
    }
    return strcmp(ia->name, ib->name);
}

static void cmd_ls(VfsContext *ctx, int argc, char *argv[])
{
    if (!ensure_mounted(ctx)) {
        return;
    }

    int long_fmt = 0;
    const char *path = ".";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-l") == 0) {
            long_fmt = 1;
        } else {
            path = argv[i];
        }
    }

    VfsDirItem *items = NULL;
    size_t count = 0;
    VfsError err = vfs_list_dir(ctx, path, &items, &count);
    if (err != VFS_OK) {
        printf("Xato: %s\n", vfs_strerror(err));
        return;
    }

    if (count > 1) {
        qsort(items, count, sizeof(VfsDirItem), cmp_dir_items);
    }

    if (long_fmt) {
        printf("%-5s %-5s %-10s %-7s %-19s %s\n",
               "INODE", "TUR", "HAJM (B)", "BLOK", "O'ZGARTIRILGAN", "NOMI");
        printf("----- ----- ---------- ------- ------------------- --------------------\n");
        for (size_t i = 0; i < count; i++) {
            char tbuf[32];
            format_time(items[i].modified_at, tbuf, sizeof(tbuf));
            const char *tstr = (items[i].type == VFS_TYPE_DIR) ? "DIR" : "FILE";
            printf("%-5" PRIu32 " %-5s %-10" PRIu32 " %-7" PRIu32 " %-19s %s%s\n",
                   items[i].inode_id,
                   tstr,
                   items[i].size,
                   items[i].blocks_used,
                   tbuf,
                   items[i].name,
                   (items[i].type == VFS_TYPE_DIR) ? "/" : "");
        }
    } else {
        for (size_t i = 0; i < count; i++) {
            printf("%s%s  ",
                   items[i].name,
                   (items[i].type == VFS_TYPE_DIR) ? "/" : "");
        }
        printf("\n");
    }

    free(items);
}

static void cmd_stat(VfsContext *ctx, const char *path)
{
    if (!ensure_mounted(ctx)) {
        return;
    }

    VfsInode in;
    VfsError err = vfs_stat(ctx, path, &in);
    if (err != VFS_OK) {
        printf("Xato: %s\n", vfs_strerror(err));
        return;
    }

    char ctime_buf[32], mtime_buf[32];
    format_time(in.created_at, ctime_buf, sizeof(ctime_buf));
    format_time(in.modified_at, mtime_buf, sizeof(mtime_buf));

    const char *type_str = (in.type == VFS_TYPE_DIR) ? "Katalog (DIR)" : "Fayl (FILE)";
    uint64_t alloc_bytes = (uint64_t)in.blocks_used * VFS_BLOCK_SIZE;

    printf("+-- Inode #%u (%s) -----------------------------\n", in.id, path);
    printf("| Turi           : %s\n", type_str);
    printf("| Hajmi          : %" PRIu32 " bayt (Ajratilgan: %" PRIu64 " bayt, %u blok)\n",
           in.size, alloc_bytes, in.blocks_used);
    printf("| Bog'lanishlar  : %" PRIu32 "\n", in.links);
    printf("| Yaratilgan     : %s\n", ctime_buf);
    printf("| O'zgartirilgan : %s\n", mtime_buf);
    printf("| Direct bloklar : ");

    int any = 0;
    for (uint32_t i = 0; i < VFS_DIRECT_BLOCKS; i++) {
        if (in.direct[i] != 0) {
            printf("[%u]=#%u ", i, in.direct[i]);
            any = 1;
        }
    }
    if (!any) {
        printf("(yo'q)");
    }
    printf("\n");

    if (in.indirect != 0) {
        printf("| Indirect blok  : #%u\n", in.indirect);
    } else {
        printf("| Indirect blok  : (ishlatilmagan)\n");
    }
    printf("+--------------------------------------------------------\n");
}

static void print_tree_rec(VfsContext *ctx, const char *path, const char *prefix, int depth)
{
    if (depth > 32) {
        return;
    }

    VfsDirItem *items = NULL;
    size_t count = 0;
    if (vfs_list_dir(ctx, path, &items, &count) != VFS_OK) {
        return;
    }

    if (count > 1) {
        qsort(items, count, sizeof(VfsDirItem), cmp_dir_items);
    }

    /* '.' va '..' ni daraxtdan chiqarib tashlash */
    size_t vis_count = 0;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(items[i].name, ".") != 0 && strcmp(items[i].name, "..") != 0) {
            items[vis_count++] = items[i];
        }
    }

    for (size_t i = 0; i < vis_count; i++) {
        int is_last = (i + 1 == vis_count);
        const char *branch = is_last ? "`-- " : "|-- ";

        if (items[i].type == VFS_TYPE_DIR) {
            printf("%s%s%s/ (inode:%u)\n", prefix, branch, items[i].name, items[i].inode_id);

            char child_path[VFS_MAX_PATH];
            if (strcmp(path, "/") == 0) {
                snprintf(child_path, sizeof(child_path), "/%s", items[i].name);
            } else {
                snprintf(child_path, sizeof(child_path), "%s/%s", path, items[i].name);
            }

            char next_prefix[256];
            snprintf(next_prefix, sizeof(next_prefix), "%s%s", prefix, is_last ? "    " : "|   ");
            print_tree_rec(ctx, child_path, next_prefix, depth + 1);
        } else {
            printf("%s%s%s (%u B, inode:%u)\n",
                   prefix, branch, items[i].name, items[i].size, items[i].inode_id);
        }
    }

    free(items);
}

static void cmd_tree(VfsContext *ctx, const char *path)
{
    if (!ensure_mounted(ctx)) {
        return;
    }

    const char *root_path = (path && path[0]) ? path : ".";
    VfsInode root_in;
    VfsError err = vfs_stat(ctx, root_path, &root_in);
    if (err != VFS_OK) {
        printf("Xato: %s\n", vfs_strerror(err));
        return;
    }
    if (root_in.type != VFS_TYPE_DIR) {
        printf("Xato: %s\n", vfs_strerror(VFS_ERR_NOT_DIR));
        return;
    }

    printf("%s (inode:%u)\n", root_path, root_in.id);
    print_tree_rec(ctx, root_path, "", 0);
}

static void print_bar(uint32_t used, uint32_t total, int width)
{
    int filled = (total > 0) ? (int)(((uint64_t)used * (uint64_t)width) / total) : 0;
    if (filled > width) {
        filled = width;
    }
    putchar('[');
    for (int i = 0; i < width; i++) {
        putchar((i < filled) ? '#' : '.');
    }
    putchar(']');
}

static void cmd_df(VfsContext *ctx)
{
    if (!ensure_mounted(ctx)) {
        return;
    }

    VfsStats st;
    VfsError err = vfs_get_stats(ctx, &st);
    if (err != VFS_OK) {
        printf("Xato: %s\n", vfs_strerror(err));
        return;
    }

    double blk_pct = (st.total_blocks > 0)
        ? (100.0 * (double)st.used_blocks / (double)st.total_blocks)
        : 0.0;
    double in_pct = (st.total_inodes > 0)
        ? (100.0 * (double)st.used_inodes / (double)st.total_inodes)
        : 0.0;

    uint64_t int_frag = (st.allocated_file_bytes >= st.actual_file_bytes)
        ? (st.allocated_file_bytes - st.actual_file_bytes)
        : 0;
    double frag_pct = (st.allocated_file_bytes > 0)
        ? (100.0 * (double)int_frag / (double)st.allocated_file_bytes)
        : 0.0;

    printf("+-- MiniFS Disk Statistikasi (%s) -----------------\n", ctx->sb.volume_name);
    printf("| Disk fayli      : %s\n", ctx->image_path);
    printf("| Blok hajmi      : %u bayt\n", ctx->sb.block_size);
    printf("| Umumiy hajm     : %" PRIu64 " KB (%u blok)\n",
           ((uint64_t)st.total_blocks * VFS_BLOCK_SIZE) / 1024U, st.total_blocks);
    printf("| Bloklar holati  : ");
    print_bar(st.used_blocks, st.total_blocks, 24);
    printf(" %u / %u band (%.1f%%)\n", st.used_blocks, st.total_blocks, blk_pct);
    printf("| Bo'sh bloklar   : %u ta (%" PRIu64 " KB)\n",
           st.free_blocks, ((uint64_t)st.free_blocks * VFS_BLOCK_SIZE) / 1024U);
    printf("| Inode'lar       : ");
    print_bar(st.used_inodes, st.total_inodes, 24);
    printf(" %u / %u band (%.1f%%)\n", st.used_inodes, st.total_inodes, in_pct);
    printf("| Ichki fragm.    : %" PRIu64 " bayt isrof (%.1f%%) [fayllar: %" PRIu64 " / %" PRIu64 " B]\n",
           int_frag, frag_pct, st.actual_file_bytes, st.allocated_file_bytes);
    printf("| Bo'sh oraliqlar  : %u ta uzluksiz bo'sh segment (free extents)\n", st.free_extents);
    printf("+--------------------------------------------------------\n");
}

static void cmd_map(VfsContext *ctx)
{
    if (!ensure_mounted(ctx)) {
        return;
    }

    printf("\nDisk bloklari xaritasi (jami %u blok, 1 blok = %u B):\n",
           ctx->sb.total_blocks, ctx->sb.block_size);
    printf("Belgilar: [S] Superblock  [i] InodeBitmap  [b] BlockBitmap  [T] InodeTable  [#] DataBand  [.] Bo'sh\n\n");

    uint32_t show_blocks = ctx->sb.total_blocks;
    if (show_blocks > 512) {
        show_blocks = 512;
    }

    for (uint32_t b = 0; b < show_blocks; b++) {
        if (b % 32 == 0) {
            printf("  %4u | ", b);
        }

        char ch = '.';
        if (b == VFS_SUPERBLOCK_IDX) {
            ch = 'S';
        } else if (b == VFS_INODE_BITMAP_IDX) {
            ch = 'i';
        } else if (b == VFS_BLOCK_BITMAP_IDX) {
            ch = 'b';
        } else if (b >= ctx->sb.inode_table_start &&
                   b < ctx->sb.inode_table_start + ctx->sb.inode_table_blocks) {
            ch = 'T';
        } else {
            ch = bitmap_get(ctx->block_bitmap, b) ? '#' : '.';
        }

        putchar(ch);
        if ((b + 1) % 8 == 0 && (b + 1) % 32 != 0) {
            putchar(' ');
        }
        if ((b + 1) % 32 == 0 || b + 1 == show_blocks) {
            printf("\n");
        }
    }

    if (ctx->sb.total_blocks > show_blocks) {
        printf("  ... (qolgan %u ta blok qisqartirildi)\n", ctx->sb.total_blocks - show_blocks);
    }
    printf("\n");
}

static void cmd_demo(VfsContext *ctx)
{
    if (!ensure_mounted(ctx)) {
        return;
    }

    printf("Demo muhit yaratilmoqda...\n");
    (void)vfs_mkdir(ctx, "/docs");
    (void)vfs_mkdir(ctx, "/src");
    (void)vfs_mkdir(ctx, "/tmp");

    const char *readme_txt =
        "MiniFS - Operatsion tizimlar 4-topshiriq.\n"
        "Talaba: Halimov Sarvarbek (SRM002-2).\n"
        "Bu fayl virtual diskning data bloklarida saqlanmoqda.\n";
    (void)vfs_write_file(ctx, "/docs/readme.txt", readme_txt, strlen(readme_txt), 0);

    const char *c_sample =
        "#include <stdio.h>\n"
        "int main(void) { printf(\"Salom MiniFS!\\n\"); return 0; }\n";
    (void)vfs_write_file(ctx, "/src/hello.c", c_sample, strlen(c_sample), 0);

    /* Fragmentatsiya ko'rsatish uchun vaqtinchalik fayl yozib o'chiramiz */
    char big_buf[9000];
    memset(big_buf, 'A', sizeof(big_buf));
    (void)vfs_write_file(ctx, "/tmp/temp_block.bin", big_buf, sizeof(big_buf), 0);
    (void)vfs_write_file(ctx, "/docs/notes.txt", "Kataloglar va inode'lar testi.\n", 31, 0);
    (void)vfs_rm(ctx, "/tmp/temp_block.bin");

    printf("Demo tayyor! 'tree', 'df', 'map' va 'stat /docs/readme.txt' buyruqlarini sinab ko'ring.\n");
}

int vfs_shell_run(VfsContext *ctx)
{
    print_banner();
    if (ctx->mounted) {
        printf("Disk ulandi: %s (%u KB)\n",
               ctx->image_path,
               (uint32_t)(((uint64_t)ctx->sb.total_blocks * VFS_BLOCK_SIZE) / 1024U));
    }

    char line[SHELL_MAX_LINE];
    char *argv[SHELL_MAX_ARGS];

    while (1) {
        if (ctx->mounted) {
            printf("minifs:%s> ", ctx->cwd_path);
        } else {
            printf("minifs:(uzilgan)> ");
        }
        fflush(stdout);

        if (!fgets(line, sizeof(line), stdin)) {
            printf("\n");
            break;
        }

        int argc = parse_command_line(line, argv, SHELL_MAX_ARGS);
        if (argc == 0) {
            continue;
        }

        const char *cmd = argv[0];

        if (strcmp(cmd, "exit") == 0 || strcmp(cmd, "quit") == 0) {
            break;
        } else if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
            cmd_help();
        } else if (strcmp(cmd, "clear") == 0) {
            printf("\033[2J\033[H");
        } else if (strcmp(cmd, "mkfs") == 0) {
            if (argc < 2) {
                printf("Foydalanish: mkfs <fayl> [hajm_kb]\n");
                continue;
            }
            uint32_t blocks = VFS_DEFAULT_BLOCKS;
            if (argc >= 3) {
                long kb = strtol(argv[2], NULL, 10);
                if (kb < 128 || kb > 131072) {
                    printf("Xato: hajm 128 KB dan 131072 KB gacha bo'lishi kerak.\n");
                    continue;
                }
                blocks = (uint32_t)(kb / 4L);
                if (blocks < VFS_MIN_BLOCKS) {
                    blocks = VFS_MIN_BLOCKS;
                }
            }
            if (ctx->mounted && strcmp(ctx->image_path, argv[1]) == 0) {
                vfs_unmount(ctx);
            }
            VfsError err = vfs_mkfs(argv[1], blocks, "MiniFS");
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            } else {
                err = vfs_mount(ctx, argv[1]);
                if (err != VFS_OK) {
                    printf("Xato (mount): %s\n", vfs_strerror(err));
                } else {
                    printf("Disk yaratildi va ulandi: %s (%u blok = %u KB)\n",
                           argv[1], blocks, blocks * 4U);
                }
            }
        } else if (strcmp(cmd, "mount") == 0) {
            if (argc < 2) {
                printf("Foydalanish: mount <fayl>\n");
                continue;
            }
            VfsError err = vfs_mount(ctx, argv[1]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            } else {
                printf("Disk ulandi: %s (%u blok)\n", argv[1], ctx->sb.total_blocks);
            }
        } else if (strcmp(cmd, "unmount") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            vfs_unmount(ctx);
            printf("Disk xavfsiz uzildi.\n");
        } else if (strcmp(cmd, "pwd") == 0) {
            if (ensure_mounted(ctx)) {
                printf("%s\n", ctx->cwd_path);
            }
        } else if (strcmp(cmd, "ls") == 0) {
            cmd_ls(ctx, argc, argv);
        } else if (strcmp(cmd, "cd") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            const char *target = (argc >= 2) ? argv[1] : "/";
            VfsError err = vfs_chdir(ctx, target);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            }
        } else if (strcmp(cmd, "mkdir") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 2) {
                printf("Foydalanish: mkdir <yo'l>\n");
                continue;
            }
            VfsError err = vfs_mkdir(ctx, argv[1]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            }
        } else if (strcmp(cmd, "rmdir") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 2) {
                printf("Foydalanish: rmdir <yo'l>\n");
                continue;
            }
            VfsError err = vfs_rmdir(ctx, argv[1]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            }
        } else if (strcmp(cmd, "touch") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 2) {
                printf("Foydalanish: touch <yo'l>\n");
                continue;
            }
            VfsError err = vfs_touch(ctx, argv[1]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            }
        } else if (strcmp(cmd, "write") == 0 || strcmp(cmd, "append") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 3) {
                printf("Foydalanish: %s <yo'l> \"<matn>\"\n", cmd);
                continue;
            }
            int is_append = (strcmp(cmd, "append") == 0);
            VfsError err = vfs_write_file(ctx, argv[1], argv[2], strlen(argv[2]), is_append);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            } else {
                printf("%zu bayt yozildi.\n", strlen(argv[2]));
            }
        } else if (strcmp(cmd, "cat") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 2) {
                printf("Foydalanish: cat <yo'l>\n");
                continue;
            }
            uint8_t *data = NULL;
            size_t len = 0;
            VfsError err = vfs_read_file(ctx, argv[1], &data, &len);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            } else {
                if (len > 0) {
                    fwrite(data, 1, len, stdout);
                    if (data[len - 1] != '\n') {
                        putchar('\n');
                    }
                }
                free(data);
            }
        } else if (strcmp(cmd, "cp") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 3) {
                printf("Foydalanish: cp <manba> <manzil>\n");
                continue;
            }
            VfsError err = vfs_cp(ctx, argv[1], argv[2]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            }
        } else if (strcmp(cmd, "mv") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 3) {
                printf("Foydalanish: mv <manba> <manzil>\n");
                continue;
            }
            VfsError err = vfs_mv(ctx, argv[1], argv[2]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            }
        } else if (strcmp(cmd, "rm") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 2) {
                printf("Foydalanish: rm <yo'l>\n");
                continue;
            }
            VfsError err = vfs_rm(ctx, argv[1]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            }
        } else if (strcmp(cmd, "stat") == 0) {
            if (argc < 2) {
                printf("Foydalanish: stat <yo'l>\n");
                continue;
            }
            cmd_stat(ctx, argv[1]);
        } else if (strcmp(cmd, "tree") == 0) {
            cmd_tree(ctx, (argc >= 2) ? argv[1] : ".");
        } else if (strcmp(cmd, "df") == 0) {
            cmd_df(ctx);
        } else if (strcmp(cmd, "map") == 0) {
            cmd_map(ctx);
        } else if (strcmp(cmd, "import") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 3) {
                printf("Foydalanish: import <host_fayl> <vfs_yol>\n");
                continue;
            }
            VfsError err = vfs_import(ctx, argv[1], argv[2]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            } else {
                printf("Yuklandi: %s -> %s\n", argv[1], argv[2]);
            }
        } else if (strcmp(cmd, "export") == 0) {
            if (!ensure_mounted(ctx)) {
                continue;
            }
            if (argc < 3) {
                printf("Foydalanish: export <vfs_yol> <host_fayl>\n");
                continue;
            }
            VfsError err = vfs_export(ctx, argv[1], argv[2]);
            if (err != VFS_OK) {
                printf("Xato: %s\n", vfs_strerror(err));
            } else {
                printf("Saqlandi: %s -> %s\n", argv[1], argv[2]);
            }
        } else if (strcmp(cmd, "demo") == 0) {
            cmd_demo(ctx);
        } else {
            printf("Noma'lum buyruq: '%s'. Ro'yxat uchun 'help' yozing.\n", cmd);
        }
    }

    return 0;
}
