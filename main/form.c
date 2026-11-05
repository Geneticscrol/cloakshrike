#include "form.h"

#include <string.h>

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int form_decode(char *s, size_t len)
{
    size_t r = 0;
    size_t w = 0;
    while (r < len) {
        char c = s[r];
        if (c == '+') {
            s[w++] = ' ';
            r++;
        } else if (c == '%' && r + 2 < len && hex_nibble(s[r + 1]) >= 0 && hex_nibble(s[r + 2]) >= 0) {
            char v = (char)((hex_nibble(s[r + 1]) << 4) | hex_nibble(s[r + 2]));
            if (v == '\0') {
                return -1;
            }
            s[w++] = v;
            r += 3;
        } else {
            s[w++] = c;
            r++;
        }
    }
    s[w] = '\0';
    return (int)w;
}

static int decode_into(const char *src, size_t len, char *out, size_t out_len);

/* Walk the raw body pair by pair. Calls back with raw (still encoded) slices. */
typedef struct {
    const char *key;
    size_t key_len;
    const char *val; /* NULL when the pair has no '=' */
    size_t val_len;
} pair_t;

static const char *next_pair(const char *p, pair_t *out)
{
    const char *end = strchr(p, '&');
    if (!end) {
        end = p + strlen(p);
    }
    const char *eq = memchr(p, '=', (size_t)(end - p));
    out->key = p;
    if (eq) {
        out->key_len = (size_t)(eq - p);
        out->val = eq + 1;
        out->val_len = (size_t)(end - eq - 1);
    } else {
        out->key_len = (size_t)(end - p);
        out->val = NULL;
        out->val_len = 0;
    }
    return *end ? end + 1 : NULL;
}

/* Compare an encoded key slice with a plain key, decoding the slice first. */
static bool key_matches(const pair_t *pr, const char *key)
{
    char buf[64];
    if (pr->key_len == 0) {
        return false;
    }
    int n = decode_into(pr->key, pr->key_len, buf, sizeof(buf));
    return n >= 0 && strcmp(buf, key) == 0;
}

/* Decode an encoded slice into out. Never writes past out_len. */
static int decode_into(const char *src, size_t len, char *out, size_t out_len)
{
    size_t w = 0;
    for (size_t i = 0; i < len;) {
        char c = src[i];
        if (w + 1 >= out_len) {
            return FORM_TOO_LONG;
        }
        if (c == '+') {
            out[w++] = ' ';
            i++;
        } else if (c == '%' && i + 2 < len && hex_nibble(src[i + 1]) >= 0 && hex_nibble(src[i + 2]) >= 0) {
            char v = (char)((hex_nibble(src[i + 1]) << 4) | hex_nibble(src[i + 2]));
            if (v == '\0') {
                return FORM_BAD;
            }
            out[w++] = v;
            i += 3;
        } else {
            out[w++] = c;
            i++;
        }
    }
    out[w] = '\0';
    return (int)w;
}

int form_get(const char *body, const char *key, char *out, size_t out_len)
{
    if (!body || !key || !out || out_len == 0) {
        return FORM_MISSING;
    }
    const char *p = body;
    while (p && *p) {
        pair_t pr;
        p = next_pair(p, &pr);
        if (!key_matches(&pr, key)) {
            continue;
        }
        return decode_into(pr.val, pr.val ? pr.val_len : 0, out, out_len);
    }
    return FORM_MISSING;
}

bool form_has(const char *body, const char *key)
{
    const char *p = body;
    while (p && *p) {
        pair_t pr;
        p = next_pair(p, &pr);
        if (key_matches(&pr, key)) {
            return true;
        }
    }
    return false;
}
