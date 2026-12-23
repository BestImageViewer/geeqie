/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "view-file-thumbnail.h"

#include <algorithm>
#include <iterator>
#include <list>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "color-label.h"
#include "filedata.h"
#include "memory-guard.h"
#include "options.h"
#include "thumb.h"
#include "view-file-icon.h"
#include "view-file-list.h"
#include "view-file.h"

struct ViewFileThumbnails
{
	// Rebuilt only when the model changes. Owned references keep queued files alive.
	std::vector<FileDataRef> rows;
	std::unordered_map<FileData *, size_t> positions;
	std::vector<FileData *> queue;
	std::unordered_set<FileData *> visible;
	size_t next = 0;
	size_t background_next = 0;
	std::unordered_set<FileData *> attempted;
	gint request_width = 0;
	gint request_height = 0;
	bool model_dirty = false;
	guint idle_id = 0;
	guint labels_id = 0;
	gint64 last_scroll = 0; /**< monotonic time */
	gulong map_handler = 0;
	gulong unmap_handler = 0;
	gulong scale_handler = 0;
	std::vector<GtkAdjustment *> adjustments;
	// Thumbnails loading in parallel, with the file each one loads.
	std::vector<std::pair<ThumbLoader *, FileData *>> loads;
};

namespace
{

// One cache serves all file panes. Entries own their FileData; the index and LRU
// contain exactly the same files. Visible files in any pane and active loads are
// protected, so their memory may temporarily exceed the configured budget.
struct ThumbnailCache
{
	ThumbnailCache()
	{
		// Establish the dependency before registering this cache's destructor.
		GlobalFileDataContext::get_instance();
	}

	std::list<FileDataRef> resident;
	std::unordered_map<FileData *, std::list<FileDataRef>::iterator> resident_index;
	std::vector<ViewFile *> views;
};

ThumbnailCache &thumbnail_cache()
{
	// Construct on first use so cached file references are released before the
	// GlobalFileDataContext owner's hash tables, regardless of translation-unit order.
	static ThumbnailCache cache;
	return cache;
}

void touch(FileData *fd)
{
	auto &cache = thumbnail_cache();
	if (!fd->thumb_pixbuf) return;
	const auto found = cache.resident_index.find(fd);
	if (found != cache.resident_index.end())
		{
		cache.resident.splice(cache.resident.end(), cache.resident, found->second);
		return;
		}
	cache.resident.emplace_back(fd);
	cache.resident_index.emplace(fd, std::prev(cache.resident.end()));
}

bool loading(const ViewFileThumbnails &state, FileData *fd)
{
	return std::any_of(state.loads.begin(), state.loads.end(), [fd](const auto &load) { return load.second == fd; });
}

bool protected_file(FileData *fd)
{
	const auto &views = thumbnail_cache().views;
	return std::any_of(views.begin(), views.end(), [fd](ViewFile *vf)
		{
		return vf->thumbnails->visible.count(fd) != 0 || loading(*vf->thumbnails, fd);
		});
}

void trim(bool force = false)
{
	auto &cache = thumbnail_cache();
	gsize bytes = vf_thumbnail_resident_bytes();
	const guint64 budget = force ? 0 : static_cast<guint64>(options->thumbnails.memory_cache_size) * 1024 * 1024;
	for (auto it = cache.resident.begin(); it != cache.resident.end();)
		{
		auto *fd = static_cast<FileData *>(*it);
		if (fd->thumb_pixbuf && (bytes <= budget || protected_file(fd)))
			{
			++it;
			continue;
			}
		if (fd->thumb_pixbuf)
			{
			DEBUG_LOG(DebugCategory::CACHE, 2, "Evict thumbnail: %s", fd->path); // NOTRANSLATE: Cache diagnostic.
			bytes -= gdk_pixbuf_get_byte_length(fd->thumb_pixbuf);
			g_clear_object(&fd->thumb_pixbuf);
			// Drop model pixbufs and bound GtkPicture textures as well as FileData's reference.
			for (auto *vf : cache.views)
				{
				if (vf->thumbnails->positions.count(fd)) vf_set_thumb_fd(vf, fd);
				}
			}
		cache.resident_index.erase(fd);
		it = cache.resident.erase(it);
		}
}

void update_range(ViewFile *vf)
{
	auto &state = *vf->thumbnails;
	state.queue.clear();
	state.visible.clear();
	state.next = 0;
	gint width;
	gint height;
	vf_thumb_request_size(vf, width, height);
	if (width != state.request_width || height != state.request_height)
		{
		state.request_width = width;
		state.request_height = height;
		state.background_next = 0;
		state.attempted.clear();
		}
	if (memory_guard_background_paused() || !gtk_widget_get_mapped(vf->listview) ||
	    (vf->type == FILEVIEW_LIST && !VFLIST(vf)->thumbs_enabled)) return;
	const auto visible = vf->type == FILEVIEW_ICON ? vficon_thumb_visible(vf) : vflist_thumb_visible(vf);
	if (visible.empty()) return;
	size_t first = state.rows.size();
	size_t last = 0;
	for (auto *fd : visible)
		{
		const auto found = state.positions.find(fd);
		if (found == state.positions.end()) continue;
		first = std::min(first, found->second);
		last = std::max(last, found->second);
		state.visible.insert(fd);
		state.queue.push_back(fd);
		touch(fd);
		}
	if (first == state.rows.size()) return;
	// Prefetch one viewport on either side, nearest files first. Never walk the
	// whole directory here; optional background work uses its own persistent cursor.
	const size_t nearby = last - first + 1;
	for (size_t offset = 1; offset <= nearby; ++offset)
		{
		if (last + offset < state.rows.size()) state.queue.push_back(state.rows[last + offset]);
		if (first >= offset) state.queue.push_back(state.rows[first - offset]);
		}
	DEBUG_LOG(DebugCategory::THUMBNAILS, 2, "Thumbnail queue: visible=%zu queued=%zu total=%zu", // NOTRANSLATE: Thumbnail queue diagnostic.
	          state.visible.size(), state.queue.size(), state.rows.size());
}

/**
 * @brief Reads the labels of the visible files once scrolling pauses
 *
 * The first read of a file waits for the disk, which would interrupt scrolling.
 * Several labels are read at once, since the view is redrawn after each callback.
 */
gboolean labels_cb(gpointer data)
{
	constexpr gint64 scroll_pause = 150 * G_TIME_SPAN_MILLISECOND;
	constexpr gint64 read_time = 5 * G_TIME_SPAN_MILLISECOND;
	auto *vf = static_cast<ViewFile *>(data);
	auto &state = *vf->thumbnails;
	state.labels_id = 0;

	const gint64 start = g_get_monotonic_time();
	const gint64 wait = state.last_scroll + scroll_pause - start;
	if (state.last_scroll != 0 && wait > 0)
		{
		state.labels_id = g_timeout_add_full(G_PRIORITY_LOW, (wait / G_TIME_SPAN_MILLISECOND) + 1, labels_cb, vf, nullptr);
		return G_SOURCE_REMOVE;
		}

	while (color_label_refresh_next(vf))
		{
		if (g_get_monotonic_time() - start < read_time) continue;

		state.labels_id = g_idle_add_full(G_PRIORITY_LOW, labels_cb, vf, nullptr);
		break;
		}
	return G_SOURCE_REMOVE;
}

gboolean viewport_idle(gpointer data)
{
	auto *vf = static_cast<ViewFile *>(data);
	vf->thumbnails->idle_id = 0;
	if (!vf->thumbnails->labels_id) vf->thumbnails->labels_id = g_idle_add_full(G_PRIORITY_LOW, labels_cb, vf, nullptr);
	if (vf->thumbnails->model_dirty)
		{
		vf_thumb_update(vf);
		return G_SOURCE_REMOVE;
		}
	update_range(vf);
	trim();
	vf_thumb_continue(vf);
	return G_SOURCE_REMOVE;
}

} // namespace

gsize vf_thumbnail_resident_bytes()
{
	gsize bytes = 0;
	for (const auto &fd : thumbnail_cache().resident)
		{
		if (fd->thumb_pixbuf) bytes += gdk_pixbuf_get_byte_length(fd->thumb_pixbuf);
		}
	return bytes;
}

void vf_thumbnail_schedule(ViewFile *vf)
{
	if (!vf->thumbnails || vf->thumbnails->idle_id) return;
	vf->thumbnails->idle_id = g_idle_add_full(G_PRIORITY_LOW, viewport_idle, vf, nullptr);
}

void vf_thumbnail_init(ViewFile *vf)
{
	vf->thumbnails = new ViewFileThumbnails;
	thumbnail_cache().views.push_back(vf);
	GtkWidget *scrolled = vf->type == FILEVIEW_ICON ? vf->scrolled : VFLIST(vf)->name_scrolled;
	for (auto *adjustment : {gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scrolled)),
	                         gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scrolled))})
		{
		vf->thumbnails->adjustments.push_back(GTK_ADJUSTMENT(g_object_ref(adjustment)));
		g_signal_connect(adjustment, "value-changed", G_CALLBACK(+[](GtkAdjustment *, gpointer data)
			{
			auto *vf = static_cast<ViewFile *>(data);
			vf->thumbnails->last_scroll = g_get_monotonic_time();
			vf_thumbnail_schedule(vf);
			}), vf);
		g_signal_connect(adjustment, "changed", G_CALLBACK(+[](GtkAdjustment *, gpointer data)
			{ vf_thumbnail_schedule(static_cast<ViewFile *>(data)); }), vf);
		}
	vf->thumbnails->map_handler = g_signal_connect(vf->listview, "map", G_CALLBACK(+[](GtkWidget *, gpointer data)
		{ vf_thumbnail_schedule(static_cast<ViewFile *>(data)); }), vf);
	vf->thumbnails->unmap_handler = g_signal_connect(vf->listview, "unmap", G_CALLBACK(+[](GtkWidget *, gpointer data)
		{ vf_thumbnail_schedule(static_cast<ViewFile *>(data)); }), vf);
	// Moving to a display with another scale needs thumbnails at another size.
	vf->thumbnails->scale_handler = g_signal_connect(vf->listview, "notify::scale-factor", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer data)
		{ vf_thumbnail_schedule(static_cast<ViewFile *>(data)); }), vf);
}

void vf_thumbnail_destroy(ViewFile *vf)
{
	if (!vf->thumbnails) return;
	auto &cache = thumbnail_cache();
	vf_thumbnail_cancel_loads(vf);
	g_clear_handle_id(&vf->thumbnails->idle_id, g_source_remove);
	g_clear_handle_id(&vf->thumbnails->labels_id, g_source_remove);
	for (auto *adjustment : vf->thumbnails->adjustments)
		{
		g_signal_handlers_disconnect_by_data(adjustment, vf);
		g_object_unref(adjustment);
		}
	if (vf->listview)
		{
		g_signal_handler_disconnect(vf->listview, vf->thumbnails->map_handler);
		g_signal_handler_disconnect(vf->listview, vf->thumbnails->unmap_handler);
		g_signal_handler_disconnect(vf->listview, vf->thumbnails->scale_handler);
		}
	cache.views.erase(std::remove(cache.views.begin(), cache.views.end(), vf), cache.views.end());
	delete vf->thumbnails;
	vf->thumbnails = nullptr;
	if (cache.views.empty())
		{
		cache.resident_index.clear();
		cache.resident.clear();
		}
}

void vf_thumbnail_rebuild(ViewFile *vf)
{
	if (!vf->thumbnails) return;
	auto &state = *vf->thumbnails;
	state.model_dirty = false;
	state.background_next = 0;
	state.attempted.clear();
	state.queue.clear();
	state.visible.clear();
	state.rows.clear();
	state.positions.clear();
	if (vf->type == FILEVIEW_LIST && !VFLIST(vf)->thumbs_enabled)
		{
		vf_thumbnail_schedule(vf);
		return;
		}
	const auto add = [&state](FileData *fd)
		{
		state.positions.emplace(fd, state.rows.size());
		state.rows.emplace_back(fd);
		};
	if (vf->type == FILEVIEW_LIST)
		{
		for (auto *fd : vflist_thumb_rows(vf)) add(fd);
		}
	else
		{
		for (GList *work = vf->list; work; work = work->next) add(static_cast<FileData *>(work->data));
		}
	update_range(vf);
	vf_thumbnail_schedule(vf);
}

FileData *vf_thumbnail_next(ViewFile *vf)
{
	if (memory_guard_background_paused() || !vf->thumbnails || vf->thumbnails->model_dirty) return nullptr;
	auto &state = *vf->thumbnails;
	gint request_width;
	gint request_height;
	vf_thumb_request_size(vf, request_width, request_height);
	while (state.next < state.queue.size())
		{
		auto *fd = state.queue[state.next++];
		/* The queue is rebuilt while thumbnails load; do not load one twice */
		if (loading(state, fd)) continue;
		/* Also reload thumbnails loaded smaller, for example for another display scale */
		if (!thumb_pixbuf_satisfies(fd->thumb_pixbuf, request_width, request_height))
			{
			DEBUG_LOG(DebugCategory::CACHE, 3, "Thumbnail memory miss: %s", fd->path); // NOTRANSLATE: Cache diagnostic.
			return fd;
			}
		DEBUG_LOG(DebugCategory::CACHE, 3, "Thumbnail memory hit: %s", fd->path); // NOTRANSLATE: Cache diagnostic.
		touch(fd);
		}
	trim();
	// Use only one spare loader for background work, after all foreground loads.
	// A persistent cursor and attempted set prevent retries after memory eviction
	// or decoding failures. Scrolling rebuilds only the foreground queue.
	if (options->thumbnails.background_generation && options->thumbnails.enable_caching &&
	    gtk_widget_get_mapped(vf->listview) && !state.visible.empty() && state.loads.empty())
		{
		while (state.background_next < state.rows.size())
			{
			auto *fd = static_cast<FileData *>(state.rows[state.background_next++]);
			if (state.attempted.count(fd)) continue;
			// A resident thumbnail may have been loaded with disk caching disabled.
			// Run the cache-aware loader once to ensure it is saved on disk too.
			return fd;
			}
		}
	return nullptr;
}

gsize vf_thumbnail_max_loads()
{
	// Thumbnails decode in the image loader thread pool. Generating them yields
	// to the main image, and cached thumbnails need little CPU, so leave just
	// two cores for the main image and the interface.
	static const gsize max_loads = std::clamp<gint>(static_cast<gint>(g_get_num_processors()) - 2, 2, 8);
	return max_loads;
}

void vf_thumbnail_load_started(ViewFile *vf, ThumbLoader *tl, FileData *fd)
{
	if (!vf->thumbnails) return;
	vf->thumbnails->loads.emplace_back(tl, fd);
	vf->thumbnails->attempted.insert(fd);
}

FileData *vf_thumbnail_load_finished(ViewFile *vf, ThumbLoader *tl)
{
	if (!vf->thumbnails) return nullptr;
	auto &loads = vf->thumbnails->loads;
	const auto found = std::find_if(loads.begin(), loads.end(), [tl](const auto &load) { return load.first == tl; });
	if (found == loads.end()) return nullptr;
	FileData *fd = found->second;
	loads.erase(found);
	return fd;
}

gsize vf_thumbnail_loads(ViewFile *vf)
{
	return vf->thumbnails ? vf->thumbnails->loads.size() : 0;
}

void vf_thumbnail_cancel_loads(ViewFile *vf)
{
	if (!vf->thumbnails) return;
	auto loads = std::move(vf->thumbnails->loads);
	vf->thumbnails->loads.clear();
	for (const auto &load : loads) thumb_loader_free(load.first);
}

void vf_thumbnail_model_changed(ViewFile *vf)
{
	if (!vf->thumbnails) return;
	vf->thumbnails->model_dirty = true;
	vf_thumbnail_schedule(vf);
}

gint vf_thumbnail_position(ViewFile *vf, FileData *fd)
{
	if (!vf->thumbnails || vf->thumbnails->model_dirty) return -1;
	const auto found = vf->thumbnails->positions.find(fd);
	return found == vf->thumbnails->positions.end() ? -1 : static_cast<gint>(found->second);
}

void vf_thumbnail_loaded(ViewFile *, FileData *fd)
{
	touch(fd);
	trim();
}

double vf_thumbnail_progress(ViewFile *vf)
{
	if (!vf->thumbnails || vf->thumbnails->queue.empty()) return 0.0;
	return static_cast<double>(vf->thumbnails->next) / vf->thumbnails->queue.size();
}

void vf_thumbnail_trim()
{
	trim();
}

void vf_thumbnail_memory_pressure(GMemoryMonitorWarningLevel level)
{
	if (level >= G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL)
		{
		for (auto *vf : thumbnail_cache().views)
			{
			vf_thumb_stop(vf);
			vf_star_stop(vf);
			g_clear_handle_id(&vf->read_metadata_in_idle_id, g_source_remove);
			vf->thumbnails->queue.clear();
			vf->thumbnails->next = 0;
			vf->thumbnails->background_next = vf->thumbnails->rows.size();
			}
		}
	trim(true);
}
