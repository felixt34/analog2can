#include "cal_store.h"

#include <string.h>

#include "bsp.h"

/* The flash is copied to RAM before it is checked, so every read happens in
 * one place. */
static cal_image_t scratch;

static bool read_valid(unsigned area, cal_image_t *out)
{
    memcpy(out, bsp_store_area(area), sizeof *out);
    return cal_intact(out) && cal_sane(out);
}

static bool blank(unsigned area)
{
    const uint8_t *p = bsp_store_area(area);
    for (size_t i = 0; i < sizeof(cal_image_t); i++)
        if (p[i] != 0xFF)
            return false;
    return true;
}

/* Area holding the newest valid copy, or -1. */
static int newest(uint32_t *sequence)
{
    int best = -1;
    for (unsigned area = 0; area < 2; area++) {
        if (!read_valid(area, &scratch))
            continue;
        /* Signed difference, so that a counter wrap is harmless. */
        if (best < 0 || (int32_t)(scratch.sequence - *sequence) > 0) {
            best = (int)area;
            *sequence = scratch.sequence;
        }
    }
    return best;
}

cal_store_result_t cal_store_load(cal_image_t *img, const char *car)
{
    uint32_t sequence = 0;
    int area = newest(&sequence);
    if (area >= 0 && read_valid((unsigned)area, img))
        return CAL_STORE_OK;
    cal_defaults(img, car);
    return blank(0) && blank(1) ? CAL_STORE_BLANK : CAL_STORE_DAMAGED;
}

bool cal_store_save(cal_image_t *img)
{
    uint32_t sequence = 0;
    int current = newest(&sequence);
    unsigned target = current == 0 ? 1u : 0u;

    img->sequence = sequence + 1u;
    cal_seal(img);
    if (!bsp_store_erase(target))
        return false;
    if (!bsp_store_write(target, (const uint8_t *)img, sizeof *img))
        return false;
    return read_valid(target, &scratch) && scratch.sequence == img->sequence;
}
