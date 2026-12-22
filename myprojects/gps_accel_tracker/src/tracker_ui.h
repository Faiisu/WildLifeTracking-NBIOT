/* SPDX-License-Identifier: Apache-2.0 */

#ifndef TRACKER_UI_H_
#define TRACKER_UI_H_

enum tracker_ui_state {
	TRACKER_UI_IDLE, /* LED off. */
	TRACKER_UI_RUN,  /* Continuous blink for 1 s: tracker is in operation. */
	TRACKER_UI_LTE,  /* 2 blinks once, before LTE starts (still mode). */
	TRACKER_UI_GNSS, /* 3 blinks, repeated while GNSS runs (moving or still). */
};

int tracker_ui_init(void);
/* Blocks until the signal ends for RUN and LTE; returns at once otherwise. */
void tracker_ui_set_state(enum tracker_ui_state state);

#endif /* TRACKER_UI_H_ */
