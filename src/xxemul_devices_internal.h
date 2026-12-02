/* SPDX-License-Identifier: MIT */
#ifndef XXEMUL_DEVICES_INTERNAL_H
#define XXEMUL_DEVICES_INTERNAL_H

#include "xxemul/xxemul_devices.h"

size_t xxemul_video_row_bytes(const xxemul_video_frame *frame);
uint8_t *xxemul_devices_video_scratch(xxemul_devices *devices, size_t size);

#endif
