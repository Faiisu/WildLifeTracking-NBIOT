/* SPDX-License-Identifier: Apache-2.0 */

#ifndef TRACKER_MODEM_H_
#define TRACKER_MODEM_H_

#include <stdbool.h>
#include <zephyr/kernel.h>

#include "tracker_cell.h"

int tracker_modem_init(void);
bool tracker_modem_is_initialized(void);
int tracker_modem_activate_gnss(void);
int tracker_modem_connect(k_timeout_t timeout);
int tracker_modem_measure_cells(struct tracker_cell_report *out, k_timeout_t timeout);
void tracker_modem_ensure_radios_off(void);
void tracker_modem_shutdown(void);

#endif /* TRACKER_MODEM_H_ */
