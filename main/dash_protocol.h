// dash_protocol.h - framed byte-stream protocol shared by USB serial and BLE.
//
// Frame layout (little-endian):
//   [0] 0xAA  [1] 0x55  [2] version(1)  [3] type(1)  [4] seq(1)
//   [5..6] payload length (u16)  [7 .. 7+len-1] payload  [..] CRC16-CCITT (u16)
// CRC covers bytes [2 .. 7+len-1] (version through payload), poly 0x1021, init 0xFFFF.
//
// The parser is a resynchronising stream parser: console log text and noise on the
// shared USB Serial/JTAG port are skipped until a valid header + length + CRC appears.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DASH_PROTO_VERSION 1
#define DASH_FRAME_MAGIC0 0xAAu
#define DASH_FRAME_MAGIC1 0x55u
#define DASH_FRAME_HEADER_LEN 7u
#define DASH_FRAME_OVERHEAD (DASH_FRAME_HEADER_LEN + 2u)
#define DASH_MAX_PAYLOAD 6144u
#define DASH_FRAME_BUF_SIZE (DASH_FRAME_OVERHEAD + DASH_MAX_PAYLOAD)

typedef enum {
    DASH_FRAME_JSON = 1,       // UTF-8 JSON control message
    DASH_FRAME_ASSET_DATA = 2, // binary sticker chunk: u32 offset (LE) + raw bytes
} dash_frame_type_t;

typedef struct {
    uint8_t type;
    uint8_t seq;
    uint16_t len;
    const uint8_t *payload;
} dash_frame_t;

typedef struct {
    uint8_t buf[DASH_FRAME_BUF_SIZE];
    uint32_t len;
    uint32_t frames_ok;
    uint32_t frames_dropped;
    uint32_t bytes_discarded;
} dash_frame_parser_t;

// Return true to continue parsing more frames in the same feed call.
typedef bool (*dash_frame_cb_t)(const dash_frame_t *frame, void *user);

uint16_t dash_crc16(const uint8_t *data, size_t len);
uint32_t dash_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t dash_crc32(const uint8_t *data, size_t len);

void dash_frame_parser_init(dash_frame_parser_t *parser);
size_t dash_frame_parser_feed(dash_frame_parser_t *parser, const uint8_t *data, size_t len,
                              dash_frame_cb_t cb, void *user);
void dash_frame_parser_reset(dash_frame_parser_t *parser);

// Encode one frame into out. Returns total bytes, or 0 when cap is too small or len is too large.
size_t dash_frame_encode(uint8_t type, uint8_t seq, const uint8_t *payload, uint16_t len,
                         uint8_t *out, size_t cap);

#ifdef __cplusplus
}
#endif
