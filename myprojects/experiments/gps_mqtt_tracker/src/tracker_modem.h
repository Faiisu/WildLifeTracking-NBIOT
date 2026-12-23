/* SPDX-License-Identifier: LicenseRef-Nordic-5-Clause */

#ifndef TRACKER_MODEM_H_
#define TRACKER_MODEM_H_

#include <zephyr/kernel.h>

int tracker_modem_init(void);
int tracker_modem_connect(k_timeout_t timeout);
void tracker_modem_shutdown(void);

#endif /* TRACKER_MODEM_H_ */
