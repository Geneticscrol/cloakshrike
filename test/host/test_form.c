#include "check.h"
#include "form.h"

/* Percent-encodes s the way a browser encodes a form field. */
static void encode(const char *s, char *out)
{
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
            *p == '-' || *p == '_' || *p == '.' || *p == '*') {
            *out++ = (char)*p;
        } else if (*p == ' ') {
            *out++ = '+';
        } else {
            *out++ = '%';
            *out++ = hex[*p >> 4];
            *out++ = hex[*p & 15];
        }
    }
    *out = '\0';
}

int main(void)
{
    char out[128];
    char body[512];
    char enc[256];

    /* The password from the bug report: &, =, +, %, spaces and unicode. */
    const char *pw = "p&ss=w+rd 100% \xC3\xA9t\xC3\xA9 \xE2\x9C\x93 \xF0\x9F\x94\x91";
    encode(pw, enc);
    snprintf(body, sizeof(body), "ssid=Hotel+Wi-Fi&pass=%s&extra=1", enc);
    CHECK(form_get(body, "pass", out, sizeof(out)) == (int)strlen(pw));
    CHECK_STR(out, pw);
    CHECK(form_get(body, "ssid", out, sizeof(out)) == 11);
    CHECK_STR(out, "Hotel Wi-Fi");
    CHECK(form_get(body, "extra", out, sizeof(out)) == 1);
    CHECK_STR(out, "1");

    /* Same password as the first field and as the last field. */
    snprintf(body, sizeof(body), "pass=%s", enc);
    CHECK(form_get(body, "pass", out, sizeof(out)) > 0);
    CHECK_STR(out, pw);

    /* '+' is a space; an encoded plus stays a plus. */
    CHECK(form_get("a=1+2%2B3", "a", out, sizeof(out)) == 5);
    CHECK_STR(out, "1 2+3");

    /* Lower-case hex. */
    CHECK(form_get("a=%c3%a9", "a", out, sizeof(out)) == 2);
    CHECK_STR(out, "\xC3\xA9");

    /* A '%' without two hex digits stays literal. */
    CHECK(form_get("a=50%&b=%zz%4", "a", out, sizeof(out)) == 3);
    CHECK_STR(out, "50%");
    CHECK(form_get("a=50%&b=%zz%4", "b", out, sizeof(out)) == 5);
    CHECK_STR(out, "%zz%4");

    /* Splitting happens before decoding: an encoded & or = does not split. */
    CHECK(form_get("x=a%26b%3Dc&y=2", "x", out, sizeof(out)) == 5);
    CHECK_STR(out, "a&b=c");
    CHECK(form_get("x=a%26y%3D9&y=2", "y", out, sizeof(out)) == 1);
    CHECK_STR(out, "2");

    /* Only the first '=' separates key and value. */
    CHECK(form_get("k=a=b", "k", out, sizeof(out)) == 3);
    CHECK_STR(out, "a=b");

    /* Keys are decoded too, and must match exactly. */
    CHECK(form_get("my+key=v&my%20key2=w", "my key", out, sizeof(out)) == 1);
    CHECK_STR(out, "v");
    CHECK(form_get("passx=1&pass=2", "pass", out, sizeof(out)) == 1);
    CHECK_STR(out, "2");
    CHECK(form_get("xpass=1", "pass", out, sizeof(out)) == FORM_MISSING);

    /* Missing, empty, value-less, first match wins. */
    CHECK(form_get("a=1", "b", out, sizeof(out)) == FORM_MISSING);
    CHECK(form_get("", "a", out, sizeof(out)) == FORM_MISSING);
    CHECK(form_get("a=", "a", out, sizeof(out)) == 0);
    CHECK_STR(out, "");
    CHECK(form_get("a", "a", out, sizeof(out)) == 0);
    CHECK(form_get("a=1&a=2", "a", out, sizeof(out)) == 1);
    CHECK_STR(out, "1");
    CHECK(form_get("&&a=1&", "a", out, sizeof(out)) == 1);

    /* A decoded NUL is refused rather than truncating the value. */
    CHECK(form_get("a=ab%00cd", "a", out, sizeof(out)) == FORM_BAD);

    /* Too long for the buffer: refused, never truncated. */
    char small[4];
    CHECK(form_get("a=abcd", "a", small, sizeof(small)) == FORM_TOO_LONG);
    CHECK(form_get("a=abc", "a", small, sizeof(small)) == 3);
    CHECK_STR(small, "abc");
    CHECK(form_get("a=%41%42%43", "a", small, sizeof(small)) == 3);
    CHECK_STR(small, "ABC");

    /* form_has for checkboxes. */
    CHECK(form_has("block=1&kill=1", "kill"));
    CHECK(form_has("kill", "kill"));
    CHECK(!form_has("killer=1", "kill"));
    CHECK(!form_has("block=1", "kill"));

    /* A WireGuard config pasted in a textarea: base64 '=' and '+' survive. */
    const char *wg = "[Interface]\r\nPrivateKey = AB+cd/ef==\r\nAddress = 10.8.0.2/32\r\n";
    encode(wg, enc);
    snprintf(body, sizeof(body), "enabled=1&config=%s", enc);
    char big[256];
    CHECK(form_get(body, "config", big, sizeof(big)) == (int)strlen(wg));
    CHECK_STR(big, wg);

    /* form_decode directly. */
    char d[] = "a+b%20c%2";
    CHECK(form_decode(d, strlen(d)) == 7);
    CHECK_STR(d, "a b c%2");

    TEST_MAIN_END("form");
}
