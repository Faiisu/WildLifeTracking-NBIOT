/* SPDX-License-Identifier: LicenseRef-Nordic-5-Clause */

#ifndef TRACKER_POWER_H_
#define TRACKER_POWER_H_

#include <stdint.h>

#include <zephyr/toolchain.h>

/*
 * Inspect reset cause and LIS2DH12 INT1, suspend external flash, and handle
 * intermediate multi-hop System OFF wakes before the modem or GNSS is started.
 *
 * Does not return when an intermediate sleep hop is still pending; instead it
 * re-arms the next LIS2DH12 FIFO chunk and re-enters System OFF immediately.
 * Returns when a full GNSS + LTE + MQTT cycle should run.
 */
void tracker_power_boot_or_continue_sleep(void);

/*
 * Arm the LIS2DH12 FIFO watermark timer for sleep_seconds (chunked across
 * <=32 s hops when >32 s) and optional MODE button (sw0), flush logs, suspend
 * console UART if active, and enter nRF9160 System OFF.
 *
 * Never returns. When the timer cannot be armed, the board sleeps in System ON
 * for sleep_seconds and reboots, because MODE alone would strand an unattended
 * tracker. Shut the modem down before calling.
 */
FUNC_NORETURN void tracker_power_enter_system_off(uint16_t sleep_seconds);

#endif /* TRACKER_POWER_H_ */
