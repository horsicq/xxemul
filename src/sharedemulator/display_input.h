/* SPDX-License-Identifier: MIT */
#ifndef CXEMULATOR_DISPLAY_INPUT_H
#define CXEMULATOR_DISPLAY_INPUT_H

#include <xxemul/xxemul_devices.h>
#include <xxwidgets/xxwidgets_display.h>

/* Translate one display widget event into the guest session FIFO. */
void cxe_display_queue_input(xxemul_devices *devices, const xxwidgets_display_input *input);

#endif
