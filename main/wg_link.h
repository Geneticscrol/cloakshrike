#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t wg_link_start(void);
void wg_link_notify_sta(bool up);
