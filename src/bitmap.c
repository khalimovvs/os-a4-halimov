#include "vfs.h"

/* Berilgan bit indeksining qiymatini qaytaradi (0 = bo'sh, 1 = band) */
int bitmap_get(const uint8_t *bm, uint32_t bit_idx)
{
    if (!bm || bit_idx >= VFS_BLOCK_SIZE * 8U) {
        return 0;
    }
    return (bm[bit_idx / 8U] >> (bit_idx % 8U)) & 1U;
}

/* Berilgan bitni 1 (band) qilib belgilaydi */
void bitmap_set(uint8_t *bm, uint32_t bit_idx)
{
    if (!bm || bit_idx >= VFS_BLOCK_SIZE * 8U) {
        return;
    }
    bm[bit_idx / 8U] |= (uint8_t)(1U << (bit_idx % 8U));
}

/* Berilgan bitni 0 (bo'sh) qilib tozalaydi */
void bitmap_clear(uint8_t *bm, uint32_t bit_idx)
{
    if (!bm || bit_idx >= VFS_BLOCK_SIZE * 8U) {
        return;
    }
    bm[bit_idx / 8U] &= (uint8_t)~(1U << (bit_idx % 8U));
}

/* start_bit dan total_bits gacha birinchi bo'sh (0) bitni topadi, topilmasa -1 */
int32_t bitmap_find_free(const uint8_t *bm, uint32_t start_bit, uint32_t total_bits)
{
    if (!bm || total_bits > VFS_BLOCK_SIZE * 8U) {
        return -1;
    }

    for (uint32_t i = start_bit; i < total_bits; i++) {
        if (!bitmap_get(bm, i)) {
            return (int32_t)i;
        }
    }
    return -1;
}

/* start_bit dan total_bits gacha band qilingan bitlar sonini hisoblaydi */
uint32_t bitmap_count_used(const uint8_t *bm, uint32_t start_bit, uint32_t total_bits)
{
    if (!bm || total_bits > VFS_BLOCK_SIZE * 8U) {
        return 0;
    }

    uint32_t used = 0;
    for (uint32_t i = start_bit; i < total_bits; i++) {
        if (bitmap_get(bm, i)) {
            used++;
        }
    }
    return used;
}
