/* The status JSON is built with cJSON. This checks that hostile SSIDs and
   domains come out as escaped JSON strings and parse back unchanged. */
#include <stdlib.h>
#include "cJSON.h"
#include "check.h"

int main(void)
{
    const char *nasty[] = {
        "</script><script>alert(1)</script>",
        "quote\" backslash\\ slash/",
        "ctrl\x01\x1f tab\t nl\n",
        "unicode \xC3\xA9 \xF0\x9F\x94\x91",
        "a&b=c+d%20",
    };
    for (size_t i = 0; i < sizeof(nasty) / sizeof(nasty[0]); i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "ap_ssid", nasty[i]);
        char *txt = cJSON_PrintUnformatted(o);
        CHECK(txt != NULL);
        /* No raw quote or control byte can end the string early. */
        for (const char *p = txt; *p; p++) {
            CHECK((unsigned char)*p >= 0x20);
        }
        cJSON *back = cJSON_Parse(txt);
        CHECK(back != NULL);
        cJSON *v = cJSON_GetObjectItemCaseSensitive(back, "ap_ssid");
        CHECK(cJSON_IsString(v));
        CHECK_STR(v->valuestring, nasty[i]);
        cJSON_Delete(back);
        cJSON_Delete(o);
        free(txt);
    }
    TEST_MAIN_END("json_escape");
}
