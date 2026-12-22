/* SPDX-License-Identifier: Apache-2.0 */

#ifndef TRACKER_UI_H_
#define TRACKER_UI_H_

enum tracker_ui_state {
	TRACKER_UI_IDLE, /* LED off. */
	TRACKER_UI_RUN,  /* Continuous blink for 1 s: tracker is in operation. */
	TRACKER_UI_LTE,  /* 2 blinks, repeated for the whole LTE cycle. */
	TRACKER_UI_GNSS, /* 3 blinks, repeated while GNSS runs (moving or still). */
	TRACKER_UI_AWAKE, /* 1 blink, repeated while sampling motion. */
};

int tracker_ui_init(void);
/*
 * Blocks until the signal ends for RUN; returns at once otherwise. Setting the
 * repeating signal that is already shown does not restart it.
 */
void tracker_ui_set_state(enum tracker_ui_state state);

#endif /* TRACKER_UI_H_ */
