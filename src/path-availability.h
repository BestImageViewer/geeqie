/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef GQ_PATH_AVAILABILITY_H
#define GQ_PATH_AVAILABILITY_H

#include <functional>

#include <gtk/gtk.h>

enum class PathAvailabilityKind { ANY, DIRECTORY, REGULAR_FILE };

/**
 * @brief Check whether a local path is a directory or regular file asynchronously.
 * @param widget Weak callback target; destruction or another check cancels delivery.
 * @param path UTF-8 filename, copied before returning
 * @param callback Runs in the initiating main context with a borrowed widget
 * @param kind Accepted destination type
 */
void path_availability_check(GtkWidget *widget, const char *path,
                             const std::function<void(GtkWidget *, bool)> &callback,
                             PathAvailabilityKind kind = PathAvailabilityKind::ANY);

/** @brief Cancel a widget's pending availability check without invoking its callback. */
void path_availability_cancel(GtkWidget *widget);

#endif
