/* SPDX-License-Identifier: LicenseRef-Nordic-5-Clause */

#ifndef TRACKER_LOCATION_H_
#define TRACKER_LOCATION_H_

#include <stdint.h>
#include <nrf_modem_gnss.h>

struct tracker_location_fix {
	int64_t uptime_ms;
	double latitude;
	double longitude;
	float altitude;
	float accuracy;
	struct nrf_modem_gnss_datetime datetime;
};

#endif /* TRACKER_LOCATION_H_ */
