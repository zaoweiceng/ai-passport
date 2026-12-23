// dash_json.h - tiny allocation-free JSON tokenizer for device-side messages.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DASH_JT_UNDEF = 0,
    DASH_JT_OBJECT = 1,
    DASH_JT_ARRAY = 2,
    DASH_JT_STRING = 3,
    DASH_JT_PRIMITIVE = 4,
} dash_jt_t;

typedef struct {
    uint16_t start; // offset of first char (inside quotes for strings)
    uint16_t end;   // offset one past last char
    uint16_t size;  // immediate child count for objects/arrays
    uint8_t type;
    uint8_t reserved;
} dash_jtok_t;

#define DASH_JSON_ERROR_INVALID (-1)
#define DASH_JSON_ERROR_NOMEM (-2)
#define DASH_JSON_ERROR_DEPTH (-3)

// Returns the number of tokens written (>=1) or a negative DASH_JSON_ERROR_*.
int dash_json_parse(const char *js, int len, dash_jtok_t *tokens, int max_tokens);

// Index of the first token after the subtree rooted at idx.
int dash_json_skip(const dash_jtok_t *tokens, int ntok, int idx);

// Value token index for key in the object at obj_idx, or -1.
int dash_json_obj_get(const char *js, const dash_jtok_t *tokens, int ntok, int obj_idx,
                      const char *key);

// Element token index of array/object child number n (0-based), or -1.
int dash_json_child(const dash_jtok_t *tokens, int ntok, int idx, int n);

// Decode a string token into out (NUL terminated). Truncates on a UTF-8 boundary if
// the value does not fit. Returns false on malformed escape; *truncated reports clipping.
bool dash_json_strcpy(const char *js, const dash_jtok_t *tok, char *out, size_t cap,
                      bool *truncated);

// Parse a primitive token as a finite double. Returns true on success.
bool dash_json_number(const char *js, const dash_jtok_t *tok, double *out);
bool dash_json_bool(const char *js, const dash_jtok_t *tok, bool *out);

#ifdef __cplusplus
}
#endif
