# MiniFS — Loyiha Maqsadi, Atamalar va Tushuntirish Qo'llanmasi

**Muallif:** Halimov Sarvarbek  
**Guruh:** SRM002-2  
**Fan:** Operatsion tizimlar — 4-topshiriq  
**GitHub profil:** https://github.com/khalimovvs  
**Loyiha reposi:** https://github.com/khalimovvs/os-a4-halimov  
**README fayli:** https://github.com/khalimovvs/os-a4-halimov/blob/main/README.md  

---

## 1. Loyiha maqsadi — bu o'zi nimaga kerak?

Yangi fleshka yoki SSD disk fizik jihatdan faqat millionlab bo'sh baytlardan (`0` va `1`) iborat bo'ladi. O'sha baytlarni tartibga solib, foydalanuvchiga **papka**, **fayl**, **nusxalash** va **o'chirish** imkonini beradigan tizim — **Fayl Tizimi (File System)** deb ataladi (masalan: Windows'da `NTFS`, Linux'da `ext4`, fleshkalarda `FAT32`).

**MiniFS** loyihasining asosiy maqsadi:
- Operatsion tizim fayllarni diskda qanday saqlashini **noldan C11 tilida** amaliy ko'rsatish.
- Haqiqiy diskingizni formatlamasdan, bitta `.img` faylni **"virtual fleshka"** sifatida ishlatib, uning ichida **Superblock**, **Inode jadvali**, **Bitmap** va **Data bloklar** ni boshqarish.
- Real hayotda xuddi shu tamoyil **VirtualBox/VMware** (`.img`/`.vmdk`), **Docker** konteyner qatlamlari va Linux disk obrazlarida ishlatiladi.

---

## 2. Disk Tuzilmasi (On-Disk Layout)

Virtual disk fayli `4096` baytlik (4 KB) bloklarga bo'linadi:

```text
+------------+--------------+--------------+-------------------+----------------------+
|  Block 0   |   Block 1    |   Block 2    |   Blocks 3..10    |   Blocks 11..N-1     |
| Superblock | Inode Bitmap | Block Bitmap |    Inode Table    |     Data Blocks      |
+------------+--------------+--------------+-------------------+----------------------+
```

- **Block 0 (Superblock):** Diskning umumiy pasporti (`magic = 0x4D494E49`, blok o'lchami, jami/bo'sh blok va inode soni).
- **Block 1 (Inode Bitmap):** `256` ta inode'dan qaysilari band (`1`) va qaysilari bo'sh (`0`) ekanligini ko'rsatadi.
- **Block 2 (Block Bitmap):** Diskdagi barcha bloklarning band/bo'sh xaritasi.
- **Blocks 3..10 (Inode Table):** Har biri `128` baytli `256` ta Inode (`8 * 32 = 256`).
- **Blocks 11..N-1 (Data Blocks):** Fayllarning matni/baytlari va katalog yozuvlari (`64` baytli `VfsDirEntry` lar).

---

## 3. Asosiy Atamalar Lug'ati

| Atama | Hayotiy o'xshatish | MiniFS'dagi aniq vazifasi |
|---|---|---|
| **Block (Blok)** | Ombordagi bir xil o'lchamli quti (`4096 B`) | Diskka ma'lumot yozish va o'qish birligi. |
| **Superblock** | Diskning pasporti (`Block 0`) | Disk formatini (`MINI` imzosi), umumiy hajm va bo'sh resurslar sonini saqlaydi. |
| **Bitmap** | Kinoteatrdagi o'rindiqlar xaritasi (`0`/`1`) | Bo'sh blok yoki inode'ni butun diskni qidirmasdan tezkor topadi. |
| **Inode** | Har bir fayl/papkaning anketasi (`128 B`) | Fayl turi, hajmi, vaqti va **qaysi bloklarda saqlanganini** ko'rsatadi. |
| **DirEntry** | Papka mundarijasi (`64 B`) | `{fayl nomi -> Inode ID}` bog'lanishini saqlaydi (nom Inode'da emas, katalogda turadi). |
| **Direct Blocks** | Anketadagi 12 ta to'g'ridan-to'g'ri manzil | `12 * 4 KB = 48 KB` gacha bo'lgan fayllar blok raqamlarini bevosita saqlaydi. |
| **Indirect Block** | Qo'shimcha manzillar varag'i (`1 ta`) | Fayl `48 KB` dan oshganda yana `1024` ta blok manzilini saqlaydi (~`4.04 MB` gacha). |
| **Mount / Unmount** | Fleshkani ulash / xavfsiz sug'urish | `mount` disk metama'lumotlarini RAM ga yuklaydi; `unmount` sinxronlab yopadi. |
| **Persistence** | Saqlanib qolish | Dastur yopilib qayta ochilganda ham fayllar `.img` ichida saqlanib qoladi. |
| **Ichki fragmentatsiya** | Katta qutiga kichik narsa solish | Masalan, `122 B` faylga `4096 B` blok beriladi → `3974 B` joy isrof bo'ladi (`df`). |
| **Tashqi bo'laklanish** | O'rtadagi bo'shliqlar | O'rtadagi fayl `rm` qilinganda bo'sh joy segmentlarga (`free extents`) bo'linadi (`map`). |

---

## 4. C Fayllar Arxitekturasi

```text
Foydalanuvchi -> main.c -> shell.c -> fs.c -> bitmap.c + disk.c -> disk.img
```

1. **`include/vfs.h`** — Barcha konstantalar, `VfsSuperblock`, `VfsInode` (128 B), `VfsDirEntry` (64 B), `VfsContext`, xato kodlari va funksiyalar e'loni (`_Static_assert` tekshiruvlari bilan).
2. **`src/disk.c`** — Quyi darajali disk I/O: `.img` faylini yaratish (`disk_create`), ochish (`disk_open`) va 4096 baytlik bloklarni `fseek`/`fread`/`fwrite`/`fflush` orqali o'qib-yozish.
3. **`src/bitmap.c`** — Bit darajasida operatsiyalar: `bitmap_get`, `bitmap_set`, `bitmap_clear`, `bitmap_find_free`, `bitmap_count_used`.
4. **`src/fs.c`** — Asosiy fayl tizimi dvigateli: `vfs_mkfs`, `vfs_mount`, `vfs_unmount`, `vfs_mkdir`, `vfs_rmdir`, `vfs_chdir`, `vfs_touch`, `vfs_write_file`, `vfs_read_file`, `vfs_rm`, `vfs_cp`, `vfs_mv`, `vfs_stat`, `vfs_list_dir`, `vfs_get_stats`, `vfs_import`, `vfs_export`.
5. **`src/shell.c`** — Interaktiv CLI shell: qo'shtirnoq va `\n` parseri, `tree`, `stat`, `df`, `map`, `demo` va barcha fayl buyruqlari.
6. **`src/main.c`** — CLI kirish nuqtasi (`./minifs`, `./minifs disk.img`, `./minifs -c disk.img 256`).
7. **`tests/test_vfs.c`** — 7 ta avtomatik unit-test (persistenslik, kataloglar, blok chegarasi, indirect bloklar, `cp`/`mv` va qayta ishlatish, `import`/`export`, xato kodlari).

---

## 5. Ishga Tushirish va Sinab Ko'rish

```bash
# Kompilyatsiya va avtomatik testlar
mingw32-make all       # Linux/macOS da: make
mingw32-make test      # Linux/macOS da: make test

# Tezkor interaktiv sinov
.\minifs.exe -c mydisk.img 256
```

Shell ichidagi namunaviy buyruqlar:
```text
demo
tree /
stat /docs/readme.txt
df
map
cat /docs/readme.txt
exit
```

---

## 6. Himoyada Ko'p Beriladigan Savollar (Qisqa Javoblar)

1. **Fayl nomi qayerda saqlanadi: Inode'dami yoki katalogda?**  
   **Katalogda (`VfsDirEntry`).** Inode faqat metama'lumotlar va blok raqamlarini saqlaydi, nom esa papka ichidagi `{name, inode_id}` yozuvida turadi. Shuning uchun bir xil faylni ko'chirish/qayta nomlash (`mv`) juda tez bajariladi.
2. **48 KB dan katta fayl qanday saqlanadi?**  
   `VfsInode` ichida `12` ta `direct` blok (`12 * 4 KB = 48 KB`) tugagach, `indirect` ko'rsatkichi orqali qo'shimcha blok ajratiladi va uning ichiga `1024` tagacha blok raqami yoziladi (~`4.04 MB` gacha).
3. **Fayl o'chirilganda (`rm`) diskda nima sodir bo'ladi?**  
   `Block Bitmap` da fayl bloklari `0` qilinadi, `Inode Bitmap` da inode `0` qilinadi va ota katalogdan `VfsDirEntry` olib tashlanadi. Keyingi fayl shu bo'shagan joylarni qayta ishlata oladi.
4. **Dastur yopilgandan keyin fayllar qanday saqlanib qoladi?**  
   Har bir o'zgarishda `fs_sync_metadata` Superblock va Bitmaplarni `.img` faylga `fflush` bilan yozib boradi. Qayta `mount` qilinganda ular qayta o'qiladi.
