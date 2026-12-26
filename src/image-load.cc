/*
 * Copyright (C) 2004 John Ellis
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Author: John Ellis
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "image-load.h"

#include <cstring>

#include <gio/gio.h>

#include <config.h>

#include "exif.h"
#include "filedata.h"
#include "geometry.h"
#include "image-load-dds.h"
#if HAVE_DJVU
#  include "image-load-djvu.h"
#endif
#if HAVE_EXR
#  include "image-load-exr.h"
#endif
#include "image-load-external.h"
#if HAVE_FFMPEGTHUMBNAILER
#  include "image-load-ffmpegthumbnailer.h"
#endif
#if HAVE_FITS
#  include "image-load-fits.h"
#endif
#include "image-load-gdk.h"
#if HAVE_HEIF
#  include "image-load-heif.h"
#endif
#if HAVE_J2K
#  include "image-load-j2k.h"
#endif
#if HAVE_JPEG
#  if !HAVE_RAW
#    include "image-load-cr3.h"
#  endif
#  include "image-load-jpeg.h"
#endif
#if HAVE_JPEGXL
#  include "image-load-jpegxl.h"
#endif
#include "image-load-libraw.h"
#if HAVE_NPY
#  include "image-load-npy.h"
#endif
#if HAVE_ARCHIVE
#  include "image-load-ora.h"
#endif
#if HAVE_PDF
#  include "image-load-pdf.h"
#endif
#include "image-load-psd.h"
#include "image-load-svgz.h"
#if HAVE_TIFF
#  include "image-load-tiff.h"
#endif
#include "image-load-webp.h"
#include "image-load-zxscr.h"
#include "jpeg-parser.h"
#include "misc.h"
#include "options.h"
#include "pixbuf-renderer.h"
#include "pixbuf-util.h"
#include "ui-fileops.h"

struct ExifData;

namespace
{

constexpr gsize IMAGE_LOADER_READ_BUFFER_SIZE_DEFAULT = 4096;
constexpr guint IMAGE_LOADER_IDLE_READ_LOOP_COUNT_DEFAULT = 1;

} // namespace

/* image loader class */


enum {
	SIGNAL_AREA_READY = 0,
	SIGNAL_ERROR,
	SIGNAL_DONE,
	SIGNAL_PERCENT,
	SIGNAL_SIZE_PREPARED,
	SIGNAL_COUNT
};

static guint signals[SIGNAL_COUNT] = { 0 };

static void image_loader_init(GTypeInstance *instance, gpointer g_class);
static void image_loader_class_init_wrapper(void *data, void *user_data);
static void image_loader_class_init(ImageLoaderClass *loader_class);
static void image_loader_finalize(GObject *object);
static void image_loader_stop(ImageLoader *il);

GType image_loader_get_type()
{
	static const GTypeInfo info = {
	    sizeof(ImageLoaderClass),
	    nullptr,   /* base_init */
	    nullptr,   /* base_finalize */
	    static_cast<GClassInitFunc>(image_loader_class_init_wrapper), /* class_init */
	    nullptr,   /* class_finalize */
	    nullptr,   /* class_data */
	    sizeof(ImageLoader),
	    0,      /* n_preallocs */
	    static_cast<GInstanceInitFunc>(image_loader_init), /* instance_init */
	    nullptr	/* value_table */
	};
	static GType type = g_type_register_static(G_TYPE_OBJECT, "ImageLoaderType", &info, static_cast<GTypeFlags>(0)); // NOTRANSLATE: GObject type, signal, or property identifier.

	return type;
}

static void image_loader_init(GTypeInstance *instance, gpointer)
{
	auto il = reinterpret_cast<ImageLoader *>(instance);

	il->pixbuf = nullptr;
	il->idle_id = 0;
	il->idle_priority = G_PRIORITY_DEFAULT_IDLE;
	il->done = FALSE;
	il->backend.reset(nullptr);

	il->bytes_read = 0;
	il->bytes_total = 0;

	il->idle_done_id = 0;

	il->read_buffer_size = IMAGE_LOADER_READ_BUFFER_SIZE_DEFAULT;
	il->idle_read_loop_count = IMAGE_LOADER_IDLE_READ_LOOP_COUNT_DEFAULT;
	il->input_buffer = nullptr;
	il->preview_free = nullptr;

	il->requested_width = 0;
	il->requested_height = 0;
	il->actual_width = 0;
	il->actual_height = 0;
	il->shrunk = FALSE;

	il->can_destroy = TRUE;
	il->cancellable = g_cancellable_new();

	il->data_mutex = g_new(GMutex, 1);
	g_mutex_init(il->data_mutex);
	il->can_destroy_cond = g_new(GCond, 1);
	g_cond_init(il->can_destroy_cond);

	DEBUG_LOG(DebugCategory::IMAGE, 3, "new image loader %p, bufsize=%" G_GSIZE_FORMAT " idle_loop=%u", (void *)il, il->read_buffer_size, il->idle_read_loop_count); // NOTRANSLATE: Diagnostic message.
}

static void image_loader_class_init_wrapper(void *data, void *)
{
	image_loader_class_init(static_cast<ImageLoaderClass *>(data));
}

static void image_loader_class_init(ImageLoaderClass *loader_class)
{
	GObjectClass *gobject_class = G_OBJECT_CLASS (loader_class);

	gobject_class->finalize = image_loader_finalize;


	signals[SIGNAL_AREA_READY] =
	    g_signal_new("area-ready",
	                 G_OBJECT_CLASS_TYPE(gobject_class),
	                 G_SIGNAL_RUN_LAST,
	                 G_STRUCT_OFFSET(ImageLoaderClass, area_ready),
	                 nullptr, nullptr,
	                 g_cclosure_marshal_VOID__BOXED,
	                 G_TYPE_NONE, 1,
	                 GDK_TYPE_RECTANGLE);

	signals[SIGNAL_ERROR] =
		g_signal_new("error",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(ImageLoaderClass, error),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__VOID,
			     G_TYPE_NONE, 0);

	signals[SIGNAL_DONE] =
		g_signal_new("done",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(ImageLoaderClass, done),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__VOID,
			     G_TYPE_NONE, 0);

	signals[SIGNAL_PERCENT] =
		g_signal_new("percent",
			     G_OBJECT_CLASS_TYPE(gobject_class),
			     G_SIGNAL_RUN_LAST,
			     G_STRUCT_OFFSET(ImageLoaderClass, percent),
			     nullptr, nullptr,
			     g_cclosure_marshal_VOID__DOUBLE,
			     G_TYPE_NONE, 1,
			     G_TYPE_DOUBLE);

	signals[SIGNAL_SIZE_PREPARED] =
	    g_signal_new("size-prepared",
	                 G_OBJECT_CLASS_TYPE(gobject_class),
	                 G_SIGNAL_RUN_LAST,
	                 G_STRUCT_OFFSET(ImageLoaderClass, size_prepared),
	                 nullptr, nullptr,
	                 g_cclosure_marshal_VOID__BOXED,
	                 G_TYPE_NONE, 1,
	                 GQ_TYPE_SIZE);

}

#ifdef DEBUG
static const gchar *image_loader_get_error(ImageLoader *il)
{
	if (!il) return nullptr;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	return il->error ? il->error->message : nullptr;
}
#endif

GError *image_loader_dup_error(ImageLoader *il)
{
	if (!il) return nullptr;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	return il->error ? g_error_copy(il->error) : nullptr;
}

static void image_loader_report_result([[maybe_unused]] ImageLoader *il, [[maybe_unused]] DebugOperationResult result)
{
#ifdef DEBUG
	if (!il) return;
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	DEBUG_OPERATION_FINISH(il->debug_operation, result, "path=%s, bytes=%" G_GSIZE_FORMAT ", size=%dx%d, reason=%s", il->fd ? il->fd->path : "none", il->bytes_read, il->actual_width, il->actual_height, il->error ? il->error->message : "none"); // NOTRANSLATE: Diagnostic message.
#endif
}

static void image_loader_finalize(GObject *object)
{
	auto il = reinterpret_cast<ImageLoader *>(object);

	image_loader_stop(il);
	image_loader_report_result(il, DebugOperationResult::CANCELLED);
	g_clear_object(&il->cancellable);
	g_free(il->external_select);
	g_free(il->external_extract);

	if (il->error) DEBUG_LOG(DebugCategory::IMAGE, 1, "%s", image_loader_get_error(il)); // NOTRANSLATE: Diagnostic message.

	DEBUG_LOG(DebugCategory::IMAGE, 3, "freeing image loader %p bytes_read=%" G_GSIZE_FORMAT, (void *)il, il->bytes_read); // NOTRANSLATE: Diagnostic message.

	g_clear_handle_id(&il->idle_done_id, g_source_remove);

	while (g_source_remove_by_user_data(il))
		{
		DEBUG_LOG(DebugCategory::IMAGE, 3, "pending signals detected"); // NOTRANSLATE: Diagnostic message.
		}

	while (il->area_param_list)
		{
		DEBUG_LOG(DebugCategory::IMAGE, 3, "pending area_ready signals detected"); // NOTRANSLATE: Diagnostic message.
		while (g_source_remove_by_user_data(il->area_param_list->data)) {}
		g_free(il->area_param_list->data);
		il->area_param_list = g_list_delete_link(il->area_param_list, il->area_param_list);
		}

	g_clear_list(&il->area_param_delayed_list, g_free);

	if (il->pixbuf) g_object_unref(il->pixbuf);

	if (il->error) g_error_free(il->error);

	file_data_unref(il->fd);

	g_mutex_clear(il->data_mutex);
	g_free(il->data_mutex);
	g_cond_clear(il->can_destroy_cond);
	g_free(il->can_destroy_cond);
}


ImageLoader *image_loader_new(FileData *fd)
{
	ImageLoader *il;

	if (!fd) return nullptr;

	il = static_cast<ImageLoader *>(g_object_new(TYPE_IMAGE_LOADER, nullptr));

	il->fd = file_data_ref(fd);
	if (options && options->external_preview.enable)
		{
		if (options->external_preview.select) il->external_select = expand_tilde(options->external_preview.select);
		if (options->external_preview.extract) il->external_extract = expand_tilde(options->external_preview.extract);
		}

	return il;
}

/**************************************************************************************/
/* send signals via idle calbacks - the callback are executed in the main thread */

struct ImageLoaderAreaParam {
	ImageLoader *il;
	GdkRectangle area;
};


static gboolean image_loader_emit_area_ready_cb(gpointer data)
{
	auto par = static_cast<ImageLoaderAreaParam *>(data);
	ImageLoader *il = par->il;
	g_mutex_lock(il->data_mutex);
	il->area_param_list = g_list_remove(il->area_param_list, par);
	GdkRectangle area = par->area;
	g_free(par);
	g_mutex_unlock(il->data_mutex);

	g_signal_emit(il, signals[SIGNAL_AREA_READY], 0, &area);

	return G_SOURCE_REMOVE;
}

static gboolean image_loader_emit_done_cb(gpointer data)
{
	auto il = static_cast<ImageLoader *>(data);
	image_loader_report_result(il, DebugOperationResult::COMPLETED);
	g_signal_emit(il, signals[SIGNAL_DONE], 0);
	return G_SOURCE_REMOVE;
}

static gboolean image_loader_emit_error_cb(gpointer data)
{
	auto il = static_cast<ImageLoader *>(data);
	image_loader_report_result(il, g_cancellable_is_cancelled(il->cancellable) ? DebugOperationResult::CANCELLED : DebugOperationResult::FAILED);
	g_signal_emit(il, signals[SIGNAL_ERROR], 0);
	return G_SOURCE_REMOVE;
}

static gboolean image_loader_emit_percent_cb(gpointer data)
{
	auto il = static_cast<ImageLoader *>(data);
	g_signal_emit(il, signals[SIGNAL_PERCENT], 0, image_loader_get_percent(il));
	return G_SOURCE_REMOVE;
}

static gboolean image_loader_emit_size_prepared_cb(gpointer data)
{
	auto il = static_cast<ImageLoader *>(data);
	g_mutex_lock(il->data_mutex);
	GqSize size{ il->actual_width, il->actual_height };
	g_mutex_unlock(il->data_mutex);
	g_signal_emit(il, signals[SIGNAL_SIZE_PREPARED], 0, &size);
	return G_SOURCE_REMOVE;
}


/* DONE and ERROR are emitted only once, thus they can have normal priority
   PERCENT and AREA_READY should be processed ASAP
*/

static void image_loader_emit_done(ImageLoader *il)
{
	g_idle_add_full(il->idle_priority, image_loader_emit_done_cb, il, nullptr);
}

static void image_loader_emit_error(ImageLoader *il)
{
	g_idle_add_full(il->idle_priority, image_loader_emit_error_cb, il, nullptr);
}

static void image_loader_emit_percent(ImageLoader *il)
{
	g_idle_add_full(G_PRIORITY_HIGH, image_loader_emit_percent_cb, il, nullptr);
}

static void image_loader_emit_size_prepared(ImageLoader *il)
{
	g_idle_add_full(G_PRIORITY_HIGH, image_loader_emit_size_prepared_cb, il, nullptr);
}

static ImageLoaderAreaParam *image_loader_queue_area_ready(ImageLoader *il, GList **list, GdkRectangle area)
{
	if (*list)
		{
		auto prev_par = static_cast<ImageLoaderAreaParam *>((*list)->data);
		GdkRectangle &prev_area = prev_par->area;

		if (prev_area.x == area.x && prev_area.width == area.width)
			{
			if (prev_area.y + prev_area.height == area.y)
				{
				/* we can merge the notifications */
				prev_area.height += area.height;
				return nullptr;
				}

			if (prev_area.y == area.y + area.height)
				{
				/* we can merge the notifications */
				prev_area.y = area.y;
				prev_area.height += area.height;
				return nullptr;
				}
			}

		if (prev_area.y == area.y && prev_area.height == area.height)
			{
			if (prev_area.x + prev_area.width == area.x)
				{
				/* we can merge the notifications */
				prev_area.width += area.width;
				return nullptr;
				}

			if (prev_area.x == area.x + area.width)
				{
				/* we can merge the notifications */
				prev_area.x = area.x;
				prev_area.width += area.width;
				return nullptr;
				}
			}
		}

	auto par = g_new0(ImageLoaderAreaParam, 1);
	par->il = il;
	par->area = area;

	*list = g_list_prepend(*list, par);
	return par;
}

/* this function expects that il->data_mutex is locked by caller */
static void image_loader_emit_area_ready(ImageLoader *il, GdkRectangle area)
{
	ImageLoaderAreaParam *par = image_loader_queue_area_ready(il, &il->area_param_list, area);

	if (par)
		{
		g_idle_add_full(G_PRIORITY_HIGH, image_loader_emit_area_ready_cb, par, nullptr);
		}
}

/**************************************************************************************/
/* the following functions may be executed in separate thread */

/* this function expects that il->data_mutex is locked by caller */
static void image_loader_queue_delayed_area_ready(ImageLoader *il, GdkRectangle area)
{
	image_loader_queue_area_ready(il, &il->area_param_delayed_list, area);
}



static gboolean image_loader_get_stopping(ImageLoader *il)
{
	if (!il) return FALSE;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	return il->stopping;
}


static void image_loader_sync_pixbuf(ImageLoader *il)
{
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);

	if (!il->backend) return;

	GdkPixbuf *pb = il->backend->get_pixbuf();
	if (pb == il->pixbuf) return;

	if (g_ascii_strcasecmp(".jps", il->fd->extension) == 0)
		{
		g_object_set_data(G_OBJECT(pb), "stereo_data", GINT_TO_POINTER(STEREO_PIXBUF_CROSS));
		}

	if (il->pixbuf) g_object_unref(il->pixbuf);

	il->pixbuf = pb;
	if (il->pixbuf) g_object_ref(il->pixbuf);
}

static void image_loader_area_updated_cb(gpointer,
                                         gint x, gint y, gint w, gint h,
                                         gpointer data)
{
	auto il = static_cast<ImageLoader *>(data);

	if (!image_loader_get_pixbuf(il))
		{
		image_loader_sync_pixbuf(il);
		if (!image_loader_get_pixbuf(il))
			{
			log_printf("critical: area_ready signal with NULL pixbuf (out of mem?)\n");
			}
		}

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);

	if (il->delay_area_ready)
		image_loader_queue_delayed_area_ready(il, {x, y, w, h});
	else
		image_loader_emit_area_ready(il, {x, y, w, h});

	if (il->stopping) il->backend->abort();
}

static void image_loader_size_prepared_cb(gpointer, gint width, gint height, gpointer data)
{
	auto il = static_cast<ImageLoader *>(data);
	gboolean scale = FALSE;

	g_mutex_lock(il->data_mutex);
	il->actual_width = width;
	il->actual_height = height;
	if (il->requested_width < 1 || il->requested_height < 1)
		{
		g_mutex_unlock(il->data_mutex);
		image_loader_emit_size_prepared(il);
		return;
		}
	g_mutex_unlock(il->data_mutex);

#if HAVE_FFMPEGTHUMBNAILER
	if (il->fd->format_class == FORMAT_CLASS_VIDEO)
		scale = TRUE;
#endif

	if (!scale)
		{
		g_auto(GStrv) mime_types = il->backend->get_format_mime_types();
		gint n = 0;
		while (mime_types[n] && !scale)
			{
			if (strstr(mime_types[n], "jpeg")) scale = TRUE;
			n++;
			}
		}

	if (!scale)
		{
		image_loader_emit_size_prepared(il);
		return;
		}

	g_mutex_lock(il->data_mutex);

	if (width > il->requested_width || height > il->requested_height)
		{
		pixbuf_scale_aspect(il->requested_width, il->requested_height, width, height, il->actual_width, il->actual_height);

		il->backend->set_size(il->actual_width, il->actual_height);
		il->shrunk = TRUE;
		}

	g_mutex_unlock(il->data_mutex);
	image_loader_emit_size_prepared(il);
}

static void image_loader_stop_loader(ImageLoader *il)
{
	if (!il) return;

	if (il->backend)
		{
		/* some loaders do not have a pixbuf till close, order is important here */
		il->backend->close(il->error ? nullptr : &il->error); /* we are interested in the first error only */
		image_loader_sync_pixbuf(il);
		il->backend.reset(nullptr);
		}

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	il->done = TRUE;
}

static gboolean image_loader_setup_loader(ImageLoader *il)
{
	gint external_preview = 1;

	if (il->external_select)
		{
		const gchar *argv[] = {il->external_select, il->fd->path, nullptr};
		external_preview = image_loader_run_external(il, argv, nullptr);
		}
	if (g_cancellable_is_cancelled(il->cancellable)) return FALSE;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);

	if (external_preview == 0)
		{
		DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom external loader"); // NOTRANSLATE: Diagnostic message.
		il->backend = get_image_loader_backend_external();
		}
	else
		{
#if HAVE_ARCHIVE
		if (file_extension_match(il->fd->path, ".ora"))
			{
			il->backend = get_image_loader_backend_ora(il->cancellable);
			}
		else
#endif
#if HAVE_FFMPEGTHUMBNAILER
		if (il->fd->format_class == FORMAT_CLASS_VIDEO)
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom ffmpegthumbnailer loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_ft();
			}
		else
#endif
#if HAVE_FITS
		if (il->bytes_total >= 6 &&
			(memcmp(il->input_buffer, "SIMPLE", 6) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom fits loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_fits();
			}
		else
#endif
#if HAVE_PDF
		if (il->bytes_total >= 4 &&
		    (memcmp(il->input_buffer + 0, "%PDF", 4) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom pdf loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_pdf();
			}
		else
#endif
#if HAVE_HEIF
		if (il->bytes_total >= 12 &&
		    ((memcmp(il->input_buffer + 4, "ftypheic", 8) == 0) ||
		     (memcmp(il->input_buffer + 4, "ftypheix", 8) == 0) ||
		     (memcmp(il->input_buffer + 4, "ftypmsf1", 8) == 0) ||
		     (memcmp(il->input_buffer + 4, "ftypmif1", 8) == 0) ||
		     (memcmp(il->input_buffer + 4, "ftypavif", 8) == 0)))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom heif loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_heif();
			}
		else
	#endif
	#if HAVE_WEBP
		if (il->bytes_total >= 12 &&
			(memcmp(il->input_buffer, "RIFF", 4) == 0) &&
			(memcmp(il->input_buffer + 8, "WEBP", 4) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom webp loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_webp();
			}
		else
#endif
#if HAVE_DJVU
		if (il->bytes_total >= 16 &&
			(memcmp(il->input_buffer, "AT&TFORM", 8) == 0) &&
			(memcmp(il->input_buffer + 12, "DJV", 3) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom djvu loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_djvu();
			}
		else
#endif
#if HAVE_EXR
		if (il->bytes_total >= 4 &&
			(memcmp(il->input_buffer, "\x76\x2F\x31\x01", 4) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom exr loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_exr();
			}
		else
#endif
#if HAVE_JPEG
		if (il->bytes_total >= 2 && il->input_buffer[0] == 0xff && il->input_buffer[1] == 0xd8)
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom jpeg loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_jpeg();
			}
#if !HAVE_RAW
		else
		if (il->bytes_total >= 11 &&
		    (memcmp(il->input_buffer + 4, "ftypcrx", 7) == 0) &&
		    (memcmp(il->input_buffer + 64, "CanonCR3", 8) == 0)) // NOTRANSLATE: File signature.
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom cr3 loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_cr3();
			}
#endif
		else
#endif
#if HAVE_TIFF
		if (il->bytes_total >= 10 &&
		    (memcmp(il->input_buffer, "MM\0*", 4) == 0 ||
		     memcmp(il->input_buffer, "MM\0+\0\x08\0\0", 8) == 0 ||
		     memcmp(il->input_buffer, "II+\0\x08\0\0\0", 8) == 0 ||
		     memcmp(il->input_buffer, "II*\0", 4) == 0))
		     	{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom tiff loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_tiff();
			}
		else
#endif
#if HAVE_NPY
		if (il->bytes_total >= 6 &&
			(memcmp(il->input_buffer, "\x93NUMPY", 6) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom npy loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_npy();
			}
		else
#endif
		if (il->bytes_total >= 3 && il->input_buffer[0] == 0x44 && il->input_buffer[1] == 0x44 && il->input_buffer[2] == 0x53)
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using dds loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_dds();
			}
		else
		if (il->bytes_total >= 6 &&
			(memcmp(il->input_buffer, "8BPS\0\x01", 6) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom psd loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_psd();
			}
		else
#if HAVE_J2K
		if (il->bytes_total >= 12 &&
			(memcmp(il->input_buffer, "\0\0\0\x0CjP\x20\x20\x0D\x0A\x87\x0A", 12) == 0))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom j2k loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_j2k();
			}
		else
#endif
#if HAVE_JPEGXL
		if ((il->bytes_total >= 12 &&
		     (memcmp(il->input_buffer, "\0\0\0\x0C\x4A\x58\x4C\x20\x0D\x0A\x87\x0A", 12) == 0)) ||
		    (il->bytes_total >= 2 &&
		     (memcmp(il->input_buffer, "\xFF\x0A", 2) == 0)))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom jpeg xl loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_jpegxl();
			}
		else
#endif
		if ((il->bytes_total == 6144 || il->bytes_total == 6912) &&
			(file_extension_match(il->fd->path, ".scr")))
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom zxscr loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_zxscr();
			}
		else
		if (g_strcmp0(strrchr(il->fd->path, '.'), ".svgz") == 0)
			{
			DEBUG_LOG(DebugCategory::IMAGE, 2, "Using custom svgz loader"); // NOTRANSLATE: Diagnostic message.
			il->backend = get_image_loader_backend_svgz();
			}
		else
			il->backend = get_image_loader_backend_default();
		}

	il->backend->init(image_loader_area_updated_cb, image_loader_size_prepared_cb, il);
	il->backend->set_page_num(il->fd->page_num);

	il->fd->format_name = il->backend->get_format_name();

	return TRUE;
}


static void image_loader_done(ImageLoader *il)
{
	image_loader_stop_loader(il);

	image_loader_emit_done(il);
}

static void image_loader_error(ImageLoader *il)
{
	image_loader_stop_loader(il);

	DEBUG_LOG(DebugCategory::IMAGE, 1, "pixbuf_loader reported load error for: %s", il->fd->path); // NOTRANSLATE: Diagnostic message.

	image_loader_emit_error(il);
}

static gboolean image_loader_continue(ImageLoader *il)
{
	gint c;

	if (!il) return G_SOURCE_REMOVE;

	c = il->idle_read_loop_count ? il->idle_read_loop_count : 1;
	while (c > 0 && !image_loader_get_stopping(il))
		{
		if (il->bytes_total == il->bytes_read)
			{
			image_loader_done(il);
			return G_SOURCE_REMOVE;
			}

		if (il->bytes_total < il->bytes_read)
			{
			image_loader_error(il);
			return G_SOURCE_REMOVE;
			}

		gsize b = std::min(il->read_buffer_size, il->bytes_total - il->bytes_read);

		if (!il->backend->write(il->input_buffer + il->bytes_read, b, il->bytes_total, &il->error))
			{
			image_loader_error(il);
			return G_SOURCE_REMOVE;
			}

		il->bytes_read += b;

		c--;
		}

	if (il->bytes_total > 0)
		{
		image_loader_emit_percent(il);
		}

	return G_SOURCE_CONTINUE;
}

static gboolean image_loader_begin(ImageLoader *il)
{
	if (il->pixbuf) return FALSE;

	if (il->bytes_total <= il->bytes_read) return FALSE;

	gsize b = std::min(il->read_buffer_size, il->bytes_total - il->bytes_read);

	if (!image_loader_setup_loader(il)) return FALSE;

	g_assert(il->bytes_read == 0);
	if (!il->backend->write(il->input_buffer, b, il->bytes_total, &il->error))
		{
		image_loader_stop_loader(il);
		return FALSE;
		}

	file_data_set_page_total(il->fd, il->backend->get_page_total());

	il->bytes_read += b;

	/* read until size is known */
	while (il->backend && !il->backend->get_pixbuf() && b > 0 && !image_loader_get_stopping(il))
		{
		if (il->bytes_total < il->bytes_read)
			{
			image_loader_stop_loader(il);
			return FALSE;
			}

		b = std::min(il->read_buffer_size, il->bytes_total - il->bytes_read);
		if (b > 0 && !il->backend->write(il->input_buffer + il->bytes_read, b, il->bytes_total, &il->error))
			{
			image_loader_stop_loader(il);
			return FALSE;
			}
		il->bytes_read += b;
		}
	if (!il->pixbuf) image_loader_sync_pixbuf(il);

	if (il->bytes_read == il->bytes_total || b < 1)
		{
		/* done, handle (broken) loaders that do not have pixbuf till close */
		image_loader_stop_loader(il);

		if (!il->pixbuf) return FALSE;

		image_loader_done(il);
		return TRUE;
		}

	if (!il->pixbuf)
		{
		image_loader_stop_loader(il);
		return FALSE;
		}

	return TRUE;
}

/**************************************************************************************/
/* the following functions are always executed in the main thread */

/** @brief Prepare encoded data independently of subsequent source-file changes. */
static gboolean image_loader_read_source(ImageLoader *il)
{
	g_autofree gchar *path = path_from_utf8(il->fd->path);
	gsize maximum = G_MAXSIZE;
#if HAVE_FFMPEGTHUMBNAILER
	// The video backend opens the path itself and does not consume this buffer.
	if (il->fd->format_class == FORMAT_CLASS_VIDEO) maximum = 4096;
#endif
	il->input_buffer = read_file_snapshot(path, il->bytes_total, &il->error, maximum,
	    [il]() { return image_loader_get_stopping(il); });
	return il->input_buffer != nullptr;
}

static gboolean image_loader_setup_source(ImageLoader *il)
{
	if (!il || il->backend || il->input_buffer) return FALSE;

	il->input_buffer = nullptr;

#if HAVE_FFMPEGTHUMBNAILER
	// Video frames come from the video backend, not RAW preview extraction.
	if (il->fd && il->fd->format_class == FORMAT_CLASS_VIDEO) return image_loader_read_source(il);
#endif

	if (il->fd)
		{
		ExifData *exif = exif_read_fd(il->fd);

#if HAVE_EXIV2
		if (options->thumbnails.use_exif)
			{
			il->input_buffer = exif_get_preview(exif, il->bytes_total, il->requested_width, il->requested_height);

			if (il->input_buffer)
				{
				il->preview_free = exif_free_preview;
				}
			}
		else
#endif
			{
			il->input_buffer = libraw_get_preview(il->fd->path, il->bytes_total);

			if (il->input_buffer)
				{
				il->preview_free = libraw_free_preview;
				}
			}

#if HAVE_EXIV2
		/* If libraw does not find a thumbnail, try exiv2 */
		if (!il->input_buffer)
			{
			il->input_buffer = exif_get_preview(exif, il->bytes_total, 0, 0); /* get the largest available preview image or NULL for normal images*/

			if (il->input_buffer)
				{
				/* exiv2 sometimes returns a pointer to a file section that is not a jpeg */
				if (!is_jpeg_container(il->input_buffer, il->bytes_total))
					{
					g_clear_pointer(&il->input_buffer, exif_free_preview);
					}
				else
					{
					il->preview_free = exif_free_preview;
					}
				}
			}
#endif

		if (il->input_buffer)
			{
			DEBUG_LOG(DebugCategory::IMAGE, 3, "Usable reduced size (preview) image loaded from file %s", il->fd->path); // NOTRANSLATE: Diagnostic message.
			}
		exif_free_fd(il->fd, exif);
		}

	if (!il->input_buffer)
		{
		if (!image_loader_read_source(il)) return FALSE;
		il->preview_free = nullptr;
		}

	return TRUE;
}

static void image_loader_stop_source(ImageLoader *il)
{
	if (!il) return;

	if (il->preview_free)
		{
		g_clear_pointer(&il->input_buffer, il->preview_free);
		}
	else
		{
		g_clear_pointer(&il->input_buffer, g_free);
		}
}

static void image_loader_stop(ImageLoader *il)
{
	if (!il) return;

	g_clear_handle_id(&il->idle_id, g_source_remove);
	g_cancellable_cancel(il->cancellable);

	if (il->thread)
		{
		/* stop loader in the other thread */
		g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
		il->stopping = TRUE;
		while (!il->can_destroy) g_cond_wait(il->can_destroy_cond, il->data_mutex);
		}

	image_loader_stop_loader(il);
	image_loader_stop_source(il);
}

/**
 * @brief Delay area_ready signals
 */
void image_loader_delay_area_ready(ImageLoader *il, gboolean enable)
{
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);

	il->delay_area_ready = enable;
	if (enable) return; /* just unlock */

	/* send delayed */
	GList *list = g_list_reverse(g_steal_pointer(&il->area_param_delayed_list));
	g_clear_pointer(&locker, g_mutex_locker_free);

	for (GList *work = list; work; work = work->next)
		{
		auto *par = static_cast<ImageLoaderAreaParam *>(work->data);

		g_signal_emit(il, signals[SIGNAL_AREA_READY], 0, &par->area);
		}

	g_list_free_full(list, g_free);
}


/**************************************************************************************/
/* execution via idle calls */

static gboolean image_loader_idle_cb(gpointer data)
{
	auto il = static_cast<ImageLoader *>(data);

	gboolean ret = G_SOURCE_REMOVE;
	if (il->idle_id)
		{
		ret = image_loader_continue(il);
		}

	if (ret == G_SOURCE_REMOVE)
		{
		image_loader_stop_source(il);
		}

	return ret;
}

static gboolean image_loader_start_idle(ImageLoader *il)
{
	gboolean ret;

	if (!il) return FALSE;

	if (!il->fd) return FALSE;

	if (!image_loader_setup_source(il)) return FALSE;

	ret = image_loader_begin(il);

	if (ret && !il->done) il->idle_id = g_idle_add_full(il->idle_priority, image_loader_idle_cb, il, nullptr);
	return ret;
}

/**************************************************************************************/
/* execution via thread */

struct ImageLoaderPrio
{
	ImageLoaderPrio()
	{
		g_cond_init(&cond);
		g_mutex_init(&mutex);
	}

	GCond cond{};
	GMutex mutex{};
	gint num = 0;
};

static void image_loader_thread_enter_high(ImageLoaderPrio *prio)
{
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&prio->mutex);
	prio->num++;
}

static void image_loader_thread_leave_high(ImageLoaderPrio *prio)
{
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&prio->mutex);
	prio->num--;
	if (prio->num == 0) g_cond_broadcast(&prio->cond); /* wake up all low prio threads */
}

static void image_loader_thread_wait_high(ImageLoader *il, ImageLoaderPrio *prio)
{
	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(&prio->mutex);
	while (prio->num && !g_cancellable_is_cancelled(il->cancellable))
		{
		g_cond_wait_until(&prio->cond, &prio->mutex,
		                  g_get_monotonic_time() + (20 * G_TIME_SPAN_MILLISECOND));
		}
}


static void image_loader_thread_run(gpointer data, gpointer user_data)
{
	auto *il = static_cast<ImageLoader *>(data);
	auto *prio = static_cast<ImageLoaderPrio *>(user_data);

	if (il->idle_priority > G_PRIORITY_DEFAULT_IDLE)
		{
		/* low prio, wait until high prio tasks finishes */
		image_loader_thread_wait_high(il, prio);
		}

	const gboolean err = g_cancellable_is_cancelled(il->cancellable) || !image_loader_begin(il);

	if (err)
		{
		/*
		loader failed, we have to send signal
		(idle mode returns the image_loader_begin return value directly)
		(success is always reported indirectly from image_loader_begin)
		*/
		image_loader_emit_error(il);
		}

	gboolean is_continue = !err;

	while (is_continue && !image_loader_get_is_done(il) && !image_loader_get_stopping(il))
		{
		if (il->idle_priority > G_PRIORITY_DEFAULT_IDLE)
			{
			/* low prio, wait until high prio tasks finishes */
			image_loader_thread_wait_high(il, prio);
			}

		is_continue = image_loader_continue(il);
		}

	image_loader_stop_loader(il);

	if (il->idle_priority <= G_PRIORITY_DEFAULT_IDLE)
		{
		/* high prio */
		image_loader_thread_leave_high(prio);
		}

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	il->can_destroy = TRUE;
	g_cond_signal(il->can_destroy_cond);
}


static gboolean image_loader_start_thread(ImageLoader *il)
{
	if (!il) return FALSE;

	if (!il->fd) return FALSE;

	il->thread = TRUE;

	if (!image_loader_setup_source(il)) return FALSE;

	static ImageLoaderPrio prio{};
	static GThreadPool *image_loader_thread_pool = g_thread_pool_new(image_loader_thread_run, &prio, -1, FALSE, nullptr);

	il->can_destroy = FALSE; /* ImageLoader can't be freed until image_loader_thread_run finishes */

	/* Count a high prio task once it is queued, so that low prio tasks
	 * queued after it wait for it even if their thread starts first.
	 */
	if (il->idle_priority <= G_PRIORITY_DEFAULT_IDLE) image_loader_thread_enter_high(&prio);

	g_thread_pool_push(image_loader_thread_pool, il, nullptr);
	DEBUG_LOG(DebugCategory::IMAGE, 3, "Thread pool num threads: %u", g_thread_pool_get_num_threads(image_loader_thread_pool)); // NOTRANSLATE: Diagnostic message.

	return TRUE;
}


/**************************************************************************************/
/* public interface */


gboolean image_loader_start(ImageLoader *il)
{
	if (!il) return FALSE;

	if (!il->fd) return FALSE;

	DEBUG_OPERATION_START(il->debug_operation, DebugCategory::IMAGE, 3, "Image load", "path=%s, deferred=0", il->fd->path); // NOTRANSLATE: Diagnostic message.
	const gboolean started = image_loader_start_thread(il);
	if (!started) image_loader_report_result(il, DebugOperationResult::FAILED);
	return started;
}

static gboolean image_loader_start_deferred_cb(gpointer data)
{
	auto *il = static_cast<ImageLoader *>(data);
	il->idle_id = 0;
	if (!image_loader_start(il)) image_loader_emit_error(il);
	return G_SOURCE_REMOVE;
}

/**
 * @brief Let pending input supersede a selection before reading its metadata.
 *
 * Freeing the loader cancels the pending start through image_loader_stop().
 */
gboolean image_loader_start_deferred(ImageLoader *il)
{
	if (!il || !il->fd || il->idle_id || il->thread) return FALSE;
	DEBUG_OPERATION_START(il->debug_operation, DebugCategory::IMAGE, 3, "Image load", "path=%s, deferred=1", il->fd->path); // NOTRANSLATE: Diagnostic message.
	if (il->external_select)
		{
		// Keyboard repeat events can arrive after an idle callback has already run.
		il->idle_id = g_timeout_add_full(il->idle_priority, 120, image_loader_start_deferred_cb, il, nullptr);
		}
	else
		{
		il->idle_id = g_idle_add_full(il->idle_priority, image_loader_start_deferred_cb, il, nullptr);
		}
	return TRUE;
}


static constexpr const gchar *animated_pixbuf_key = "animated";

void image_loader_pixbuf_set_animated(GdkPixbuf *pixbuf)
{
	g_object_set_data(G_OBJECT(pixbuf), animated_pixbuf_key, GINT_TO_POINTER(TRUE));
}

gboolean image_loader_pixbuf_get_animated(GdkPixbuf *pixbuf)
{
	return pixbuf && g_object_get_data(G_OBJECT(pixbuf), animated_pixbuf_key);
}

/* don't forget to gdk_pixbuf_ref() it if you want to use it after g_object_unref(il) */
GdkPixbuf *image_loader_get_pixbuf(ImageLoader *il)
{
	if (!il) return nullptr;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	return il->pixbuf;
}

/**
 * @brief Speed up loading when you only need at most width x height size image,
 * only the jpeg GdkPixbuf loader benefits from it - so there is no
 * guarantee that the image will scale down to the requested size..
 */
void image_loader_set_requested_size(ImageLoader *il, gint width, gint height)
{
	if (!il) return;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	il->requested_width = width;
	il->requested_height = height;
}

void image_loader_set_buffer_size(ImageLoader *il, guint count)
{
	if (!il) return;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	il->idle_read_loop_count = count ? count : 1;
}

/**
 * @brief This only has effect if used before image_loader_start()
 * default is G_PRIORITY_DEFAULT_IDLE
 */
void image_loader_set_priority(ImageLoader *il, gint priority)
{
	if (!il) return;

	if (il->thread) return; /* can't change prio if the thread already runs */
	il->idle_priority = priority;
}


gdouble image_loader_get_percent(ImageLoader *il)
{
	if (!il) return 0.0;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	if (il->bytes_total == 0) return 0.0;

	return static_cast<gdouble>(il->bytes_read) / il->bytes_total;
}

gboolean image_loader_get_is_done(ImageLoader *il)
{
	if (!il) return FALSE;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	return il->done;
}

FileData *image_loader_get_fd(ImageLoader *il)
{
	if (!il) return nullptr;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	return il->fd;
}

gboolean image_loader_get_shrunk(ImageLoader *il)
{
	if (!il) return FALSE;

	g_autoptr(GMutexLocker) locker = g_mutex_locker_new(il->data_mutex);
	return il->shrunk;
}


/**
 *  @FIXME this can be rather slow and blocks until the size is known
 */
gboolean image_load_dimensions(FileData *fd, GqSize &dimensions)
{
	g_autoptr(ImageLoader) il = image_loader_new(fd);

	if (il) DEBUG_OPERATION_START(il->debug_operation, DebugCategory::IMAGE, 3, "Image size probe", "path=%s", fd->path); // NOTRANSLATE: Diagnostic message.
	gboolean success = image_loader_start_idle(il);
	image_loader_report_result(il, success ? DebugOperationResult::COMPLETED : DebugOperationResult::FAILED);

	if (success && il->pixbuf)
		{
		dimensions.width = gdk_pixbuf_get_width(il->pixbuf);
		dimensions.height = gdk_pixbuf_get_height(il->pixbuf);
		}
	else
		{
		dimensions = {-1, -1};
		}

	return success;
}

void free_pixels(guchar *pixels, gpointer)
{
	g_free(pixels);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
