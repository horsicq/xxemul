/* SPDX-License-Identifier: MIT */
#ifndef CXE_WINDOWS_UI_AUTOMATION_H
#define CXE_WINDOWS_UI_AUTOMATION_H

#include "guest_machine.h"

typedef struct cxe_windows_ui cxe_windows_ui;

cxe_windows_ui *cxe_windows_ui_open(const char *tree, const char *input, const char *frame, const char *program);
int cxe_windows_ui_update(cxe_windows_ui *ui, guest_machine *guest, guest_result state, int paused,
                          unsigned raster_width, unsigned raster_height);
int cxe_windows_ui_take_redraw(cxe_windows_ui *ui);
void cxe_windows_ui_close(cxe_windows_ui *ui);

#endif
