/* SPDX-License-Identifier: Apache-2.0 */

#ifndef TRACKER_GNSS_H_
#define TRACKER_GNSS_H_

#include <stdbool.h>
#include <nrf_modem_gnss.h>

int tracker_gnss_start(int timeout_s);
/*
 * Wait for a valid fix. When should_abort is not NULL it is called repeatedly
 * and must block for a short time itself; returning true ends the wait with
 * -ECANCELED.
 */
int tracker_gnss_wait_for_fix(struct nrf_modem_gnss_pvt_data_frame *pvt, int timeout_s,
			      bool (*should_abort)(void));
void tracker_gnss_stop(void);

#endif /* TRACKER_GNSS_H_ */
