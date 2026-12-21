/*
 * Copyright (c) 2026 Cellular Asset Tracker Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <zephyr/logging/log.h>

#include "tracker_status.h"

LOG_MODULE_REGISTER(tracker_status, LOG_LEVEL_INF);

void tracker_status_set(const char *label)
{
	LOG_INF("STATUS: %s", label);
}
