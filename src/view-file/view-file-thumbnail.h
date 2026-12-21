/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef VIEW_FILE_THUMBNAIL_H
#define VIEW_FILE_THUMBNAIL_H

#include <gio/gio.h>

class FileData;
struct ThumbLoader;
struct ViewFile;

void vf_thumbnail_init(ViewFile *vf);
void vf_thumbnail_destroy(ViewFile *vf);
void vf_thumbnail_rebuild(ViewFile *vf);
void vf_thumbnail_model_changed(ViewFile *vf);
void vf_thumbnail_schedule(ViewFile *vf);
void vf_thumbnail_loaded(ViewFile *vf, FileData *fd);
void vf_thumbnail_trim();
/** @brief Evict unused thumbnails; cancel queued work only at critical pressure. */
void vf_thumbnail_memory_pressure(GMemoryMonitorWarningLevel level);
FileData *vf_thumbnail_next(ViewFile *vf);
/** @return How many thumbnails each pane loads at the same time. */
gsize vf_thumbnail_max_loads();
/** Track a thumbnail load that has started; the pane does not own @a fd. */
void vf_thumbnail_load_started(ViewFile *vf, ThumbLoader *tl, FileData *fd);
/** Stop tracking a finished load. @return The file it loaded, or nullptr if unknown. */
FileData *vf_thumbnail_load_finished(ViewFile *vf, ThumbLoader *tl);
gsize vf_thumbnail_loads(ViewFile *vf);
/** Stop and free all thumbnail loads of the pane. */
void vf_thumbnail_cancel_loads(ViewFile *vf);
double vf_thumbnail_progress(ViewFile *vf);
gsize vf_thumbnail_resident_bytes();
gint vf_thumbnail_position(ViewFile *vf, FileData *fd);

#endif
