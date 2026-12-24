#include "slcan.h"

#include <string.h>

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool parse_frame(const char *line, size_t len, uint16_t *id, uint8_t data[8])
{
    if (len != 21 || line[4] != '8')
        return false;
    for (size_t i = 1; i < len; i++)
        if (hex(line[i]) < 0)
            return false;
    *id = (uint16_t)(hex(line[1]) << 8 | hex(line[2]) << 4 | hex(line[3]));
    for (unsigned i = 0; i < 8; i++)
        data[i] = (uint8_t)(hex(line[5 + 2 * i]) << 4 | hex(line[6 + 2 * i]));
    return true;
}

bool slcan_feed(slcan_t *s, uint8_t byte, uint16_t *id, uint8_t data[8],
                char reply[8], size_t *reply_len)
{
    *reply_len = 0;
    if (byte != '\r') {
        if (byte == '\n')
            return false;
        if (s->len < sizeof s->line)
            s->line[s->len] = (char)byte;
        if (s->len <= sizeof s->line)
            s->len++; /* one past the end marks an overlong line */
        return false;
    }

    size_t len = s->len;
    s->len = 0;
    if (len == 0 || len > sizeof s->line)
        return false;

    const char *ok = "\r";
    bool frame = false;
    switch (s->line[0]) {
    case 'O': case 'L': s->open = true; break;
    case 'C': s->open = false; break;
    case 'S': break;          /* the bit rate comes from config/ */
    case 'V': ok = "V0101\r"; break;
    case 'N': ok = "NA2C1\r"; break;
    case 'F': ok = "F00\r"; break;
    case 't':
        frame = parse_frame(s->line, len, id, data);
        ok = frame ? "z\r" : "\a";
        break;
    default: ok = "\a"; break;
    }
    *reply_len = strlen(ok);
    memcpy(reply, ok, *reply_len);
    return frame;
}

void slcan_encode(uint16_t id, const uint8_t data[8], char out[SLCAN_FRAME_LEN])
{
    static const char digits[] = "0123456789ABCDEF";
    out[0] = 't';
    out[1] = digits[id >> 8 & 0xF];
    out[2] = digits[id >> 4 & 0xF];
    out[3] = digits[id & 0xF];
    out[4] = '8';
    for (unsigned i = 0; i < 8; i++) {
        out[5 + 2 * i] = digits[data[i] >> 4];
        out[6 + 2 * i] = digits[data[i] & 0xF];
    }
    out[21] = '\r';
}
