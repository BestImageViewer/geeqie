/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef VIDEO_PLAYER_H
#define VIDEO_PLAYER_H

#include <gtk/gtk.h>

class FileData;

/** Whether the saved selection represents the per-file system default. */
bool video_player_is_system_default(const char *selection);
/** Owned display name for a system default, application, or legacy plugin. */
gchar *video_player_get_label(const char *selection);
/** Create a chooser button, copying the current selection into the editable option. */
GtkWidget *video_player_button_new(const char *selection, gchar **editable_selection);
/** Play a borrowed file using the saved preference; report launch failures. */
void video_player_launch(FileData *fd, GtkWidget *parent);

#endif
