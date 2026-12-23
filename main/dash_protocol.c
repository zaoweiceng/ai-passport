#include "dash_protocol.h"

#include <string.h>

uint16_t dash_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; bit++) {
            if (crc & 0x8000u) {
                crc = (uint16_t)((crc << 1) ^ 0x1021u);
            } else {
                crc = (uint16_t)(crc << 1);
            }
        }
    }
    return crc;
}

uint32_t dash_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

uint32_t dash_crc32(const uint8_t *data, size_t len)
{
    return dash_crc32_update(0, data, len);
}

void dash_frame_parser_init(dash_frame_parser_t *parser)
{
    memset(parser, 0, sizeof(*parser));
}

void dash_frame_parser_reset(dash_frame_parser_t *parser)
{
    parser->len = 0;
}

static void parser_discard(dash_frame_parser_t *parser, uint32_t count)
{
    if (count >= parser->len) {
        parser->bytes_discarded += parser->len;
        parser->len = 0;
        return;
    }
    memmove(parser->buf, parser->buf + count, parser->len - count);
    parser->len -= count;
    parser->bytes_discarded += count;
}

// Drop bytes in front of the buffer until it starts with a plausible frame prefix.
static void parser_resync(dash_frame_parser_t *parser)
{
    while (parser->len > 0) {
        if (parser->buf[0] != DASH_FRAME_MAGIC0) {
            // Find the next magic0 and drop everything before it.
            uint32_t next = 1;
            while (next < parser->len && parser->buf[next] != DASH_FRAME_MAGIC0) next++;
            parser_discard(parser, next);
            continue;
        }
        if (parser->len == 1) return;
        if (parser->buf[1] != DASH_FRAME_MAGIC1) {
            parser_discard(parser, 1);
            continue;
        }
        return;
    }
}

size_t dash_frame_parser_feed(dash_frame_parser_t *parser, const uint8_t *data, size_t len,
                              dash_frame_cb_t cb, void *user)
{
    size_t consumed = 0;
    while (consumed < len) {
        // Make room: if the buffer is full without a complete frame, drop one byte.
        if (parser->len == sizeof(parser->buf)) {
            parser_discard(parser, 1);
            parser_resync(parser);
        }
        size_t space = sizeof(parser->buf) - parser->len;
        size_t chunk = len - consumed;
        if (chunk > space) chunk = space;
        memcpy(parser->buf + parser->len, data + consumed, chunk);
        parser->len += (uint32_t)chunk;
        consumed += chunk;

        bool progress = true;
        while (progress) {
            progress = false;
            parser_resync(parser);
            if (parser->len < DASH_FRAME_HEADER_LEN) break;
            uint8_t version = parser->buf[2];
            uint16_t plen = (uint16_t)parser->buf[5] | ((uint16_t)parser->buf[6] << 8);
            if (version != DASH_PROTO_VERSION || plen > DASH_MAX_PAYLOAD) {
                parser_discard(parser, 1);
                parser->frames_dropped++;
                progress = true;
                continue;
            }
            uint32_t total = DASH_FRAME_OVERHEAD + plen;
            if (parser->len < total) break;
            uint16_t wire_crc = (uint16_t)parser->buf[7 + plen] |
                                ((uint16_t)parser->buf[8 + plen] << 8);
            uint16_t calc_crc = dash_crc16(parser->buf + 2, (size_t)plen + 5u);
            if (wire_crc != calc_crc) {
                parser_discard(parser, 1);
                parser->frames_dropped++;
                progress = true;
                continue;
            }
            dash_frame_t frame = {
                .type = parser->buf[3],
                .seq = parser->buf[4],
                .len = plen,
                .payload = parser->buf + DASH_FRAME_HEADER_LEN,
            };
            parser->frames_ok++;
            // The payload pointer is only valid inside the callback: it must copy
            // what it needs before returning.
            bool keep_going = cb ? cb(&frame, user) : true;
            uint32_t remaining = parser->len - total;
            memmove(parser->buf, parser->buf + total, remaining);
            parser->len = remaining;
            if (!keep_going) {
                return consumed;
            }
            progress = true;
        }
    }
    return consumed;
}

size_t dash_frame_encode(uint8_t type, uint8_t seq, const uint8_t *payload, uint16_t len,
                         uint8_t *out, size_t cap)
{
    if (len > DASH_MAX_PAYLOAD || cap < (size_t)len + DASH_FRAME_OVERHEAD) return 0;
    out[0] = DASH_FRAME_MAGIC0;
    out[1] = DASH_FRAME_MAGIC1;
    out[2] = DASH_PROTO_VERSION;
    out[3] = type;
    out[4] = seq;
    out[5] = (uint8_t)(len & 0xFFu);
    out[6] = (uint8_t)(len >> 8);
    if (len && payload) memcpy(out + DASH_FRAME_HEADER_LEN, payload, len);
    uint16_t crc = dash_crc16(out + 2, (size_t)len + 5u);
    out[DASH_FRAME_HEADER_LEN + len] = (uint8_t)(crc & 0xFFu);
    out[DASH_FRAME_HEADER_LEN + len + 1] = (uint8_t)(crc >> 8);
    return (size_t)len + DASH_FRAME_OVERHEAD;
}
