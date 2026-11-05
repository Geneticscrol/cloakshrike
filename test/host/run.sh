#!/bin/sh
# Builds and runs the host unit tests without make. Same flags as the Makefile.
set -e
cd "$(dirname "$0")"
CC=${CC:-cc}
FLAGS="-std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -I../../main"
$CC $FLAGS -o test_form test_form.c ../../main/form.c
$CC $FLAGS -o test_pkt_filter test_pkt_filter.c ../../main/pkt_filter.c
$CC $FLAGS -o test_auth_core test_auth_core.c ../../main/auth_core.c
$CC $FLAGS -o test_wg_health test_wg_health.c
for t in test_form test_pkt_filter test_auth_core test_wg_health; do ./$t; done
# Needs cJSON from ESP-IDF; skipped when IDF_PATH is not set.
if [ -n "$IDF_PATH" ] && [ -f "$IDF_PATH/components/json/cJSON/cJSON.c" ]; then
    $CC $FLAGS -I"$IDF_PATH/components/json/cJSON" -o test_json_escape test_json_escape.c \
        "$IDF_PATH/components/json/cJSON/cJSON.c" -lm
    ./test_json_escape
else
    echo "json_escape      skipped (set IDF_PATH)"
fi
