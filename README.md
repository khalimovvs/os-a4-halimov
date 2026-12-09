# MiniFS — Virtual File System (C11)

**Muallif:** Halimov Sarvarbek  
**Guruh:** SRM002-2  
**Fan:** Operatsion tizimlar — 4-topshiriq  
**Mavzu:** Virtual File System (VFS) — bitta `.img` fayl ichida `ext2` uslubidagi mini fayl tizimi  

---

## Loyiha haqida

**MiniFS** — 100% standart C (C11) tilida noldan yozilgan virtual fayl tizimi. Dastur kompyuterdagi oddiy `.img` faylini **4096 baytlik bloklarga** bo'lib, uning ichida o'z **Superblock**, **Inode Bitmap**, **Block Bitmap**, **Inode Table** va **Data Blocks** tuzilmasini boshqaradi.

Dasturni yopib qayta ishga tushirganingizda ham barcha papkalar, fayllar va ularning metama'lumotlari `.img` fayl ichida saqlanib qoladi (**persistenslik**).

---

## Disk Tuzilmasi (On-Disk Layout)

Standart 1 MB disk (`256` blok x `4096` bayt) quyidagicha taqsimlanadi:

```text
+------------+--------------+--------------+-------------------+----------------------+
|  Block 0   |   Block 1    |   Block 2    |   Blocks 3..10    |   Blocks 11..N-1     |
| Superblock | Inode Bitmap | Block Bitmap |    Inode Table    |     Data Blocks      |
+------------+--------------+--------------+-------------------+----------------------+
```

- **Superblock (Block 0):** `magic` (`0x4D494E49`), versiya, blok o'lchami (4096 B), jami/bo'sh blok va inode soni, bo'limlar chegarasi.
- **Inode Bitmap (Block 1):** `256` ta inode holatini saqlaydi (`0` — bo'sh, `1` — band).
- **Block Bitmap (Block 2):** `32768` tagacha blok holatini bitlar orqali kuzatadi.
- **Inode Table (Blocks 3..10):** Har biri aniq `128` bayt bo'lgan `256` ta inode (`12` ta *direct* + `1` ta *single indirect* blok ko'rsatkichi; maksimal fayl hajmi ~`4.04 MB`).
- **Data Blocks (Blocks 11..N-1):** Fayl ma'lumotlari va katalog yozuvlari (`VfsDirEntry`, har biri `64` bayt: `inode_id`, `type`, `name`).

---

## Loyiha Strukturasi

```text
.
├── include/
│   └── vfs.h          # Superblock, Inode, DirEntry strukturalari va API
├── src/
│   ├── disk.c         # Past darajali blok I/O (read/write block)
│   ├── bitmap.c       # Bit darajasida bo'sh blok/inode qidirish va belgilash
│   ├── fs.c           # Asosiy VFS dvigateli (mount, path, indirect, fragmentatsiya)
│   ├── shell.c        # Interaktiv CLI shell (ls, tree, stat, df, map, ...)
│   └── main.c         # Dastur kirish nuqtasi va CLI argumentlar
├── tests/
│   └── test_vfs.c     # Avtomatik unit-testlar to'plami
├── Makefile           # Windows (mingw32-make) va Linux/macOS (make) uchun
└── README.md
```

---

## Kompilyatsiya va Ishga Tushirish

Qo'shimcha tashqi kutubxonalar talab qilinmaydi (faqat standart C11 va `gcc`).

### 1. Makefile orqali

**Linux / macOS / MSYS2:**
```bash
make
./minifs
```

**Windows (MinGW):**
```powershell
mingw32-make
.\minifs.exe
```

### 2. To'g'ridan-to'g'ri `gcc` bilan

```bash
gcc -std=c11 -Wall -Wextra -Werror -O2 -Iinclude src/disk.c src/bitmap.c src/fs.c src/shell.c src/main.c -o minifs
```

### 3. CLI rejimlari

```bash
./minifs                      # Interaktiv shellni ochish
./minifs -c disk.img 1024     # 1024 KB disk yaratish va ulash
./minifs disk.img             # Mavjud diskni ulash
```

---

## Avtomatik Testlar

Barcha unit-testlarni ishga tushirish:

```bash
make test          # yoki Windows'da: mingw32-make test
```

Testlar quyidagilarni tekshiradi:
1. Disk yaratish (`mkfs`), `mount`/`unmount` va persistenslik.
2. Rekursiv kataloglar, `cd`, `..`, `rmdir` cheklovlari.
3. Faylga yozish, `append`, 4096 B blok chegarasidan oshish.
4. `12` ta direct va `indirect` bloklar (~80 KB fayl) hamda `rm` dan keyin blok sizib chiqmasligi.
5. `cp`, `mv`, siklik `mv` ni bloklash va inode/blok qayta ishlatilishi.
6. `import` / `export` baytma-bayt mosligi.
7. Xatolik kodlari (`BAD_MAGIC`, `NO_SPACE`, `IS_DIR`, `NOT_FOUND`).

---

## Mavjud Buyruqlar

| Buyruq | Tavsif |
|---|---|
| `mkfs <fayl> [KB]` | Yangi virtual disk yaratish va ulash (standart: `1024 KB`) |
| `mount <fayl>` / `unmount` | Mavjud diskni ulash / xavfsiz uzish |
| `ls [-l] [yo'l]` | Katalog tarkibini ko'rish (`-l` bilan batafsil) |
| `cd <yo'l>` / `pwd` | Ishchi katalogni o'zgartirish / joriy yo'lni ko'rish |
| `mkdir <yo'l>` / `rmdir <yo'l>` | Katalog yaratish / bo'sh katalogni o'chirish |
| `tree [yo'l]` | Katalog daraxtini chizish |
| `touch <yo'l>` | Bo'sh fayl yaratish |
| `write <yo'l> "<matn>"` | Faylga yozish (ustidan yozadi) |
| `append <yo'l> "<matn>"` | Fayl oxiriga matn qo'shish |
| `cat <yo'l>` | Fayl tarkibini o'qish |
| `cp <manba> <manzil>` | Faylni nusxalash |
| `mv <manba> <manzil>` | Fayl/katalogni ko'chirish yoki qayta nomlash |
| `rm <yo'l>` | Faylni o'chirish va bloklarini bo'shatish |
| `stat <yo'l>` | Inode ID, o'lcham, vaqt, **direct/indirect blok raqamlari** |
| `df` | Disk, inode, **ichki fragmentatsiya** va **bo'sh segmentlar** statistikasi |
| `map` | Disk bloklarining vizual xaritasi (`S/i/b/T/#/.`) |
| `import <host> <vfs>` | Haqiqiy kompyuter faylini VFS ichiga yuklash |
| `export <vfs> <host>` | VFS ichidagi faylni kompyuterga chiqarish |
| `demo` | Namoyish uchun tayyor papka/fayllar va fragmentatsiya holatini yaratish |
| `help` / `exit` | Yordam / dasturdan chiqish |

---

## Namuna Sessiya

```text
minifs:(uzilgan)> mkfs disk.img 512
Disk yaratildi va ulandi: disk.img (128 blok = 512 KB)
minifs:/> demo
Demo muhit yaratilmoqda...
Demo tayyor! 'tree', 'df', 'map' va 'stat /docs/readme.txt' buyruqlarini sinab ko'ring.
minifs:/> tree /
/ (inode:0)
|-- docs/ (inode:1)
|   |-- notes.txt (31 B, inode:5)
|   `-- readme.txt (126 B, inode:4)
|-- src/ (inode:2)
|   `-- hello.c (80 B, inode:6)
`-- tmp/ (inode:3)
minifs:/> stat /docs/readme.txt
+-- Inode #4 (/docs/readme.txt) -----------------------------
| Turi           : Fayl (FILE)
| Hajmi          : 126 bayt (Ajratilgan: 4096 bayt, 1 blok)
| Direct bloklar : [0]=#15
| Indirect blok  : (ishlatilmagan)
+--------------------------------------------------------
```
