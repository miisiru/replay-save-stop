#pragma once

/* What the overlay panel needs from the rest of the plugin. */
struct OverlayActions {
	/* Seconds currently held in the replay buffer (estimate), and the
	 * configured maximum. Both 0 when the buffer is not running. */
	int (*bufferedSeconds)();
	int (*maxSeconds)();
	/* Save the last `seconds` (0 = whole buffer). */
	void (*save)(int seconds);
	void (*saveAndStop)();
	void (*startBuffer)();
};

/* Opens the replay panel, or closes it if it is already open. */
void overlay_toggle(const OverlayActions &actions);
void overlay_close();
/* Refreshes an open panel (buffer started/stopped). */
void overlay_refresh();
