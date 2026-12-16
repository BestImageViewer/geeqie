/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef MEMORY_GUARD_H
#define MEMORY_GUARD_H

#include <functional>

#include <gtk/gtk.h>

/** @brief Start the application-wide, event-driven system memory monitor. */
void memory_guard_init();
/** @brief Disconnect the monitor and remove pending callbacks before shutdown. */
void memory_guard_shutdown();
/**
 * @brief Register main-thread cancellation tied to a window's lifetime.
 * @param owner Window whose destruction unregisters the callback.
 * @param operation Static diagnostic name, without filenames or user data.
 * @param stop Safe cancellation function; must also tolerate an inactive operation.
 */
void memory_guard_register(GtkWidget *owner, const char *operation, const std::function<void()> &stop);
/** @brief Optional work stays paused while the low-memory warning is open. */
bool memory_guard_background_paused();

#endif
