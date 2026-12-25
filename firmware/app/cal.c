#include "cal.h"

#include <math.h>
#include <string.h>

uint32_t crc32(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void cal_defaults(cal_image_t *img, const char *car)
{
    memset(img, 0, sizeof *img);
    img->magic = CAL_MAGIC;
    img->version = CAL_VERSION;
    img->size = sizeof *img;
    strncpy(img->car, car, sizeof img->car - 1);
    for (unsigned i = 0; i < CAL_CHANNELS; i++) {
        cal_channel_t *c = &img->ch[i];
        c->count_size = 1.0f;
        memcpy(c->name, "Analog 1", 8);
        if (i >= 9)
            c->name[8] = (char)('1' + i - 10);
        else
            c->name[7] = (char)('1' + i);
        memcpy(c->unit, "mV", 2);
    }
    cal_seal(img);
}

void cal_seal(cal_image_t *img)
{
    img->crc = crc32(img, offsetof(cal_image_t, crc));
}

bool cal_intact(const cal_image_t *img)
{
    return img->magic == CAL_MAGIC && img->version == CAL_VERSION &&
           img->size == sizeof *img &&
           img->crc == crc32(img, offsetof(cal_image_t, crc));
}

bool cal_sane(const cal_image_t *img)
{
    for (unsigned i = 0; i < CAL_CHANNELS; i++) {
        const cal_channel_t *c = &img->ch[i];
        if (c->type > CAL_TABLE)
            return false;
        if (!isfinite(c->count_size) || c->count_size <= 0.0f)
            return false;
        if ((c->flags & CAL_FLAG_LIMITS) && !(c->lo_mv < c->hi_mv))
            return false;
        if (c->type == CAL_LINEAR && !(isfinite(c->gain) && isfinite(c->offset)))
            return false;
        if (c->type == CAL_TABLE) {
            if (c->points < 2 || c->points > CAL_POINTS)
                return false;
            for (unsigned k = 0; k < c->points; k++) {
                if (!isfinite(c->mv[k]) || !isfinite(c->value[k]))
                    return false;
                if (k && !(c->mv[k] > c->mv[k - 1]))
                    return false;
            }
        }
    }
    return true;
}

bool cal_apply(const cal_channel_t *c, float mv, float *value)
{
    if (c->type == CAL_LINEAR) {
        *value = c->gain * mv + c->offset;
        return true;
    }
    if (c->type == CAL_TABLE) {
        unsigned last = c->points - 1u;
        if (mv < c->mv[0]) {
            *value = c->value[0];
            return false;
        }
        if (mv > c->mv[last]) {
            *value = c->value[last];
            return false;
        }
        unsigned k = 1;
        while (k < last && mv > c->mv[k])
            k++;
        float t = (mv - c->mv[k - 1]) / (c->mv[k] - c->mv[k - 1]);
        *value = c->value[k - 1] + t * (c->value[k] - c->value[k - 1]);
        return true;
    }
    *value = mv;
    return true;
}

bool cal_to_counts(const cal_channel_t *c, float value, int16_t *counts)
{
    float n = roundf(value / c->count_size);
    /* INT16_MIN is reserved for VALUE_INVALID. */
    if (!(n >= -32767.0f)) {
        *counts = -32767;
        return false;
    }
    if (n > 32767.0f) {
        *counts = 32767;
        return false;
    }
    *counts = (int16_t)n;
    return true;
}
