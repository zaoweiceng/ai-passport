#include "dash_json.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DASH_JSON_MAX_DEPTH 12

typedef struct {
    const char *s;
    int len;
    int pos;
    dash_jtok_t *t;
    int max;
    int n;
} jctx_t;

static void skip_ws(jctx_t *c)
{
    while (c->pos < c->len) {
        char ch = c->s[c->pos];
        if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            c->pos++;
        } else {
            break;
        }
    }
}

static int alloc_tok(jctx_t *c, uint8_t type, int start)
{
    if (c->n >= c->max) return DASH_JSON_ERROR_NOMEM;
    int idx = c->n++;
    c->t[idx].type = type;
    c->t[idx].start = (uint16_t)start;
    c->t[idx].end = (uint16_t)start;
    c->t[idx].size = 0;
    return idx;
}

static int parse_string(jctx_t *c)
{
    if (c->pos >= c->len || c->s[c->pos] != '"') return DASH_JSON_ERROR_INVALID;
    int start = c->pos + 1;
    int idx = alloc_tok(c, DASH_JT_STRING, start);
    if (idx < 0) return idx;
    int i = start;
    while (i < c->len) {
        unsigned char ch = (unsigned char)c->s[i];
        if (ch == '"') {
            c->t[idx].end = (uint16_t)i;
            c->pos = i + 1;
            return idx;
        }
        if (ch < 0x20) return DASH_JSON_ERROR_INVALID;
        if (ch == '\\') {
            if (i + 1 >= c->len) return DASH_JSON_ERROR_INVALID;
            char esc = c->s[i + 1];
            if (esc == 'u') {
                if (i + 5 >= c->len) return DASH_JSON_ERROR_INVALID;
                for (int k = 2; k < 6; k++) {
                    char h = c->s[i + k];
                    bool ok = (h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') ||
                              (h >= 'A' && h <= 'F');
                    if (!ok) return DASH_JSON_ERROR_INVALID;
                }
                i += 6;
            } else if (esc == '"' || esc == '\\' || esc == '/' || esc == 'b' || esc == 'f' ||
                       esc == 'n' || esc == 'r' || esc == 't') {
                i += 2;
            } else {
                return DASH_JSON_ERROR_INVALID;
            }
            continue;
        }
        i++;
    }
    return DASH_JSON_ERROR_INVALID;
}

static int parse_value(jctx_t *c, int depth);

static int parse_container(jctx_t *c, int depth, bool is_object)
{
    int idx = alloc_tok(c, is_object ? DASH_JT_OBJECT : DASH_JT_ARRAY, c->pos);
    if (idx < 0) return idx;
    c->pos++; // consume '{' or '['
    skip_ws(c);
    char close = is_object ? '}' : ']';
    if (c->pos < c->len && c->s[c->pos] == close) {
        c->pos++;
        c->t[idx].end = (uint16_t)c->pos;
        return idx;
    }
    for (;;) {
        skip_ws(c);
        if (is_object) {
            int key = parse_string(c);
            if (key < 0) return key;
            skip_ws(c);
            if (c->pos >= c->len || c->s[c->pos] != ':') return DASH_JSON_ERROR_INVALID;
            c->pos++;
        }
        int child = parse_value(c, depth + 1);
        if (child < 0) return child;
        c->t[idx].size++;
        skip_ws(c);
        if (c->pos >= c->len) return DASH_JSON_ERROR_INVALID;
        char ch = c->s[c->pos];
        if (ch == ',') {
            c->pos++;
            continue;
        }
        if (ch == close) {
            c->pos++;
            c->t[idx].end = (uint16_t)c->pos;
            return idx;
        }
        return DASH_JSON_ERROR_INVALID;
    }
}

static int parse_primitive(jctx_t *c)
{
    int start = c->pos;
    int idx = alloc_tok(c, DASH_JT_PRIMITIVE, start);
    if (idx < 0) return idx;
    while (c->pos < c->len) {
        char ch = c->s[c->pos];
        if (ch == ',' || ch == '}' || ch == ']' || ch == ' ' || ch == '\t' || ch == '\n' ||
            ch == '\r') {
            break;
        }
        c->pos++;
    }
    if (c->pos == start) return DASH_JSON_ERROR_INVALID;
    c->t[idx].end = (uint16_t)c->pos;
    return idx;
}

static int parse_value(jctx_t *c, int depth)
{
    if (depth > DASH_JSON_MAX_DEPTH) return DASH_JSON_ERROR_DEPTH;
    skip_ws(c);
    if (c->pos >= c->len) return DASH_JSON_ERROR_INVALID;
    char ch = c->s[c->pos];
    if (ch == '{') return parse_container(c, depth, true);
    if (ch == '[') return parse_container(c, depth, false);
    if (ch == '"') return parse_string(c);
    return parse_primitive(c);
}

int dash_json_parse(const char *js, int len, dash_jtok_t *tokens, int max_tokens)
{
    if (!js || len <= 0 || !tokens || max_tokens <= 0) return DASH_JSON_ERROR_INVALID;
    jctx_t c = { .s = js, .len = len, .pos = 0, .t = tokens, .max = max_tokens, .n = 0 };
    int root = parse_value(&c, 0);
    if (root < 0) return root;
    skip_ws(&c);
    if (c.pos != c.len) return DASH_JSON_ERROR_INVALID;
    if (c.t[0].type != DASH_JT_OBJECT && c.t[0].type != DASH_JT_ARRAY) {
        return DASH_JSON_ERROR_INVALID;
    }
    return c.n;
}

int dash_json_skip(const dash_jtok_t *tokens, int ntok, int idx)
{
    if (idx < 0 || idx >= ntok) return ntok;
    const dash_jtok_t *t = &tokens[idx];
    if (t->type == DASH_JT_ARRAY) {
        int pos = idx + 1;
        for (int i = 0; i < t->size; i++) pos = dash_json_skip(tokens, ntok, pos);
        return pos;
    }
    if (t->type == DASH_JT_OBJECT) {
        // Object size counts members (key + value pairs).
        int pos = idx + 1;
        for (int i = 0; i < t->size; i++) {
            pos = dash_json_skip(tokens, ntok, pos); // key
            pos = dash_json_skip(tokens, ntok, pos); // value
        }
        return pos;
    }
    return idx + 1;
}

int dash_json_child(const dash_jtok_t *tokens, int ntok, int idx, int n)
{
    if (idx < 0 || idx >= ntok) return -1;
    int pos = idx + 1;
    int count = tokens[idx].size;
    for (int i = 0; i < count; i++) {
        if (i == n) return pos;
        pos = dash_json_skip(tokens, ntok, pos);
    }
    return -1;
}

int dash_json_obj_get(const char *js, const dash_jtok_t *tokens, int ntok, int obj_idx,
                      const char *key)
{
    if (obj_idx < 0 || obj_idx >= ntok || tokens[obj_idx].type != DASH_JT_OBJECT) return -1;
    int pos = obj_idx + 1;
    for (int i = 0; i < tokens[obj_idx].size; i++) {
        int k = pos;
        int v = dash_json_skip(tokens, ntok, k);
        if (k >= ntok || v >= ntok) return -1;
        const dash_jtok_t *kt = &tokens[k];
        size_t klen = strlen(key);
        if (kt->type == DASH_JT_STRING && (int)klen == kt->end - kt->start &&
            memcmp(js + kt->start, key, klen) == 0) {
            return v;
        }
        pos = dash_json_skip(tokens, ntok, v);
    }
    return -1;
}

static size_t utf8_seq_len(unsigned char lead)
{
    if (lead < 0x80) return 1;
    if ((lead & 0xE0) == 0xC0) return 2;
    if ((lead & 0xF0) == 0xE0) return 3;
    if ((lead & 0xF8) == 0xF0) return 4;
    return 1;
}

static int hex_val(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool dash_json_strcpy(const char *js, const dash_jtok_t *tok, char *out, size_t cap,
                      bool *truncated)
{
    if (truncated) *truncated = false;
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!tok || tok->type != DASH_JT_STRING) return false;
    size_t w = 0;
    int i = tok->start;
    int end = tok->end;
    bool ok = true;
    while (i < end) {
        char tmp[4];
        size_t n = 0;
        unsigned char ch = (unsigned char)js[i];
        if (ch == '\\') {
            if (i + 1 >= end) return false;
            char esc = js[i + 1];
            switch (esc) {
                case '"': tmp[0] = '"'; n = 1; i += 2; break;
                case '\\': tmp[0] = '\\'; n = 1; i += 2; break;
                case '/': tmp[0] = '/'; n = 1; i += 2; break;
                case 'b': tmp[0] = '\b'; n = 1; i += 2; break;
                case 'f': tmp[0] = '\f'; n = 1; i += 2; break;
                case 'n': tmp[0] = '\n'; n = 1; i += 2; break;
                case 'r': tmp[0] = '\r'; n = 1; i += 2; break;
                case 't': tmp[0] = '\t'; n = 1; i += 2; break;
                case 'u': {
                    if (i + 6 > end) return false;
                    uint32_t cp = 0;
                    for (int k = 2; k < 6; k++) {
                        int hv = hex_val(js[i + k]);
                        if (hv < 0) return false;
                        cp = (cp << 4) | (uint32_t)hv;
                    }
                    i += 6;
                    if (cp < 0x80) {
                        tmp[0] = (char)cp;
                        n = 1;
                    } else if (cp < 0x800) {
                        tmp[0] = (char)(0xC0 | (cp >> 6));
                        tmp[1] = (char)(0x80 | (cp & 0x3F));
                        n = 2;
                    } else {
                        tmp[0] = (char)(0xE0 | (cp >> 12));
                        tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        tmp[2] = (char)(0x80 | (cp & 0x3F));
                        n = 3;
                    }
                    break;
                }
                default: ok = false; return false;
            }
        } else {
            n = utf8_seq_len(ch);
            if (i + (int)n > end) n = (size_t)(end - i);
            memcpy(tmp, js + i, n);
            i += (int)n;
        }
        if (w + n + 1 > cap) {
            if (truncated) *truncated = true;
            break;
        }
        memcpy(out + w, tmp, n);
        w += n;
    }
    out[w] = '\0';
    return ok;
}

bool dash_json_number(const char *js, const dash_jtok_t *tok, double *out)
{
    if (!tok || tok->type != DASH_JT_PRIMITIVE) return false;
    int len = tok->end - tok->start;
    if (len <= 0 || len >= 24) return false;
    char buf[24];
    memcpy(buf, js + tok->start, (size_t)len);
    buf[len] = '\0';
    char *endp = NULL;
    double v = strtod(buf, &endp);
    if (endp != buf + len || !isfinite(v)) return false;
    *out = v;
    return true;
}

bool dash_json_bool(const char *js, const dash_jtok_t *tok, bool *out)
{
    if (!tok || tok->type != DASH_JT_PRIMITIVE) return false;
    int len = tok->end - tok->start;
    if (len == 4 && memcmp(js + tok->start, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (len == 5 && memcmp(js + tok->start, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}
