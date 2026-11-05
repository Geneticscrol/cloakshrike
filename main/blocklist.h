#pragma once

#include <stdbool.h>
#include <stddef.h>

bool blocklist_match(const char *domain);
size_t blocklist_suffix_count(void);
size_t blocklist_exact_count(void);
