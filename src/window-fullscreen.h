/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-fullscreen.h
 * @brief Cover a monitor with a window without making it fullscreen.
 *
 * On macOS, fullscreen windows get a space of their own, which macOS
 * animates to and from. Where supported, these helpers instead let a window
 * cover a monitor in the current space.
 */

#ifndef WINDOW_FULLSCREEN_H
#define WINDOW_FULLSCREEN_H

#include <gtk/gtk.h>

bool window_fullscreen_cover_supported(GtkWidget *widget);
void window_fullscreen_cover_prepare(GtkWindow *window);
bool window_fullscreen_cover(GtkWindow *window, GdkMonitor *monitor);
void window_fullscreen_uncover(GtkWindow *window);
void window_fullscreen_cover_hide_cursor();

#endif /* WINDOW_FULLSCREEN_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
