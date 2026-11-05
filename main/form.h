#pragma once

/*
 * application/x-www-form-urlencoded parsing.
 * The body is split on '&' first, then each pair on its first '=', and only
 * then are the key and the value decoded ('+' to space, %XX to a byte).
 * An encoded '&' or '=' inside a value therefore stays part of that value.
 */

#include <stdbool.h>
#include <stddef.h>

/* Decode in place. Returns the decoded length. A '%' not followed by two hex
   digits is kept as a literal '%'. Decoded NUL bytes are rejected (returns -1). */
int form_decode(char *s, size_t len);

/*
 * Copy the decoded value of the first field named key into out.
 * Returns the value length, FORM_MISSING if the field is absent,
 * FORM_TOO_LONG if it does not fit in out (out_len includes the NUL),
 * or FORM_BAD if it decodes to a NUL byte.
 */
#define FORM_MISSING (-1)
#define FORM_TOO_LONG (-2)
#define FORM_BAD (-3)
int form_get(const char *body, const char *key, char *out, size_t out_len);

/* True when a field named key is present, with or without a value. */
bool form_has(const char *body, const char *key);
