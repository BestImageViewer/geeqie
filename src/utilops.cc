/*
 * Copyright (C) 2006 John Ellis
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

#include "utilops.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <glib-object.h>

#include <config.h>

#include "date-time.h"
#include "editors.h"
#include "exif.h"
#include "file-tree-task.h"
#include "filedata.h"
#include "filefilter.h"
#include "history-list.h"
#include "image.h"
#include "intl.h"
#include "main-defines.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "thumb-standard.h"
#include "trash.h"
#include "ui-bookmark.h"
#include "ui-file-chooser.h"
#include "ui-fileops.h"
#include "ui-misc.h"
#include "ui-utildlg.h"
#include "win32-compat.h"

namespace
{

using PathList = std::list<std::string>;

struct PixmapErrors
{
	GdkPixbuf *error;
	GdkPixbuf *warning;
	GdkPixbuf *apply;
};

constexpr gint DIALOG_DEF_IMAGE_DIM_X = 150;
constexpr gint DIALOG_DEF_IMAGE_DIM_Y = 100;

constexpr gint UTILITY_LIST_MIN_WIDTH = 250;
constexpr gint UTILITY_LIST_MIN_HEIGHT = 150;

constexpr gint DIALOG_WIDTH = 750;

/** @FIXME It would be better if the window size was auto-adjusted.
 */
constexpr gint RENAME_WINDOW_WIDTH = 625;
constexpr gint RENAME_WINDOW_HEIGHT = 635;

constexpr gint PROGRESS_WINDOW_WIDTH = 450;
constexpr gint PROGRESS_WINDOW_HEIGHT = 150;

GdkPixbuf *file_util_get_error_icon(FileData *fd, GList *list, GtkWidget *)
{
	static PixmapErrors pe = []() -> PixmapErrors
	{
		GtkIconTheme *icon_theme = gtk_icon_theme_get_for_display(gdk_display_get_default());

		constexpr gint size = 16;

		GdkPixbuf *pb_error = icon_theme_load_pixbuf_copy(icon_theme, GQ_ICON_DIALOG_ERROR, size, GTK_ICON_LOOKUP_NONE);
		GdkPixbuf *pb_warning = icon_theme_load_pixbuf_copy(icon_theme, GQ_ICON_DIALOG_WARNING, size, GTK_ICON_LOOKUP_NONE);
		GdkPixbuf *pb_apply = icon_theme_load_pixbuf_copy(icon_theme, GQ_ICON_APPLY, size, GTK_ICON_LOOKUP_NONE);

		return {pb_error, pb_warning, pb_apply};
	}();

	gint error = file_data_sc_verify_ci(fd, list);

	if (error & CHANGE_ERROR_MASK)
		{
		return pe.error;
		}

	if (error)
		{
		return pe.warning;
		}

	return pe.apply;
}

} // namespace

/*
 *--------------------------------------------------------------------------
 * Adds 1 or 2 images (if 2, side by side) to a GenericDialog
 *--------------------------------------------------------------------------
 */

static void generic_dialog_add_image(GenericDialog *gd, GtkWidget *box,
				     FileData *fd1, const gchar *header1,
				     gboolean second_image,
				     FileData *fd2, const gchar *header2,
				     gboolean show_filename)
{
	ImageWindow *imd;
	GtkWidget *preview_box = nullptr;
	GtkWidget *vbox;
	GtkWidget *label = nullptr;

	if (!box) box = gd->vbox;

	if (second_image)
		{
		preview_box = pref_box_new(box, FALSE, GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
		}

	/* image 1 */

	vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	if (preview_box)
		{
		GtkWidget *sep;

		gtk_box_append(GTK_BOX(preview_box), vbox);

		sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
		gtk_box_append(GTK_BOX(preview_box), sep);
		}
	else
		{
		if (gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL)
			{
			gtk_widget_set_margin_end(vbox, PREF_PAD_GAP);
			}
		else
			{
			gtk_widget_set_margin_bottom(vbox, PREF_PAD_GAP);
			}
		gtk_box_append(GTK_BOX(box), vbox);
		}

	if (header1)
		{
		GtkWidget *head;

		head = pref_label_new(vbox, header1);
		pref_label_bold(head, TRUE, FALSE);
		gtk_label_set_xalign(GTK_LABEL(head), 0.0);
		gtk_label_set_yalign(GTK_LABEL(head), 0.5);
		}

	imd = image_new(FALSE);
	g_object_set(imd->pr, "zoom_expand", FALSE, NULL);
	gtk_widget_set_size_request(imd->widget, DIALOG_DEF_IMAGE_DIM_X, DIALOG_DEF_IMAGE_DIM_Y);
	gtk_widget_set_hexpand(imd->widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(imd->widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(vbox), imd->widget);
	image_change_fd(imd, fd1, 0.0);

	if (show_filename)
		{
		label = pref_label_new(vbox, (fd1 == nullptr) ? "" : fd1->name);
		}

	/* only the first image is stored (for use in gd_image_set) */
	g_object_set_data(G_OBJECT(gd->dialog), "img_image", imd);
	g_object_set_data(G_OBJECT(gd->dialog), "img_label", label);


	/* image 2 */

	if (preview_box)
		{
		vbox = pref_box_new(preview_box, TRUE, GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

		if (header2)
			{
			GtkWidget *head;

			head = pref_label_new(vbox, header2);
			pref_label_bold(head, TRUE, FALSE);
			gtk_label_set_xalign(GTK_LABEL(head), 0.0);
			gtk_label_set_yalign(GTK_LABEL(head), 0.5);
			}

		imd = image_new(FALSE);
		g_object_set(imd->pr, "zoom_expand", FALSE, NULL);
		gtk_widget_set_size_request(imd->widget, DIALOG_DEF_IMAGE_DIM_X, DIALOG_DEF_IMAGE_DIM_Y);
		gtk_widget_set_hexpand(imd->widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
		gtk_widget_set_vexpand(imd->widget, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
		gtk_box_append(GTK_BOX(vbox), imd->widget);
		if (fd2) image_change_fd(imd, fd2, 0.0);

		if (show_filename)
			{
			label = pref_label_new(vbox, (fd2 == nullptr) ? "" : fd2->name);
			}
		g_object_set_data(G_OBJECT(gd->dialog), "img_image2", imd);
		g_object_set_data(G_OBJECT(gd->dialog), "img_label2", label);
		}
}

/*
 *--------------------------------------------------------------------------
 * Wrappers to aid in setting additional dialog properties (unde mouse, etc.)
 *--------------------------------------------------------------------------
 */

/**
 * @brief
 * @param title
 * @param role
 * @param parent
 * @param auto_close
 * @param cancel_cb
 * @param data
 * @returns
 *
 * \image html file_util_gen_dlg.png 'Typical implementation' width=200
 */
GenericDialog *file_util_gen_dlg(const gchar *title,
				 const gchar *role,
				 GtkWidget *parent, gboolean auto_close,
				 void (*cancel_cb)(GenericDialog *, gpointer), gpointer data)
{
	GenericDialog *gd;

	gd = generic_dialog_new(title, role, parent, auto_close, cancel_cb, data);

	return gd;
}

/* this warning dialog is copied from SLIK's ui_utildg.c,
 * because it does not have a mouse center option,
 * and we must center it before show, implement it here.
 */
GenericDialog *file_util_warning_dialog(const gchar *heading, const gchar *message,
					const gchar *icon_name, GtkWidget *parent)
{
	GenericDialog *gd;

	gd = file_util_gen_dlg(heading, "warning", parent, TRUE, nullptr, nullptr);
	generic_dialog_add_message(gd, icon_name, heading, message, TRUE);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK", generic_dialog_dummy_cb, TRUE);

	gtk_window_present(GTK_WINDOW(gd->dialog));

	return gd;
}

static gint filename_base_length(const gchar *name)
{
	gint n;

	if (!name) return 0;

	n = strlen(name);

	if (filter_name_exists(name))
		{
		const gchar *ext;

		ext = registered_extension_from_path(name);
		if (ext) n -= strlen(ext);
		}

	return n;
}




enum class UtilityType {
	COPY,
	MOVE,
	RENAME,
	RENAME_FOLDER,
	EDITOR,
	FILTER,
	DELETE,
	DELETE_FILE,
	DELETE_LINK,
	DELETE_FOLDER,
	WRITE_METADATA
};

enum class UtilityPhase {
	START = 0,
	INTERMEDIATE,
	ENTERING,
	CHECKED,
	DONE,
	CANCEL,
	DISCARD
};

enum {
	UTILITY_RENAME = 0,
	UTILITY_RENAME_AUTO,
	UTILITY_RENAME_FORMATTED
};

struct UtilityDataMessages {
	const gchar *title;
	const gchar *question;
	const gchar *desc_flist;
	const gchar *desc_source_fd;
	const gchar *fail;
};

struct UtilityData {
	UtilityType type;
	UtilityPhase phase;

	FileData *dir_fd;
	GList *content_list;
	GList *flist;
	FileTreeStats directory_stats;
	GtkWidget *directory_parent_ref;
	TrashSettings *directory_trash_settings;

	FileData *sel_fd;

	GtkWidget *parent;
	GenericDialog *gd;

	guint update_idle_id; /* event source id */
	guint perform_idle_id; /* event source id */

	gboolean full_paths;
	gboolean with_sidecars; /* operate on grouped or single files; TRUE = use file_data_sc_, FALSE = use file_data_ functions */

	/* alternative dialog parts */
	GtkWidget *notebook;

	UtilityDataMessages messages;

	/* helper entries for various modes */
	GtkWidget *rename_entry;
	GtkWidget *rename_label;
	GtkWidget *auto_entry_front;
	GtkWidget *auto_entry_end;
	GtkWidget *auto_spin_start;
	GtkWidget *auto_spin_pad;
	GtkWidget *format_entry;
	GtkWidget *format_spin;

	GtkWidget *listview;


	gchar *dest_path;

	/* data for the operation itself, internal or external */
	gboolean external; /* TRUE for external command, FALSE for internal */

	gchar *external_command;
	gpointer resume_data;

	FileUtilDoneFunc done_func;
	void (*details_func)(UtilityData *ud, FileData *fd);
	gboolean (*finalize_func)(FileData *fd);
	gboolean (*discard_func)(FileData *fd);

	/* progress dialog */
	GenericDialog *progress_gd;
	GtkWidget *progress_label;
	GtkWidget *progress_bar;
	GtkWidget *progress_spinner;
	GtkWidget *progress_button_stop;
	GtkWidget *progress_button_close;
	gint files_completed;
	gint files_total;
	gboolean cancelled;
};

enum {
	UTILITY_COLUMN_FD = 0,
	UTILITY_COLUMN_PIXBUF,
	UTILITY_COLUMN_PATH,
	UTILITY_COLUMN_NAME,
	UTILITY_COLUMN_SIDECARS,
	UTILITY_COLUMN_DEST_PATH,
	UTILITY_COLUMN_DEST_NAME,
	UTILITY_COLUMN_COUNT
};

namespace
{

struct UtilityListItem
{
	GObject parent_instance;
	FileData *fd;
	GdkTexture *texture;
	gchar *path;
	gchar *name;
	gchar *sidecars;
	gchar *dest_path;
	gchar *dest_name;
};

struct UtilityListItemClass
{
	GObjectClass parent_class;
};

constexpr gchar UTILITY_LIST_STORE_DATA[] = "utility-list-store";
constexpr gchar UTILITY_LIST_ITEM_DATA[] = "utility-list-item";
constexpr gchar UTILITY_LIST_VIEW_DATA[] = "utility-list-view";
constexpr gchar UTILITY_LIST_REORDERABLE_DATA[] = "utility-list-reorderable";
constexpr gchar UTILITY_COLUMN_DATA[] = "utility-column-data";
constexpr gchar UTILITY_COLUMN_INDEX_DATA[] = "utility-column-index";
constexpr gchar UTILITY_ITEM_CHANGED_HANDLER_DATA[] = "utility-item-changed-handler";

enum
{
	UTILITY_LIST_ITEM_CHANGED,
	UTILITY_LIST_ITEM_LAST_SIGNAL
};

guint utility_list_item_signals[UTILITY_LIST_ITEM_LAST_SIGNAL];

struct UtilityColumnData
{
	GtkWidget *view;
	gint column;
};

G_DEFINE_TYPE(UtilityListItem, utility_list_item, G_TYPE_OBJECT)

void utility_list_item_finalize(GObject *object)
{
	auto *item = reinterpret_cast<UtilityListItem *>(object);
	g_clear_object(&item->texture);
	g_free(item->path);
	g_free(item->name);
	g_free(item->sidecars);
	g_free(item->dest_path);
	g_free(item->dest_name);

	G_OBJECT_CLASS(utility_list_item_parent_class)->finalize(object);
}

void utility_list_item_class_init(UtilityListItemClass *item_class)
{
	GObjectClass *object_class = G_OBJECT_CLASS(item_class);
	object_class->finalize = utility_list_item_finalize;

	utility_list_item_signals[UTILITY_LIST_ITEM_CHANGED] =
		g_signal_new("changed", G_TYPE_FROM_CLASS(item_class), G_SIGNAL_RUN_LAST,
			     0, nullptr, nullptr, nullptr, G_TYPE_NONE, 0);
}

void utility_list_item_init(UtilityListItem *)
{
}

GdkTexture *utility_texture_new_from_pixbuf(GdkPixbuf *pixbuf)
{
	if (!pixbuf) return nullptr;

	const gint height = gdk_pixbuf_get_height(pixbuf);
	const gsize stride = gdk_pixbuf_get_rowstride(pixbuf);
	g_autoptr(GBytes) bytes = g_bytes_new_with_free_func(gdk_pixbuf_read_pixels(pixbuf), stride * height,
	                                                     g_object_unref, g_object_ref(pixbuf));
	const GdkMemoryFormat format = gdk_pixbuf_get_has_alpha(pixbuf) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8;

	return gdk_memory_texture_new(gdk_pixbuf_get_width(pixbuf), height, format, bytes, stride);
}

UtilityListItem *utility_list_item_new(FileData *fd, GdkPixbuf *pixbuf, const gchar *sidecars)
{
	auto *item = reinterpret_cast<UtilityListItem *>(g_object_new(utility_list_item_get_type(), nullptr));
	item->fd = fd;
	item->texture = utility_texture_new_from_pixbuf(pixbuf);
	item->path = g_strdup(fd->path);
	item->name = g_strdup(fd->name);
	item->sidecars = g_strdup(sidecars);
	item->dest_path = g_strdup(fd->change ? fd->change->dest : "error");
	item->dest_name = g_strdup(fd->change ? filename_from_path(fd->change->dest) : "error");

	return item;
}

} // namespace

struct UtilityDelayData {
	UtilityType type;
	UtilityPhase phase;
	GList *flist;
	gchar *dest_path;
	gchar *editor_key;
	GtkWidget *parent;
	guint idle_id; /* event source id */
	};

static void label_set_text(GtkWidget *label, const FileData *fd)
{
	if (!label) return;

	g_autofree gchar *size_buf = text_from_size(fd->size);
	g_autofree gchar *buf = g_strjoin("\n", text_from_time(fd->date), size_buf, NULL);
	gtk_label_set_text(GTK_LABEL(label), buf);
}

static void generic_dialog_image_set(UtilityData *ud, FileData *fd)
{
	auto *imd = static_cast<ImageWindow *>(g_object_get_data(G_OBJECT(ud->gd->dialog), "img_image"));
	if (!imd) return;

	auto *label = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(ud->gd->dialog), "img_label"));

	image_change_fd(imd, fd, 0.0);

	label_set_text(label, fd);

	if (ud->type == UtilityType::RENAME || ud->type == UtilityType::COPY || ud->type == UtilityType::MOVE)
		{
		auto *imd2 = static_cast<ImageWindow *>(g_object_get_data(G_OBJECT(ud->gd->dialog), "img_image2"));
		if (!imd2) return;

		auto *label2 = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(ud->gd->dialog), "img_label2"));

		if (isfile(fd->change->dest))
			{
			FileDataRef fd2 = FileData::new_group(fd->change->dest);
			image_change_fd(imd2, fd2, 0.0);
			if (fd->change->dest)
				{
				label_set_text(label2, fd2);
				}
			}
		else
			{
			image_change_fd(imd2, nullptr, 0.0);
			if (label2) gtk_label_set_text(GTK_LABEL(label2), "");
			}
		}
}

static gboolean file_util_write_metadata_first(UtilityType type, UtilityPhase phase, GList *flist, const gchar *dest_path, const gchar *editor_key, GtkWidget *parent);

static UtilityData *file_util_data_new(UtilityType type)
{
	UtilityData *ud;

	ud = g_new0(UtilityData, 1);

	ud->type = type;
	ud->phase = UtilityPhase::START;

	return ud;
}

static void file_util_data_free(UtilityData *ud)
{
	if (!ud) return;

	if (ud->update_idle_id) g_source_remove(ud->update_idle_id);
	if (ud->perform_idle_id) g_source_remove(ud->perform_idle_id);

	file_data_unref(ud->dir_fd);
	file_data_list_free(ud->content_list);
	g_clear_object(&ud->directory_parent_ref);
	delete ud->directory_trash_settings;
	file_data_list_free(ud->flist);

	if (ud->gd) generic_dialog_close(ud->gd);
	if (ud->progress_gd) generic_dialog_close(ud->progress_gd);

	g_free(ud->dest_path);
	g_free(ud->external_command);

	g_free(ud);
}

static GListStore *file_util_dialog_list_store(GtkWidget *view)
{
	return static_cast<GListStore *>(g_object_get_data(G_OBJECT(view), UTILITY_LIST_STORE_DATA));
}

static GdkContentProvider *file_util_list_drag_prepare(GtkDragSource *source, gdouble, gdouble, gpointer)
{
	GtkWidget *child = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
	auto *view = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(child), UTILITY_LIST_VIEW_DATA));
	if (!GPOINTER_TO_INT(g_object_get_data(G_OBJECT(view), UTILITY_LIST_REORDERABLE_DATA))) return nullptr;

	auto *list_item = static_cast<GtkListItem *>(g_object_get_data(G_OBJECT(child), UTILITY_LIST_ITEM_DATA));
	auto *item = static_cast<UtilityListItem *>(gtk_list_item_get_item(list_item));
	return item ? gdk_content_provider_new_typed(utility_list_item_get_type(), item) : nullptr;
}

static gboolean file_util_list_drop(GtkDropTarget *target, const GValue *value, gdouble, gdouble y, gpointer)
{
	GtkWidget *child = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
	auto *view = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(child), UTILITY_LIST_VIEW_DATA));
	if (!GPOINTER_TO_INT(g_object_get_data(G_OBJECT(view), UTILITY_LIST_REORDERABLE_DATA))) return FALSE;

	auto *source_item = static_cast<UtilityListItem *>(g_value_get_object(value));
	auto *target_list_item = static_cast<GtkListItem *>(g_object_get_data(G_OBJECT(child), UTILITY_LIST_ITEM_DATA));
	const guint target_position = gtk_list_item_get_position(target_list_item);
	if (!source_item || target_position == GTK_INVALID_LIST_POSITION) return FALSE;

	GListStore *store = file_util_dialog_list_store(view);
	const guint count = g_list_model_get_n_items(G_LIST_MODEL(store));
	guint source_position = GTK_INVALID_LIST_POSITION;
	for (guint position = 0; position < count; position++)
		{
		g_autoptr(GObject) object = static_cast<GObject *>(g_list_model_get_item(G_LIST_MODEL(store), position));
		if (object == G_OBJECT(source_item))
			{
			source_position = position;
			break;
			}
		}
	if (source_position == GTK_INVALID_LIST_POSITION) return FALSE;

	guint insert_position = target_position;
	if (y >= gtk_widget_get_height(child) / 2.0) insert_position++;
	if (source_position < insert_position) insert_position--;
	if (source_position == insert_position) return TRUE;

	g_object_ref(source_item);
	g_list_store_remove(store, source_position);
	g_list_store_insert(store, insert_position, source_item);
	g_object_unref(source_item);
	return TRUE;
}

static void file_util_list_factory_setup(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer)
{
	auto *column_data = static_cast<UtilityColumnData *>(g_object_get_data(G_OBJECT(factory), UTILITY_COLUMN_DATA));
	const gint column = column_data->column;
	GtkWidget *child = column == UTILITY_COLUMN_PIXBUF ? gtk_image_new() : gtk_label_new(nullptr);
	if (column != UTILITY_COLUMN_PIXBUF) gtk_label_set_xalign(GTK_LABEL(child), 0.0);
	g_object_set_data(G_OBJECT(child), UTILITY_LIST_ITEM_DATA, list_item);
	g_object_set_data(G_OBJECT(child), UTILITY_LIST_VIEW_DATA, column_data->view);
	g_object_set_data(G_OBJECT(child), UTILITY_COLUMN_INDEX_DATA, GINT_TO_POINTER(column));

	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, GDK_ACTION_MOVE);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(file_util_list_drag_prepare), nullptr);
	gtk_widget_add_controller(child, GTK_EVENT_CONTROLLER(drag_source));

	GtkDropTarget *drop_target = gtk_drop_target_new(utility_list_item_get_type(), GDK_ACTION_MOVE);
	g_signal_connect(drop_target, "drop", G_CALLBACK(file_util_list_drop), nullptr);
	gtk_widget_add_controller(child, GTK_EVENT_CONTROLLER(drop_target));

	gtk_list_item_set_child(list_item, child);
}

static void file_util_list_item_update(UtilityListItem *item, GtkWidget *child)
{
	const gint column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(child), UTILITY_COLUMN_INDEX_DATA));

	if (column == UTILITY_COLUMN_PIXBUF)
		{
		gtk_image_set_from_paintable(GTK_IMAGE(child), item->texture ? GDK_PAINTABLE(item->texture) : nullptr);
		return;
		}

	const gchar *value = nullptr;
	switch (column)
		{
		case UTILITY_COLUMN_PATH: value = item->path; break;
		case UTILITY_COLUMN_NAME: value = item->name; break;
		case UTILITY_COLUMN_SIDECARS: value = item->sidecars; break;
		case UTILITY_COLUMN_DEST_PATH: value = item->dest_path; break;
		case UTILITY_COLUMN_DEST_NAME: value = item->dest_name; break;
		default: g_assert_not_reached();
		}
	gtk_label_set_text(GTK_LABEL(child), value ? value : "");
}

static void file_util_list_factory_bind(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer)
{
	auto *item = static_cast<UtilityListItem *>(gtk_list_item_get_item(list_item));
	GtkWidget *child = gtk_list_item_get_child(list_item);
	const gulong handler_id = g_signal_connect(item, "changed", G_CALLBACK(file_util_list_item_update), child);
	g_object_set_data(G_OBJECT(list_item), UTILITY_ITEM_CHANGED_HANDLER_DATA, GSIZE_TO_POINTER(handler_id));
	file_util_list_item_update(item, child);
}

static void file_util_list_factory_unbind(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer)
{
	auto *item = static_cast<UtilityListItem *>(gtk_list_item_get_item(list_item));
	const gulong handler_id = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(list_item), UTILITY_ITEM_CHANGED_HANDLER_DATA));
	if (item && handler_id) g_signal_handler_disconnect(item, handler_id);
	g_object_set_data(G_OBJECT(list_item), UTILITY_ITEM_CHANGED_HANDLER_DATA, nullptr);
}

static GtkColumnViewColumn *file_util_dialog_add_list_column(GtkWidget *view, const gchar *text, gboolean image, gint n)
{
	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
	auto *column_data = g_new(UtilityColumnData, 1);
	column_data->view = view;
	column_data->column = n;
	g_object_set_data_full(G_OBJECT(factory), UTILITY_COLUMN_DATA, column_data, g_free);
	g_signal_connect(factory, "setup", G_CALLBACK(file_util_list_factory_setup), nullptr);
	g_signal_connect(factory, "bind", G_CALLBACK(file_util_list_factory_bind), nullptr);
	g_signal_connect(factory, "unbind", G_CALLBACK(file_util_list_factory_unbind), nullptr);

	GtkColumnViewColumn *column = gtk_column_view_column_new(text, factory);
	if (image)
		{
		gtk_column_view_column_set_fixed_width(column, 20);
		}
	else
		{
		gtk_column_view_column_set_expand(column, TRUE);
		gtk_column_view_column_set_resizable(column, TRUE);
		}
	gtk_column_view_append_column(GTK_COLUMN_VIEW(view), column);
	g_object_unref(column);

	return column;
}

static void file_util_dialog_list_select(GtkWidget *view, gint n)
{
	auto *selection = GTK_SINGLE_SELECTION(gtk_column_view_get_model(GTK_COLUMN_VIEW(view)));
	if (n >= 0 && static_cast<guint>(n) < g_list_model_get_n_items(G_LIST_MODEL(file_util_dialog_list_store(view))))
		{
		gtk_single_selection_set_selected(selection, n);
		}
}

static GtkWidget *file_util_dialog_add_list(GtkWidget *box, GList *list, gboolean full_paths, gboolean with_sidecars)
{
	GtkWidget *view;
	GListStore *store;

	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box), scrolled);

	store = g_list_store_new(utility_list_item_get_type());
	GtkSingleSelection *selection = gtk_single_selection_new(G_LIST_MODEL(g_object_ref(store)));
	gtk_single_selection_set_autoselect(selection, FALSE);
	gtk_single_selection_set_can_unselect(selection, TRUE);
	view = gtk_column_view_new(GTK_SELECTION_MODEL(selection));
	g_object_set_data_full(G_OBJECT(view), UTILITY_LIST_STORE_DATA, g_object_ref(store), g_object_unref);

	file_util_dialog_add_list_column(view, "", TRUE, UTILITY_COLUMN_PIXBUF);

	if (full_paths)
		{
		file_util_dialog_add_list_column(view, _("Path"), FALSE, UTILITY_COLUMN_PATH);
		}
	else
		{
		file_util_dialog_add_list_column(view, _("Name"), FALSE, UTILITY_COLUMN_NAME);
		}

	gtk_widget_set_size_request(view, UTILITY_LIST_MIN_WIDTH, UTILITY_LIST_MIN_HEIGHT);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), view);

	while (list)
		{
		auto fd = static_cast<FileData *>(list->data);
		g_autofree gchar *sidecars = with_sidecars ? file_data_sc_list_to_string(fd) : nullptr;
		GdkPixbuf *icon = file_util_get_error_icon(fd, list, view);
		UtilityListItem *item = utility_list_item_new(fd, icon, sidecars);
		g_list_store_append(store, item);
		g_object_unref(item);

		list = list->next;
		}

	g_object_unref(store);
	return view;
}


static gboolean file_util_perform_ci_internal(gpointer data);
static void file_util_dialog_run(UtilityData *ud);
static gint file_util_perform_ci_cb(gpointer resume_data, EditorFlags flags, GList *list, gpointer data);

/* call file_util_perform_ci_internal or start_editor_from_filelist_full */


static void file_util_resume_cb(GenericDialog *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	if (ud->external)
		editor_resume(ud->resume_data);
	else
		file_util_perform_ci_internal(ud);
}

static void file_util_abort_cb(GenericDialog *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	if (ud->external)
		editor_skip(ud->resume_data);
	else
		file_util_perform_ci_cb(nullptr, EDITOR_ERROR_SKIPPED, ud->flist, ud);

}

/* Progress dialog functions */

static void file_util_progress_close_cb(GenericDialog *gd, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);

	generic_dialog_close(gd);
	ud->progress_gd = nullptr;
	ud->progress_label = nullptr;
	ud->progress_bar = nullptr;
	ud->progress_spinner = nullptr;
	ud->progress_button_stop = nullptr;
	ud->progress_button_close = nullptr;
}

static void file_util_progress_cancel_cb(GenericDialog *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	ud->cancelled = TRUE;

	if (ud->progress_button_stop)
		gtk_widget_set_sensitive(ud->progress_button_stop, FALSE);
	if (ud->progress_label)
		gtk_label_set_text(GTK_LABEL(ud->progress_label), _("Cancelling…"));
}

static void file_util_progress_enable_close(UtilityData *ud)
{
	if (!ud->progress_gd) return;

	ud->progress_gd->cancel_cb = file_util_progress_close_cb;

	if (ud->progress_spinner)
		gtk_spinner_stop(GTK_SPINNER(ud->progress_spinner));
	if (ud->progress_button_stop)
		gtk_widget_set_sensitive(ud->progress_button_stop, FALSE);
	if (ud->progress_button_close)
		gtk_widget_set_sensitive(ud->progress_button_close, TRUE);
}

static void file_util_progress_window_new(UtilityData *ud)
{
	GtkWidget *hbox;
	const gchar *title = nullptr;

	/* Don't show progress for very few files */
	if (ud->files_total < 2) return;

	/* Determine dialog title based on operation type */
	switch (ud->type)
		{
		case UtilityType::COPY:
			title = _("Copying files");
			break;
		case UtilityType::MOVE:
			title = _("Moving files");
			break;
		case UtilityType::DELETE:
		case UtilityType::DELETE_FILE:
		case UtilityType::DELETE_LINK:
		case UtilityType::DELETE_FOLDER:
			title = _("Deleting files");
			break;
		case UtilityType::RENAME:
			title = _("Renaming files");
			break;
		default:
			title = _("Processing files");
			break;
		}

	ud->progress_gd = file_util_gen_dlg(title, "file_operation_progress", ud->parent, FALSE, nullptr, ud);

	ud->progress_button_stop = generic_dialog_add_button(ud->progress_gd, GQ_ICON_STOP, _("Stop"),
	                                                      file_util_progress_cancel_cb, FALSE);
	gtk_widget_set_sensitive(ud->progress_button_stop, TRUE);

	ud->progress_button_close = generic_dialog_add_button(ud->progress_gd, GQ_ICON_CLOSE, _("Close"),
	                                                       file_util_progress_close_cb, TRUE);
	gtk_widget_set_sensitive(ud->progress_button_close, FALSE);

	/* Status label */
	ud->progress_label = gtk_label_new(_("Starting…"));
	gtk_label_set_xalign(GTK_LABEL(ud->progress_label), 0.0);
	gtk_label_set_ellipsize(GTK_LABEL(ud->progress_label), PANGO_ELLIPSIZE_MIDDLE);
	if (gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(ud->progress_gd->vbox))) == GTK_ORIENTATION_HORIZONTAL)
		{
		gtk_widget_set_margin_end(ud->progress_label, 5);
		}
	else
		{
		gtk_widget_set_margin_bottom(ud->progress_label, 5);
		}
	gtk_box_append(GTK_BOX(ud->progress_gd->vbox), ud->progress_label);

	/* Progress bar and spinner in hbox */
	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(ud->progress_gd->vbox), hbox);

	ud->progress_bar = gtk_progress_bar_new();
	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ud->progress_bar), 0.0);
	gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(ud->progress_bar), TRUE);
	gtk_widget_set_hexpand(ud->progress_bar, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(ud->progress_bar, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(hbox), ud->progress_bar);

	ud->progress_spinner = gtk_spinner_new();
	gtk_spinner_start(GTK_SPINNER(ud->progress_spinner));
	if (gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_HORIZONTAL)
		{
		gtk_widget_set_margin_end(ud->progress_spinner, 5);
		}
	else
		{
		gtk_widget_set_margin_bottom(ud->progress_spinner, 5);
		}
	gtk_box_append(GTK_BOX(hbox), ud->progress_spinner);

	/* Set default window size */
	gtk_window_set_default_size(GTK_WINDOW(ud->progress_gd->dialog), PROGRESS_WINDOW_WIDTH, PROGRESS_WINDOW_HEIGHT);

	gtk_window_present(GTK_WINDOW(ud->progress_gd->dialog));
}

static void file_util_progress_update(UtilityData *ud)
{
	if (!ud->progress_gd) return;

	gdouble fraction = (ud->files_total > 0) ? static_cast<gdouble>(ud->files_completed) / ud->files_total : 0.0;

	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ud->progress_bar), fraction);

	g_autofree gchar *progress_text = g_strdup_printf(_("%d of %d files"), ud->files_completed, ud->files_total);
	gtk_progress_bar_set_text(GTK_PROGRESS_BAR(ud->progress_bar), progress_text);

	/* Update current file label if we have a current file */
	if (ud->flist && ud->flist->data)
		{
		auto fd = static_cast<FileData *>(ud->flist->data);
		g_autofree gchar *label_text = nullptr;

		/* Show sidecars (e.g., RAW+JPG) if processing with sidecars */
		if (ud->with_sidecars && fd->sidecar_files)
			{
			g_autofree gchar *sidecars = file_data_sc_list_to_string(fd);
			label_text = g_strdup_printf(_("Processing: %s %s"), fd->name, sidecars);
			}
		else
			{
			label_text = g_strdup_printf(_("Processing: %s"), fd->name);
			}

		gtk_label_set_text(GTK_LABEL(ud->progress_label), label_text);
		}
}

static void file_util_progress_close(UtilityData *ud)
{
	if (!ud->progress_gd) return;

	/* Update to show completion */
	if (ud->cancelled)
		{
		gtk_label_set_text(GTK_LABEL(ud->progress_label), _("Operation cancelled"));
		}
	else
		{
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(ud->progress_bar), 1.0);
		g_autofree gchar *text = g_strdup_printf(_("%d files completed"), ud->files_total);
		gtk_progress_bar_set_text(GTK_PROGRESS_BAR(ud->progress_bar), text);
		gtk_label_set_text(GTK_LABEL(ud->progress_label), _("Operation completed"));
		}

	file_util_progress_enable_close(ud);
}


static gint file_util_perform_ci_cb(gpointer resume_data, EditorFlags flags, GList *list, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	gint ret = EDITOR_CB_CONTINUE;

	ud->resume_data = resume_data;

	if (editor_errors_but_skipped(flags))
		{
		g_autoptr(GString) msg = g_string_new(editor_get_error_str(flags));
		g_string_append(msg, "\n");
		g_string_append(msg, ud->messages.fail);
		g_string_append(msg, "\n");

		while (list)
			{
			auto fd = static_cast<FileData *>(list->data);

			g_string_append(msg, fd->path);
			g_string_append(msg, "\n");
			list = list->next;
			}

		if (resume_data)
			{
			g_string_append(msg, _("\n Continue multiple file operation?"));
			GenericDialog *d = file_util_gen_dlg(ud->messages.fail, "dlg_confirm",
			                                     nullptr, TRUE,
			                                     file_util_abort_cb, ud);

			generic_dialog_add_message(d, GQ_ICON_DIALOG_WARNING, nullptr, msg->str, TRUE);

			generic_dialog_add_button(d, GQ_ICON_GO_NEXT, _("Co_ntinue"),
						  file_util_resume_cb, TRUE);
			gtk_window_present(GTK_WINDOW(d->dialog));
			ret = EDITOR_CB_SUSPEND;
			}
		else
			{
			file_util_warning_dialog(ud->messages.fail, msg->str, GQ_ICON_DIALOG_ERROR, nullptr);
			}
		}


	while (list)  /* be careful, file_util_perform_ci_internal can pass ud->flist as list */
		{
		auto fd = static_cast<FileData *>(list->data);
		list = list->next;

		if (!editor_errors(flags)) /* files were successfully deleted, call the maint functions */
			{
			if (ud->with_sidecars)
				file_data_sc_apply_ci(fd);
			else
				file_data_apply_ci(fd);
			}

		ud->flist = g_list_remove(ud->flist, fd);

		if (ud->finalize_func)
			{
			ud->finalize_func(fd);
			}

		if (ud->with_sidecars)
			file_data_sc_free_ci(fd);
		else
			file_data_free_ci(fd);
		file_data_unref(fd);

		/* Update progress */
		ud->files_completed++;
		file_util_progress_update(ud);
		}

	if (!resume_data) /* end of the list */
		{
		ud->phase = UtilityPhase::DONE;
		file_util_progress_close(ud);
		file_util_dialog_run(ud);
		}

	return ret;
}


/*
 * Perform the operation described by FileDataChangeInfo on all files in the list
 * it is an alternative to start_editor_from_filelist_full, it should use similar interface
 */


static gboolean file_util_perform_ci_internal(gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);

	if (!ud->perform_idle_id)
		{
		/* this function was called directly
		   just setup idle callback and wait until we are called again
		*/

		/* this is removed when ud is destroyed */
		ud->perform_idle_id = g_idle_add(file_util_perform_ci_internal, ud);
		return G_SOURCE_CONTINUE;
		}

	/* Initialize progress dialog on first call */
	if (ud->files_total == 0 && ud->flist)
		{
		ud->files_total = g_list_length(ud->flist);
		ud->files_completed = 0;
		file_util_progress_window_new(ud);
		}

	/* Check if operation was cancelled */
	if (ud->cancelled)
		{
		file_util_perform_ci_cb(nullptr, EDITOR_ERROR_SKIPPED, ud->flist, ud);
		return G_SOURCE_REMOVE;
		}

	g_assert(ud->flist);

	if (ud->flist)
		{
		gint ret;

		/* take a single entry each time, this allows better control over the operation */
		GList *single_entry = g_list_append(nullptr, ud->flist->data);
		gboolean last = !ud->flist->next;
		EditorFlags status = EDITOR_ERROR_STATUS;

		if (ud->with_sidecars ? file_data_sc_perform_ci(static_cast<FileData *>(single_entry->data))
		                      : file_data_perform_ci(static_cast<FileData *>(single_entry->data)))
			status = static_cast<EditorFlags>(0); /* OK */

		ret = file_util_perform_ci_cb(GINT_TO_POINTER(!last), status, single_entry, ud);
		g_list_free(single_entry);

		if (ret == EDITOR_CB_SUSPEND || last) return G_SOURCE_REMOVE;

		if (ret == EDITOR_CB_SKIP)
			{
			file_util_perform_ci_cb(nullptr, EDITOR_ERROR_SKIPPED, ud->flist, ud);
			return G_SOURCE_REMOVE;
			}
		}

	return G_SOURCE_CONTINUE;
}

static void file_util_perform_ci_dir(UtilityData *ud, gboolean internal, gboolean ext_result)
{
	switch (ud->type)
		{
		case UtilityType::DELETE_FILE:
		case UtilityType::DELETE_LINK:
		case UtilityType::DELETE_FOLDER:
			{
			if (internal)
				{
				const auto settings = *ud->directory_trash_settings;
				const std::string path = ud->dir_fd->path;
				auto report = std::make_shared<TrashReport>();
				file_tree_task_run(ud->messages.title, ud->parent,
					[path, settings, report](FileTreeOperation *operation, GError **error)
						{
						return file_util_safe_unlink_full(path.c_str(), settings, operation, *report, error);
						},
					[ud, report](gboolean success, const GError *error)
						{
						file_util_trash_report(*report);
						if (success) file_data_apply_ci(ud->dir_fd);
						else
							{
							file_data_send_notification(ud->dir_fd, NOTIFY_REREAD);
							const gchar *format = ud->type == UtilityType::DELETE_FILE ? _("Unable to finish deleting file:\n%s\n\n%s") :
							                                                            _("Unable to finish deleting folder:\n%s\n\n%s");
							g_autofree gchar *text = g_strdup_printf(format,
							                                          ud->dir_fd->path, error ? error->message : _("Unknown error"));
							const gchar *cancelled = ud->type == UtilityType::DELETE_FILE ? _("File deletion cancelled") : _("Folder deletion cancelled");
							file_util_warning_dialog(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) ? cancelled : ud->messages.fail, text, GQ_ICON_DIALOG_ERROR, nullptr);
							}
						file_data_free_ci(ud->dir_fd);
						ud->phase = UtilityPhase::DONE;
						file_util_dialog_run(ud);
						});
				return;
				}
			if (ext_result) file_data_apply_ci(ud->dir_fd);
			else file_util_warning_dialog(ud->messages.fail, ud->dir_fd->path, GQ_ICON_DIALOG_ERROR, nullptr);
			file_data_free_ci(ud->dir_fd);
			break;
			}
		case UtilityType::RENAME_FOLDER:
			{
			FileData *fail = nullptr;
			GList *work;
			g_assert(ud->dir_fd->sidecar_files == nullptr); // directories should not have sidecars

			if ((internal && file_data_sc_perform_ci(ud->dir_fd)) ||
			    (!internal && ext_result))
				{
				file_data_sc_apply_ci(ud->dir_fd);
				}
			else
				{
				fail = file_data_ref(ud->dir_fd);
				}


			work = ud->content_list;
			while (work)
				{
				FileData *fd;

				fd = static_cast<FileData *>(work->data);
				work = work->next;

				if (!fail)
					{
					file_data_sc_apply_ci(fd);
					}
				file_data_sc_free_ci(fd);
				}

			if (fail)
				{
				g_autofree gchar *text = g_strdup_printf("%s:\n\n%s", ud->messages.fail, ud->dir_fd->path);
				file_util_warning_dialog(ud->messages.fail, text, GQ_ICON_DIALOG_ERROR, nullptr);

				file_data_unref(fail);
				}
			break;
			}
		default:
			g_warning("unhandled operation");
		}
	ud->phase = UtilityPhase::DONE;
	file_util_dialog_run(ud);
}

static gint file_util_perform_ci_dir_cb(gpointer, EditorFlags flags, GList *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	file_util_perform_ci_dir(ud, FALSE, !editor_errors_but_skipped(flags));
	return EDITOR_CB_CONTINUE; /* does not matter, there was just single directory */
}

static void file_util_perform_ci(UtilityData *ud)
{
	switch (ud->type)
		{
		case UtilityType::COPY:
			ud->external_command = g_strdup(CMD_COPY);
			break;
		case UtilityType::MOVE:
			ud->external_command = g_strdup(CMD_MOVE);
			break;
		case UtilityType::RENAME:
		case UtilityType::RENAME_FOLDER:
			ud->external_command = g_strdup(CMD_RENAME);
			break;
		case UtilityType::DELETE:
		case UtilityType::DELETE_FILE:
		case UtilityType::DELETE_LINK:
		case UtilityType::DELETE_FOLDER:
			ud->external_command = g_strdup(CMD_DELETE);
			break;
		case UtilityType::FILTER:
		case UtilityType::EDITOR:
			g_assert(ud->external_command != nullptr); /* it should be already set */
			break;
		case UtilityType::WRITE_METADATA:
			ud->external_command = nullptr;
		}

	if (is_valid_editor_command(ud->external_command))
		{
		EditorFlags flags;

		ud->external = TRUE;

		if (ud->dir_fd)
			{
			flags = start_editor_from_file_full(ud->external_command, ud->dir_fd, file_util_perform_ci_dir_cb, ud);
			}
		else
			{
			if (editor_blocks_file(ud->external_command))
				{
				DEBUG_LOG(DebugCategory::FILES, 2, "Starting %s and waiting for results", ud->external_command); // NOTRANSLATE: Diagnostic message.
				flags = start_editor_from_filelist_full(ud->external_command, ud->flist, nullptr, file_util_perform_ci_cb, ud);
				}
			else
				{
				/* start the editor without callback and finish the operation internally */
				DEBUG_LOG(DebugCategory::FILES, 2, "Starting %s and finishing the operation", ud->external_command); // NOTRANSLATE: Diagnostic message.
				flags = start_editor_from_filelist(ud->external_command, ud->flist);
				file_util_perform_ci_internal(ud);
				}
			}

		if (editor_errors(flags))
			{
			g_autofree gchar *text = g_strdup_printf(_("%s\nUnable to start external command.\n"), editor_get_error_str(flags));
			file_util_warning_dialog(ud->messages.fail, text, GQ_ICON_DIALOG_ERROR, nullptr);

			ud->gd = nullptr;
			ud->phase = UtilityPhase::CANCEL;
			file_util_dialog_run(ud);
			}
		}
	else
		{
		ud->external = FALSE;
		if (ud->dir_fd)
			{
			file_util_perform_ci_dir(ud, TRUE, FALSE);
			}
		else
			{
			file_util_perform_ci_internal(ud);
			}
		}
}

static void file_util_check_resume_cb(GenericDialog *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	ud->phase = UtilityPhase::CHECKED;
	file_util_dialog_run(ud);
}

static void file_util_check_abort_cb(GenericDialog *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	ud->phase = UtilityPhase::CANCEL;
	file_util_dialog_run(ud);
}

static void file_util_check_ci(UtilityData *ud)
{
	gint error = CHANGE_OK;
	g_autofree gchar *desc = nullptr;

	if (ud->type != UtilityType::RENAME_FOLDER)
		{
		if (ud->dest_path && !isdir(ud->dest_path))
			{
			error = CHANGE_GENERIC_ERROR;
			desc = g_strdup_printf(_("%s is not a directory"), ud->dest_path);
			}
		else if (ud->dir_fd)
			{
			g_assert(ud->dir_fd->sidecar_files == nullptr); // directories should not have sidecars
			error = file_data_verify_ci(ud->dir_fd, ud->flist);
			if (error) desc = file_data_get_error_string(error);
			}
		else
			{
			error = file_data_verify_ci_list(ud->flist, &desc, ud->with_sidecars);
			}
		}
	else
		{
		if (isdir(ud->dest_path) || isfile(ud->dest_path))
			{
			error = CHANGE_DEST_EXISTS;
			desc = g_strdup_printf(_("%s already exists"), ud->dest_path);
			}
		}

	if (!error)
		{
		ud->phase = UtilityPhase::CHECKED;
		file_util_dialog_run(ud);
		return;
		}

	GenericDialog *d = file_util_gen_dlg(ud->messages.title, "dlg_confirm",
	                                     ud->parent, TRUE,
	                                     file_util_check_abort_cb, ud);
	if (!(error & CHANGE_ERROR_MASK))
		{
		/* just a warning */
		generic_dialog_add_message(d, GQ_ICON_DIALOG_WARNING, _("Really continue?"), desc, TRUE);

		generic_dialog_add_button(d, GQ_ICON_GO_NEXT, _("Co_ntinue"),
					  file_util_check_resume_cb, TRUE);
		}
	else
		{
		/* fatal error */
		generic_dialog_add_message(d, GQ_ICON_DIALOG_WARNING, _("This operation can't continue:"), desc, TRUE);
		}
	gtk_window_present(GTK_WINDOW(d->dialog));
}





static void file_util_cancel_cb(GenericDialog *gd, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);

	generic_dialog_close(gd);

	ud->gd = nullptr;

	ud->phase = UtilityPhase::CANCEL;
	file_util_dialog_run(ud);
}

static void file_util_discard_cb(GenericDialog *gd, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);

	generic_dialog_close(gd);

	ud->gd = nullptr;

	ud->phase = UtilityPhase::DISCARD;
	file_util_dialog_run(ud);
}

static void file_util_ok_cb(GenericDialog *gd, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);

	generic_dialog_close(gd);

	ud->gd = nullptr;

	file_util_dialog_run(ud);
}

static void file_util_dest_folder_update_path(UtilityData *ud, GFile *file)
{
	g_free(ud->dest_path);

	gchar *path = g_file_get_path(file);

	ud->dest_path = path;

	switch (ud->type)
		{
		case UtilityType::COPY:
			file_data_sc_update_ci_copy_list(ud->flist, ud->dest_path);
			break;
		case UtilityType::MOVE:
			file_data_sc_update_ci_move_list(ud->flist, ud->dest_path);
			break;
		case UtilityType::FILTER:
		case UtilityType::EDITOR:
			file_data_sc_update_ci_unspecified_list(ud->flist, ud->dest_path);
			break;
		case UtilityType::DELETE:
		case UtilityType::DELETE_FILE:
		case UtilityType::DELETE_LINK:
		case UtilityType::DELETE_FOLDER:
		case UtilityType::RENAME:
		case UtilityType::RENAME_FOLDER:
		case UtilityType::WRITE_METADATA:
			g_warning("unhandled operation");
		}
}

static void file_util_dest_folder_selected(GFile *file, gpointer data, gboolean with_rename)
{
	auto ud = static_cast<UtilityData *>(data);

	if (file != nullptr)
		{
		g_autofree gchar *path = g_file_get_path(file);
		file_util_dest_folder_update_path(ud, file);

		if (file)
			{
			g_autoptr(GFile) parent = nullptr;

			if (g_file_query_file_type(file, G_FILE_QUERY_INFO_NONE, nullptr) == G_FILE_TYPE_REGULAR)
				{
				parent = g_file_get_parent(file);
				}

			if (parent)
				{
				g_autofree gchar *dirname = g_file_get_path(parent);
				history_list_add_to_key("move_copy", dirname, -1);
				}
			else
				{
				history_list_add_to_key("move_copy", path, -1);
				}
			}

		ud->phase = with_rename ? UtilityPhase::INTERMEDIATE : UtilityPhase::ENTERING;

		file_util_dialog_run(ud);
		}
	else
		{
		ud->phase = UtilityPhase::CANCEL;
		file_util_dialog_run(ud);
		}
}

static void file_util_fdlg_ok_cb(GFile *file, gpointer data)
{
	file_util_dest_folder_selected(file, data, FALSE);
}

static void file_util_fdlg_rename_cb(GFile *file, gpointer data)
{
	file_util_dest_folder_selected(file, data, TRUE);
}

/* format: * = filename without extension, ## = number position, extension is kept */
static gchar *file_util_rename_multiple_auto_format_name(const gchar *format, const gchar *name, gint n)
{
	gchar *new_name;
	g_autofree gchar *parsed = nullptr;
	const gchar *ext;
	gchar *middle;
	gchar *pad_start;
	gchar *pad_end;
	gint padding;

	if (!format || !name) return nullptr;

	g_autofree gchar *tmp = g_strdup(format);
	pad_start = strchr(tmp, '#');
	if (pad_start)
		{
		pad_end = pad_start;
		padding = 0;
		while (*pad_end == '#')
			{
			pad_end++;
			padding++;
			}
		*pad_start = '\0';

		parsed = g_strdup_printf("%s%0*d%s", tmp, padding, n, pad_end);
		}
	else
		{
		parsed = g_steal_pointer(&tmp);
		}

	ext = registered_extension_from_path(name);

	middle = strchr(parsed, '*');
	if (middle)
		{
		*middle = '\0';
		middle++;

		g_autofree gchar *base = remove_extension_from_path(name);
		new_name = g_strconcat(parsed, base, middle, ext, NULL);
		}
	else
		{
		new_name = g_strconcat(parsed, ext, NULL);
		}

	return new_name;
}


static void file_util_rename_preview_update(UtilityData *ud)
{
	GListStore *store = file_util_dialog_list_store(ud->listview);
	auto *selection = GTK_SINGLE_SELECTION(gtk_column_view_get_model(GTK_COLUMN_VIEW(ud->listview)));
	auto *selected_item = static_cast<UtilityListItem *>(gtk_single_selection_get_selected_item(selection));
	const gchar *front;
	const gchar *end;
	const gchar *format;
	gint start_n;
	gint padding;
	gint n;
	gint mode;

	mode = gtk_notebook_get_current_page(GTK_NOTEBOOK(ud->notebook));

	if (mode == UTILITY_RENAME)
		{
		if (selected_item)
			{
			FileData *fd = selected_item->fd;
			const char *dest = gtk_editable_get_text(GTK_EDITABLE(ud->rename_entry));

			g_assert(ud->with_sidecars); /* sidecars must be renamed too, it would break the pairing otherwise */

			g_autofree gchar *dirname = g_path_get_dirname(fd->change->dest);
			g_autofree gchar *destname = g_build_filename(dirname, dest, NULL);
			switch (ud->type)
				{
				case UtilityType::RENAME:
					file_data_sc_update_ci_rename(fd, dest);
					break;
				case UtilityType::COPY:
					file_data_sc_update_ci_copy(fd, destname);
					break;
				case UtilityType::MOVE:
					file_data_sc_update_ci_move(fd, destname);
					break;
				default:;
				}
			generic_dialog_image_set(ud, fd);

			g_free(selected_item->dest_path);
			g_free(selected_item->dest_name);
			selected_item->dest_path = g_strdup(fd->change->dest);
			selected_item->dest_name = g_strdup(filename_from_path(fd->change->dest));
			g_signal_emit(selected_item, utility_list_item_signals[UTILITY_LIST_ITEM_CHANGED], 0);
			}
		}
	else
		{
		front = gtk_editable_get_text(GTK_EDITABLE(ud->auto_entry_front));
		end = gtk_editable_get_text(GTK_EDITABLE(ud->auto_entry_end));
		padding = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ud->auto_spin_pad));

		format = gtk_editable_get_text(GTK_EDITABLE(ud->format_entry));

		g_free(options->cp_mv_rn.auto_end);
		options->cp_mv_rn.auto_end = g_strdup(end);
		options->cp_mv_rn.auto_padding = padding;

		if (mode == UTILITY_RENAME_FORMATTED)
			{
			start_n = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ud->format_spin));
			options->cp_mv_rn.formatted_start = start_n;
			}
		else
			{
			start_n = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ud->auto_spin_start));
			options->cp_mv_rn.auto_start = start_n;
			}

		n = start_n;
		const guint count = g_list_model_get_n_items(G_LIST_MODEL(store));
		for (guint position = 0; position < count; position++)
			{
			g_autoptr(GObject) object = static_cast<GObject *>(g_list_model_get_item(G_LIST_MODEL(store), position));
			auto *item = reinterpret_cast<UtilityListItem *>(object);
			g_autofree gchar *dest = nullptr;
			FileData *fd = item->fd;

			if (mode == UTILITY_RENAME_FORMATTED)
				{
				dest = file_util_rename_multiple_auto_format_name(format, fd->name, n);
				}
			else
				{
				dest = g_strdup_printf("%s%0*d%s", front, padding, n, end);
				}

			g_assert(ud->with_sidecars); /* sidecars must be renamed too, it would break the pairing otherwise */

			g_autofree gchar *dirname = g_path_get_dirname(fd->change->dest);
			g_autofree gchar *destname = g_build_filename(dirname, dest, NULL);

			switch (ud->type)
				{
				case UtilityType::RENAME:
					file_data_sc_update_ci_rename(fd, dest);
					break;
				case UtilityType::COPY:
					file_data_sc_update_ci_copy(fd, destname);
					break;
				case UtilityType::MOVE:
					file_data_sc_update_ci_move(fd, destname);
					break;
				default:;
				}

			if (item == selected_item)
				{
				generic_dialog_image_set(ud, fd);
				}

			g_free(item->dest_path);
			g_free(item->dest_name);
			item->dest_path = g_strdup(fd->change->dest);
			item->dest_name = g_strdup(filename_from_path(fd->change->dest));
			g_signal_emit(item, utility_list_item_signals[UTILITY_LIST_ITEM_CHANGED], 0);
			n++;
			}
		}

	/* Check the other entries in the list - if there are
	 * multiple destination filenames with the same name the
	 * error icons must be updated
	 */
	const guint count = g_list_model_get_n_items(G_LIST_MODEL(store));
	for (guint position = 0; position < count; position++)
		{
		g_autoptr(GObject) object = static_cast<GObject *>(g_list_model_get_item(G_LIST_MODEL(store), position));
		auto *item = reinterpret_cast<UtilityListItem *>(object);
		g_autoptr(GdkTexture) texture = utility_texture_new_from_pixbuf(file_util_get_error_icon(item->fd, ud->flist, ud->listview));
		g_set_object(&item->texture, texture);
		g_signal_emit(item, utility_list_item_signals[UTILITY_LIST_ITEM_CHANGED], 0);
		}

}

static void file_util_rename_preview_entry_cb(GtkWidget *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	file_util_rename_preview_update(ud);
}

static void file_util_rename_preview_adj_cb(GtkSpinButton *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	file_util_rename_preview_update(ud);
}

static gboolean file_util_rename_idle_cb(gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);

	file_util_rename_preview_update(ud);

	ud->update_idle_id = 0;
	return G_SOURCE_REMOVE;
}

static void file_util_rename_preview_order_cb(GListModel *, guint, guint, guint, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);

	if (ud->update_idle_id) return;

	ud->update_idle_id = g_idle_add(file_util_rename_idle_cb, ud);
}


static void file_util_preview_cb(GtkSingleSelection *selection, GParamSpec *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	auto *item = static_cast<UtilityListItem *>(gtk_single_selection_get_selected_item(selection));
	if (!item) return;

	FileData *fd = item->fd;
	generic_dialog_image_set(ud, fd);

	ud->sel_fd = fd;

	if (ud->type == UtilityType::RENAME || ud->type == UtilityType::COPY || ud->type == UtilityType::MOVE)
		{
		const gchar *name = filename_from_path(fd->change->dest);

		gtk_widget_grab_focus(ud->rename_entry);
		gtk_label_set_text(GTK_LABEL(ud->rename_label), fd->name);
		g_signal_handlers_block_by_func(ud->rename_entry, (gpointer)(file_util_rename_preview_entry_cb), ud);
		entry_set_text(GTK_ENTRY(ud->rename_entry), name);
		gtk_editable_select_region(GTK_EDITABLE(ud->rename_entry), 0, filename_base_length(name));
		g_signal_handlers_unblock_by_func(ud->rename_entry, (gpointer)file_util_rename_preview_entry_cb, ud);
		}

}



static void box_append_safe_delete_status(GenericDialog *gd)
{
	GtkWidget *label;

	g_autofree gchar *buf = file_util_safe_delete_status();
	label = pref_label_new(gd->vbox, buf);

	gtk_label_set_xalign(GTK_LABEL(label), 1.0);
	gtk_label_set_yalign(GTK_LABEL(label), 0.5);
	gtk_widget_set_sensitive(label, FALSE);
}

static void file_util_details_cb(GenericDialog *, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	if (ud->details_func && ud->sel_fd)
		{
		ud->details_func(ud, ud->sel_fd);
		}
}

static void file_util_dialog_init_simple_list(UtilityData *ud)
{
	GtkWidget *box;
	g_autofree gchar *dir_msg = nullptr;

	const gchar *icon_name;
	const gchar *msg;

	/** @FIXME use ud->stock_id */
	if (ud->type == UtilityType::DELETE ||
	    ud->type == UtilityType::DELETE_FILE ||
	    ud->type == UtilityType::DELETE_LINK ||
	    ud->type == UtilityType::DELETE_FOLDER)
		{
		icon_name = GQ_ICON_DELETE;
		msg = ud->directory_trash_settings ?
		      (ud->directory_trash_settings->permanent ? _("Permanently Delete") : _("Move to Trash")) :
		      (options->file_ops.safe_delete_enable && !options->file_ops.no_trash ? _("Move to Trash") : _("Permanently Delete"));
		}
	else
		{
		icon_name = GQ_ICON_OK;
		msg = "OK";
		}

	ud->gd = file_util_gen_dlg(ud->messages.title, "dlg_confirm",
				   ud->parent, FALSE,  file_util_cancel_cb, ud);
	if (ud->full_paths) gtk_window_set_default_size(GTK_WINDOW(ud->gd->dialog), 720, 480);
	if (ud->discard_func) generic_dialog_add_button(ud->gd, GQ_ICON_REVERT, _("Discard changes"), file_util_discard_cb, FALSE);
	if (ud->details_func) generic_dialog_add_button(ud->gd, GQ_ICON_DIALOG_INFO, _("File details"), file_util_details_cb, FALSE);

	generic_dialog_add_button(ud->gd, icon_name, msg, file_util_ok_cb, TRUE);

	if (ud->dir_fd)
		{
		dir_msg = g_strdup_printf("%s\n\n%s\n", ud->messages.desc_source_fd, ud->dir_fd->path);
		}
	else
		{
		dir_msg = g_strdup("");
		}

	box = generic_dialog_add_message(ud->gd, GQ_ICON_DIALOG_QUESTION,
					 ud->messages.question,
					 dir_msg, TRUE);

	if (ud->type == UtilityType::DELETE_FOLDER || ud->type == UtilityType::DELETE_FILE)
		{
		if (ud->type == UtilityType::DELETE_FOLDER)
			{
			g_autofree gchar *counts = g_strdup_printf(_("Subfolders: %" PRIu64 "\nFiles (including hidden files and symbolic links): %" PRIu64),
			                                         static_cast<std::uint64_t>(ud->directory_stats.directories), static_cast<std::uint64_t>(ud->directory_stats.files));
			pref_label_new(box, counts);
			}

		const auto &settings = *ud->directory_trash_settings;
		const gchar *status = settings.permanent ? _("Deleting without trash") :
		                      settings.system ? _("Using system Trash bin") : _("Using Geeqie Trash bin");
		if (is_valid_editor_command(CMD_DELETE)) status = _("Deletion by external command");
		pref_label_new(box, status);
		gtk_window_present(GTK_WINDOW(ud->gd->dialog));
		return;
		}

	box = pref_group_new(box, TRUE, ud->messages.desc_flist, GTK_ORIENTATION_HORIZONTAL);

	ud->listview = file_util_dialog_add_list(box, ud->flist, ud->full_paths, ud->with_sidecars);
	if (ud->with_sidecars) file_util_dialog_add_list_column(ud->listview, _("Sidecars"), FALSE, UTILITY_COLUMN_SIDECARS);

	if (ud->type == UtilityType::WRITE_METADATA) file_util_dialog_add_list_column(ud->listview, _("Write to file"), FALSE, UTILITY_COLUMN_DEST_NAME);

	auto *selection = GTK_SINGLE_SELECTION(gtk_column_view_get_model(GTK_COLUMN_VIEW(ud->listview)));
	g_signal_connect(selection, "notify::selected-item", G_CALLBACK(file_util_preview_cb), ud);

	generic_dialog_add_image(ud->gd, box, nullptr, nullptr, FALSE, nullptr, nullptr, FALSE);

	if (ud->type == UtilityType::DELETE ||
	    ud->type == UtilityType::DELETE_FILE ||
	    ud->type == UtilityType::DELETE_LINK ||
	    ud->type == UtilityType::DELETE_FOLDER)
		box_append_safe_delete_status(ud->gd);

	gtk_window_present(GTK_WINDOW(ud->gd->dialog));

	file_util_dialog_list_select(ud->listview, 0);
}

static void file_util_dialog_init_dest_folder(UtilityData *ud)
{
	FileDialogData fdd{};

	fdd.action = FileDialogAction::SELECT_FOLDER;
	fdd.accept_text = (ud->type == UtilityType::MOVE) ? _("Move") : _("Copy");
	fdd.callback = file_util_fdlg_ok_cb;
	fdd.data = ud;
	fdd.history_key = "move_copy";
	fdd.focus_accept = TRUE;
	fdd.title = (ud->type == UtilityType::MOVE) ? _("Geeqie - Move File") : _("Geeqie - Copy File");
	auto *parent = ud->parent ? widget_get_toplevel(ud->parent) : nullptr;
	fdd.parent = GTK_IS_WINDOW(parent) ? GTK_WINDOW(parent) : nullptr;

	if (ud->type == UtilityType::COPY || ud->type == UtilityType::MOVE)
		{
		fdd.alternate_callback = file_util_fdlg_rename_cb;
		fdd.alternate_text = _("With Rename");
		fdd.alternate_default = options->with_rename;
		}

	file_dialog_show(fdd);
}

static GtkWidget *furm_simple_vlabel(GtkWidget *box, const gchar *text, gboolean expand)
{
	GtkWidget *vbox;
	GtkWidget *label;

	vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_hexpand(vbox, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? expand : FALSE);
	gtk_widget_set_vexpand(vbox, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? expand : FALSE);
	gtk_box_append(GTK_BOX(box), vbox);

	label = gtk_label_new(text);
	gtk_box_append(GTK_BOX(vbox), label);

	return vbox;
}

static void file_util_dialog_init_source_dest(UtilityData *ud, gboolean second_image)
{
	GtkWidget *box;
	GtkWidget *hbox;
	GtkWidget *box2;
	GtkWidget *table;
	GtkWidget *combo;
	GtkWidget *page;
	g_autofree gchar *destination_message = nullptr;

	ud->gd = file_util_gen_dlg(ud->messages.title, "dlg_confirm",
				   ud->parent, FALSE,  file_util_cancel_cb, ud);

	box = generic_dialog_add_message(ud->gd, nullptr, ud->messages.question, nullptr, TRUE);

	if (ud->discard_func) generic_dialog_add_button(ud->gd, GQ_ICON_REVERT, _("Discard changes"), file_util_discard_cb, FALSE);
	if (ud->details_func) generic_dialog_add_button(ud->gd, GQ_ICON_DIALOG_INFO, _("File details"), file_util_details_cb, FALSE);

	generic_dialog_add_button(ud->gd, GQ_ICON_OK, ud->messages.title, file_util_ok_cb, TRUE);

	if (ud->type == UtilityType::COPY || ud->type == UtilityType::MOVE)
		{
		destination_message = g_strconcat(ud->messages.desc_flist," to: ", ud->dest_path, NULL);
		}
	else
		{
		destination_message = g_strdup(ud->messages.desc_flist);
		}

	box = pref_group_new(box, TRUE, destination_message, GTK_ORIENTATION_HORIZONTAL);

	ud->listview = file_util_dialog_add_list(box, ud->flist, FALSE, ud->with_sidecars);
	file_util_dialog_add_list_column(ud->listview, _("Sidecars"), FALSE, UTILITY_COLUMN_SIDECARS);

	file_util_dialog_add_list_column(ud->listview, _("New name"), FALSE, UTILITY_COLUMN_DEST_NAME);

	auto *selection = GTK_SINGLE_SELECTION(gtk_column_view_get_model(GTK_COLUMN_VIEW(ud->listview)));
	g_signal_connect(selection, "notify::selected-item", G_CALLBACK(file_util_preview_cb), ud);

	g_object_set_data(G_OBJECT(ud->listview), UTILITY_LIST_REORDERABLE_DATA, GINT_TO_POINTER(TRUE));

	GListStore *store = file_util_dialog_list_store(ud->listview);
	g_signal_connect(G_OBJECT(store), "items-changed",
			 G_CALLBACK(file_util_rename_preview_order_cb), ud);
	gtk_widget_set_size_request(ud->listview, 300, 150);

	if (second_image)
		{
		generic_dialog_add_image(ud->gd, box, nullptr, _("Source"), TRUE, nullptr, _("Destination"), TRUE);
		}
	else
		{
		generic_dialog_add_image(ud->gd, box, nullptr, nullptr, FALSE, nullptr, nullptr, FALSE);
		}

	gtk_window_present(GTK_WINDOW(ud->gd->dialog));


	ud->notebook = gtk_notebook_new();

	gtk_box_append(GTK_BOX(ud->gd->vbox), ud->notebook);


	page = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	gtk_notebook_append_page(GTK_NOTEBOOK(ud->notebook), page, gtk_label_new(_("Manual rename")));

	table = pref_table_new(page, 2, 2, FALSE, FALSE);

	pref_table_label(table, 0, 0, _("Original name:"), GTK_ALIGN_END);
	ud->rename_label = pref_table_label(table, 1, 0, "", GTK_ALIGN_START);

	pref_table_label(table, 0, 1, _("New name:"), GTK_ALIGN_END);

	ud->rename_entry = gtk_entry_new();
	gtk_grid_attach(GTK_GRID(table), ud->rename_entry, 1, 1, 1, 1);
	generic_dialog_attach_default(ud->gd, ud->rename_entry);
	gtk_widget_grab_focus(ud->rename_entry);

	g_signal_connect(G_OBJECT(ud->rename_entry), "changed",
			 G_CALLBACK(file_util_rename_preview_entry_cb), ud);


	page = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	gtk_notebook_append_page(GTK_NOTEBOOK(ud->notebook), page, gtk_label_new(_("Auto rename")));


	hbox = pref_box_new(page, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_GAP);

	box2 = furm_simple_vlabel(hbox, _("Begin text"), TRUE);

	combo = history_combo_new(&ud->auto_entry_front, "", "numerical_rename_prefix", -1);
	g_signal_connect(G_OBJECT(ud->auto_entry_front), "changed",
			 G_CALLBACK(file_util_rename_preview_entry_cb), ud);
	gtk_widget_set_hexpand(combo, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box2))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(combo, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box2))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box2), combo);

	box2 = furm_simple_vlabel(hbox, _("Start #"), FALSE);

	ud->auto_spin_start = pref_spin_new(box2, nullptr, nullptr,
					    0.0, 1000000.0, 1.0, 0, options->cp_mv_rn.auto_start,
					    G_CALLBACK(file_util_rename_preview_adj_cb), ud);

	box2 = furm_simple_vlabel(hbox, _("End text"), TRUE);

	combo = history_combo_new(&ud->auto_entry_end, options->cp_mv_rn.auto_end, "numerical_rename_suffix", -1);
	g_signal_connect(G_OBJECT(ud->auto_entry_end), "changed",
			 G_CALLBACK(file_util_rename_preview_entry_cb), ud);
	gtk_widget_set_hexpand(combo, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box2))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(combo, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box2))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box2), combo);

	ud->auto_spin_pad = pref_spin_new(page, _("Padding:"), nullptr,
					  1.0, 8.0, 1.0, 0, options->cp_mv_rn.auto_padding,
					  G_CALLBACK(file_util_rename_preview_adj_cb), ud);

	page = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	gtk_notebook_append_page(GTK_NOTEBOOK(ud->notebook), page, gtk_label_new(_("Formatted rename")));

	hbox = pref_box_new(page, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_GAP);

	box2 = furm_simple_vlabel(hbox, _("Format (* = original name, ## = numbers)"), TRUE);

	combo = history_combo_new(&ud->format_entry, "", "auto_rename_format", -1);
	g_signal_connect(G_OBJECT(ud->format_entry), "changed",
			 G_CALLBACK(file_util_rename_preview_entry_cb), ud);
	gtk_widget_set_hexpand(combo, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box2))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(combo, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box2))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box2), combo);

	box2 = furm_simple_vlabel(hbox, _("Start #"), FALSE);

	ud->format_spin = pref_spin_new(box2, nullptr, nullptr,
					0.0, 1000000.0, 1.0, 0, options->cp_mv_rn.formatted_start,
					G_CALLBACK(file_util_rename_preview_adj_cb), ud);

	file_util_dialog_list_select(ud->listview, 0);
}

static void file_util_finalize_all(UtilityData *ud)
{
	GList *work = ud->flist;

	if (ud->phase == UtilityPhase::CANCEL) return;
	if (ud->phase == UtilityPhase::DONE && !ud->finalize_func) return;
	if (ud->phase == UtilityPhase::DISCARD && !ud->discard_func) return;

	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;
		if (ud->phase == UtilityPhase::DONE) ud->finalize_func(fd);
		else if (ud->phase == UtilityPhase::DISCARD) ud->discard_func(fd);
		}
}

static gboolean file_util_exclude_fd(UtilityData *ud, FileData *fd)
{
	if (!g_list_find(ud->flist, fd)) return FALSE;

	GListStore *store = file_util_dialog_list_store(ud->listview);
	const guint count = g_list_model_get_n_items(G_LIST_MODEL(store));
	for (guint position = 0; position < count; position++)
		{
		g_autoptr(GObject) object = static_cast<GObject *>(g_list_model_get_item(G_LIST_MODEL(store), position));
		auto *item = reinterpret_cast<UtilityListItem *>(object);
		if (item->fd == fd)
			{
			g_list_store_remove(store, position);
			break;
			}
		}

	ud->flist = g_list_remove(ud->flist, fd);

	if (ud->with_sidecars)
		file_data_sc_free_ci(fd);
	else
		file_data_free_ci(fd);

	file_data_unref(fd);
	return TRUE;
}

void file_util_dialog_run(UtilityData *ud)
{
	switch (ud->phase)
		{
		case UtilityPhase::START:
			/* create the dialogs */
			switch (ud->type)
				{
				case UtilityType::DELETE:
				case UtilityType::DELETE_FILE:
				case UtilityType::DELETE_LINK:
				case UtilityType::DELETE_FOLDER:
				case UtilityType::EDITOR:
				case UtilityType::WRITE_METADATA:
					file_util_dialog_init_simple_list(ud);
					ud->phase = UtilityPhase::ENTERING;
					break;
				case UtilityType::RENAME:
					file_util_dialog_init_source_dest(ud, TRUE);

					if (!options->save_dialog_window_positions || !generic_dialog_find_window("Rename", "dlg_confirm")) // NOTRANSLATE: Persistent widget or action identifier.
						{
						gtk_window_set_default_size(GTK_WINDOW(ud->gd->dialog), RENAME_WINDOW_WIDTH, RENAME_WINDOW_HEIGHT);
						}
					ud->phase = UtilityPhase::ENTERING;
					break;
				case UtilityType::COPY:
				case UtilityType::MOVE:
					file_util_dialog_init_dest_folder(ud);
					ud->phase = UtilityPhase::INTERMEDIATE;
					break;
				case UtilityType::FILTER:
					file_util_dialog_init_dest_folder(ud);
					ud->phase = UtilityPhase::ENTERING;
					break;
				case UtilityType::RENAME_FOLDER:
					ud->phase = UtilityPhase::CANCEL; /**< @FIXME not handled for now */
					file_util_dialog_run(ud);
					return;
				}
			break;
		case UtilityPhase::INTERMEDIATE:
			switch (ud->type)
				{
				case UtilityType::COPY:
				case UtilityType::MOVE:
					file_util_dialog_init_source_dest(ud, TRUE);
					break;
				default:;
				}
			ud->phase = UtilityPhase::ENTERING;
			break;
		case UtilityPhase::ENTERING:
			file_util_check_ci(ud);
			break;
		case UtilityPhase::CHECKED:
			file_util_perform_ci(ud);
			break;
		case UtilityPhase::CANCEL:
		case UtilityPhase::DONE:
		case UtilityPhase::DISCARD:

			file_util_finalize_all(ud);

			/* both DISCARD and DONE finishes the operation for good */
			if (ud->done_func)
				ud->done_func((ud->phase != UtilityPhase::CANCEL), ud->dest_path);

			if (ud->with_sidecars)
				file_data_sc_free_ci_list(ud->flist);
			else
				file_data_free_ci_list(ud->flist);

			/* directory content is always handled including sidecars */
			file_data_sc_free_ci_list(ud->content_list);

			if (ud->dir_fd) file_data_free_ci(ud->dir_fd);
			file_util_data_free(ud);
			break;
		}
}




static void file_util_warn_op_in_progress(const gchar *title)
{
	file_util_warning_dialog(title, _("Another operation in progress.\n"), GQ_ICON_DIALOG_ERROR, nullptr);
}

static void file_util_details_dialog_close_cb(GtkWidget *, gpointer data)
{
	gtk_window_destroy(GTK_WINDOW(data));
}

static void file_util_details_dialog_destroy_cb(GtkWidget *widget, gpointer data)
{
	auto ud = static_cast<UtilityData *>(data);
	g_signal_handlers_disconnect_by_func(ud->gd->dialog, (gpointer)(file_util_details_dialog_close_cb), widget);
}


static void file_util_details_dialog_exclude(GenericDialog *gd, gpointer data, gboolean discard)
{
	auto ud = static_cast<UtilityData *>(data);
	auto fd = static_cast<FileData *>(g_object_get_data(G_OBJECT(gd->dialog), "file_data"));

	if (!fd) return;
	file_util_exclude_fd(ud, fd);

	if (discard && ud->discard_func) ud->discard_func(fd);

	/* all files were excluded, this has the same effect as pressing the cancel button in the confirmation dialog*/
	if (!ud->flist)
		{
		/* both dialogs will be closed anyway, the signals would cause duplicate calls */
		g_signal_handlers_disconnect_by_func(ud->gd->dialog, (gpointer)(file_util_details_dialog_close_cb), gd->dialog);
		g_signal_handlers_disconnect_by_func(gd->dialog, (gpointer)(file_util_details_dialog_destroy_cb), ud);

		file_util_cancel_cb(ud->gd, ud);
		}
}

static void file_util_details_dialog_exclude_cb(GenericDialog *gd, gpointer data)
{
	file_util_details_dialog_exclude(gd, data, FALSE);
}

static void file_util_details_dialog_discard_cb(GenericDialog *gd, gpointer data)
{
	file_util_details_dialog_exclude(gd, data, TRUE);
}

static gchar *file_util_details_get_message(UtilityData *ud, FileData *fd, const gchar **icon_name)
{
	GString *message = g_string_new("");
	gint error;
	g_string_append_printf(message, _("File: '%s'\n"), fd->path);

	if (ud->with_sidecars && fd->sidecar_files)
		{
		GList *work = fd->sidecar_files;
		g_string_append(message, _("with sidecar files:\n"));

		while (work)
			{
			auto sfd = static_cast<FileData *>(work->data);
			work =work->next;
			g_string_append_printf(message, _(" '%s'\n"), sfd->path);
			}
		}

	g_string_append(message, _("\nStatus: "));

	error = ud->with_sidecars ? file_data_sc_verify_ci(fd, ud->flist) : file_data_verify_ci(fd, ud->flist);

	if (error)
		{
		g_autofree gchar *err_msg = file_data_get_error_string(error);
		g_string_append(message, err_msg);
		if (icon_name) *icon_name = (error & CHANGE_ERROR_MASK) ? GQ_ICON_DIALOG_ERROR : GQ_ICON_DIALOG_WARNING;
		}
	else
		{
		g_string_append(message, _("no problem detected"));
		if (icon_name) *icon_name = GQ_ICON_DIALOG_INFO;
		}

	return g_string_free(message, FALSE);
}

static void file_util_details_dialog(UtilityData *ud, FileData *fd)
{
	GenericDialog *gd;
	GtkWidget *box;
	const gchar *icon_name;

	gd = file_util_gen_dlg(_("File details"), "details", ud->gd->dialog, TRUE, nullptr, ud);
	generic_dialog_add_button(gd, GQ_ICON_CLOSE, _("Close"), generic_dialog_dummy_cb, TRUE);
	generic_dialog_add_button(gd, GQ_ICON_REMOVE, _("Exclude file"), file_util_details_dialog_exclude_cb, FALSE);

	g_object_set_data(G_OBJECT(gd->dialog), "file_data", fd);

	g_signal_connect(G_OBJECT(gd->dialog), "destroy",
			 G_CALLBACK(file_util_details_dialog_destroy_cb), ud);

	/* in case the ud->gd->dialog is closed during editing */
	g_signal_connect(G_OBJECT(ud->gd->dialog), "destroy",
			 G_CALLBACK(file_util_details_dialog_close_cb), gd->dialog);

	g_autofree gchar *message = file_util_details_get_message(ud, fd, &icon_name);

	box = generic_dialog_add_message(gd, icon_name, _("File details"), message, TRUE);

	generic_dialog_add_image(gd, box, fd, nullptr, FALSE, nullptr, nullptr, FALSE);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void file_util_write_metadata_details_dialog(UtilityData *ud, FileData *fd)
{
	GenericDialog *gd;
	GtkWidget *box;
	GtkWidget *table;
	GtkWidget *frame;
	GtkWidget *label;
	GList *keys = nullptr;
	GList *work;
	g_autofree gchar *message2 = nullptr;
	gint i;
	const gchar *icon_name;

	if (fd && fd->modified_xmp)
		{
		keys = g_hash_table_get_keys(fd->modified_xmp);
		}

	g_assert(keys);


	gd = file_util_gen_dlg(_("Overview of changed metadata"), "details", ud->gd->dialog, TRUE, nullptr, ud);
	generic_dialog_add_button(gd, GQ_ICON_CLOSE, _("Close"), generic_dialog_dummy_cb, TRUE);
	generic_dialog_add_button(gd, GQ_ICON_REMOVE, _("Exclude file"), file_util_details_dialog_exclude_cb, FALSE);
	generic_dialog_add_button(gd, GQ_ICON_REVERT, _("Discard changes"), file_util_details_dialog_discard_cb, FALSE);

	g_object_set_data(G_OBJECT(gd->dialog), "file_data", fd);

	g_signal_connect(G_OBJECT(gd->dialog), "destroy",
			 G_CALLBACK(file_util_details_dialog_destroy_cb), ud);

	/* in case the ud->gd->dialog is closed during editing */
	g_signal_connect(G_OBJECT(ud->gd->dialog), "destroy",
			 G_CALLBACK(file_util_details_dialog_close_cb), gd->dialog);

	g_autofree gchar *message1 = file_util_details_get_message(ud, fd, &icon_name);

	if (fd->change && fd->change->dest)
		{
		message2 = g_strdup_printf(_("The following metadata tags will be written to\n'%s'."), fd->change->dest);
		}
	else
		{
		message2 = g_strdup(_("The following metadata tags will be written to the image file itself."));
		}

	box = generic_dialog_add_message(gd, icon_name, _("Overview of changed metadata"), message1, TRUE);

	box = pref_group_new(box, TRUE, message2, GTK_ORIENTATION_HORIZONTAL);

	frame = pref_frame_new(box, TRUE, nullptr, GTK_ORIENTATION_HORIZONTAL, 2);
	table = pref_table_new(frame, 2, g_list_length(keys), FALSE, TRUE);

	work = keys;
	i = 0;
	while (work)
		{
		auto key = static_cast<const gchar *>(work->data);
		g_autofree gchar *title = exif_get_description_by_key(key);
		g_autofree gchar *title_f = g_strdup_printf("%s:", title);
		g_autofree gchar *value = metadata_read_string(fd, key, METADATA_FORMATTED);
		work = work->next;

		label = gtk_label_new(title_f);
		gtk_label_set_xalign(GTK_LABEL(label), 1.0);
		gtk_label_set_yalign(GTK_LABEL(label), 0.0);

		pref_label_bold(label, TRUE, FALSE);
		gtk_grid_attach(GTK_GRID(table), label, 0, i, 1, 1);

		label = gtk_label_new(value);

		gtk_label_set_xalign(GTK_LABEL(label), 0.0);
		gtk_label_set_yalign(GTK_LABEL(label), 0.0);

		gtk_label_set_wrap(GTK_LABEL(label), TRUE);
		gtk_grid_attach(GTK_GRID(table), label, 1, i, 1, 1);

		i++;
		}

	generic_dialog_add_image(gd, box, fd, nullptr, FALSE, nullptr, nullptr, FALSE);

	gtk_widget_set_size_request(gd->dialog, DIALOG_WIDTH, -1);
	gtk_window_present(GTK_WINDOW(gd->dialog));

	g_list_free(keys);
}


static void file_util_mark_ungrouped_files(GList *work)
{
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		file_data_set_regroup_when_finished(fd, TRUE);
		work = work->next;
		}
}

static void file_util_delete_full(FileData *source_fd, GList *flist, GtkWidget *parent, gboolean safe_delete, UtilityPhase phase, const FileUtilDoneFunc &done_func, gboolean full_paths = FALSE)
{
	if (source_fd)
		flist = g_list_append(flist, file_data_ref(source_fd));

	if (!flist) return;

	options->file_ops.safe_delete_enable = safe_delete;

	g_autoptr(FileDataList) ungrouped = nullptr;
	flist = file_data_process_groups_in_selection(flist, TRUE, &ungrouped);

	if (!file_data_sc_add_ci_delete_list(flist))
		{
		file_util_warn_op_in_progress(_("File deletion failed"));
		file_data_disable_grouping_list(ungrouped, FALSE);
		file_data_list_free(flist);
		return;
		}

	file_util_mark_ungrouped_files(ungrouped);

	UtilityData *ud = file_util_data_new(UtilityType::DELETE);
	ud->full_paths = full_paths;

	ud->phase = phase;

	ud->with_sidecars = TRUE;

	ud->dir_fd = nullptr;
	ud->flist = flist;
	ud->content_list = nullptr;
	ud->parent = parent;
	ud->done_func = done_func;

	ud->details_func = file_util_details_dialog;

	const gboolean trash = safe_delete && !options->file_ops.no_trash;
	const gchar *message;
	if (g_list_length(flist) > 1)
		{
		// @fixme message from here is never freed
		if (trash)
			{
			message = g_strdup_printf("%s%d%s", _("⚠ This will move the following    "), g_list_length(flist), _("    files to the Trash bin"));
			}
		else
			{
			message = g_strdup_printf("%s%d%s",_("⚠ This will permanently delete the following    "), g_list_length(flist), _("    files"));
			}
		ud->messages.question = trash ? _("Move files to Trash?") : _("Permanently delete files?");
		}
	else
		{
		if (trash)
			{
			message = _("This will move the following file to the Trash bin");
			}
		else
			{
			message = _("This will permanently delete the following file");
			}
		ud->messages.question = trash ? _("Move file to Trash?") : _("Permanently delete file?");
		}

	ud->messages.title = trash ? _("Move to Trash") : _("Permanently Delete");
	ud->messages.desc_flist = message;
	ud->messages.desc_source_fd = "";
	ud->messages.fail = _("File deletion failed");

	file_util_dialog_run(ud);
}


static void file_util_write_metadata_full(FileData *source_fd, GList *flist, GtkWidget *parent, UtilityPhase phase, const FileUtilDoneFunc &done_func)
{
	UtilityData *ud;

	if (source_fd)
		flist = g_list_append(flist, file_data_ref(source_fd));

	if (!flist) return;

	if (!file_data_add_ci_write_metadata_list(flist))
		{
		file_util_warn_op_in_progress(_("Can't write metadata"));
		file_data_list_free(flist);
		return;
		}

	ud = file_util_data_new(UtilityType::WRITE_METADATA);

	ud->phase = phase;

	ud->with_sidecars = FALSE; /* operate on individual files, not groups */

	ud->dir_fd = nullptr;
	ud->flist = flist;
	ud->content_list = nullptr;
	ud->parent = parent;

	ud->done_func = done_func;

	ud->details_func = file_util_write_metadata_details_dialog;
	ud->finalize_func = metadata_write_queue_remove;
	ud->discard_func = metadata_write_queue_remove;

	ud->messages.title = _("Write metadata");
	ud->messages.question = _("Write metadata?");
	ud->messages.desc_flist = _("This will write the changed metadata into the following files");
	ud->messages.desc_source_fd = "";
	ud->messages.fail = _("Metadata writing failed");

	file_util_dialog_run(ud);
}

static void file_util_move_full(FileData *source_fd, GList *flist, const gchar *dest_path, GtkWidget *parent, UtilityPhase phase)
{
	UtilityData *ud;

	if (source_fd)
		flist = g_list_append(flist, file_data_ref(source_fd));

	if (!flist) return;

	g_autoptr(FileDataList) ungrouped = nullptr;
	flist = file_data_process_groups_in_selection(flist, TRUE, &ungrouped);

	if (!file_data_sc_add_ci_move_list(flist, dest_path))
		{
		file_util_warn_op_in_progress(_("Move failed"));
		file_data_disable_grouping_list(ungrouped, FALSE);
		file_data_list_free(flist);
		return;
		}

	file_util_mark_ungrouped_files(ungrouped);

	ud = file_util_data_new(UtilityType::MOVE);

	ud->phase = phase;

	ud->with_sidecars = TRUE;

	ud->dir_fd = nullptr;
	ud->flist = flist;
	ud->content_list = nullptr;
	ud->parent = parent;
	ud->details_func = file_util_details_dialog;

	if (dest_path) ud->dest_path = g_strdup(dest_path);

	ud->messages.title = _("Move");
	ud->messages.question = _("Move files?");
	ud->messages.desc_flist = _("This will move the following files");
	ud->messages.desc_source_fd = "";
	ud->messages.fail = _("Move failed");

	file_util_dialog_run(ud);
}

static void file_util_copy_full(FileData *source_fd, GList *flist, const gchar *dest_path, GtkWidget *parent, UtilityPhase phase)
{
	UtilityData *ud;

	if (source_fd)
		flist = g_list_append(flist, file_data_ref(source_fd));

	if (!flist) return;

	if (file_util_write_metadata_first(UtilityType::COPY, phase, flist, dest_path, nullptr, parent))
		return;

	g_autoptr(FileDataList) ungrouped = nullptr;
	flist = file_data_process_groups_in_selection(flist, TRUE, &ungrouped);

	if (!file_data_sc_add_ci_copy_list(flist, dest_path))
		{
		file_util_warn_op_in_progress(_("Copy failed"));
		file_data_disable_grouping_list(ungrouped, FALSE);
		file_data_list_free(flist);
		return;
		}

	file_util_mark_ungrouped_files(ungrouped);

	ud = file_util_data_new(UtilityType::COPY);

	ud->phase = phase;

	ud->with_sidecars = TRUE;

	ud->dir_fd = nullptr;
	ud->flist = flist;
	ud->content_list = nullptr;
	ud->parent = parent;
	ud->details_func = file_util_details_dialog;

	if (dest_path) ud->dest_path = g_strdup(dest_path);

	ud->messages.title = _("Copy");
	ud->messages.question = _("Copy files?");
	ud->messages.desc_flist = _("This will copy the following files");
	ud->messages.desc_source_fd = "";
	ud->messages.fail = _("Copy failed");

	file_util_dialog_run(ud);
}

static void file_util_rename_full(FileData *source_fd, GList *flist, const gchar *dest_path, GtkWidget *parent, UtilityPhase phase)
{
	UtilityData *ud;

	if (source_fd)
		flist = g_list_append(flist, file_data_ref(source_fd));

	if (!flist) return;

	g_autoptr(FileDataList) ungrouped = nullptr;
	flist = file_data_process_groups_in_selection(flist, TRUE, &ungrouped);

	if (!file_data_sc_add_ci_rename_list(flist, dest_path))
		{
		file_util_warn_op_in_progress(_("Rename failed"));
		file_data_disable_grouping_list(ungrouped, FALSE);
		file_data_list_free(flist);
		return;
		}

	file_util_mark_ungrouped_files(ungrouped);

	ud = file_util_data_new(UtilityType::RENAME);

	ud->phase = phase;

	ud->with_sidecars = TRUE;

	ud->dir_fd = nullptr;
	ud->flist = flist;
	ud->content_list = nullptr;
	ud->parent = parent;

	ud->details_func = file_util_details_dialog;

	ud->messages.title = _("Rename");
	ud->messages.question = _("Rename files?");
	ud->messages.desc_flist = _("This will rename the following files");
	ud->messages.desc_source_fd = "";
	ud->messages.fail = _("Rename failed");

	file_util_dialog_run(ud);
}

static void file_util_start_editor_full(const gchar *key, FileData *source_fd, GList *flist, const gchar *dest_path, const gchar *working_directory, GtkWidget *parent, UtilityPhase phase)
{
	UtilityData *ud;

	if (editor_no_param(key))
		{
		g_autofree gchar *file_directory = nullptr;
		if (!working_directory)
			{
			/* working directory was not specified, try to extract it from the files */
			if (source_fd)
				file_directory = remove_level_from_path(source_fd->path);

			if (!file_directory && flist)
				file_directory = remove_level_from_path((static_cast<FileData *>(flist->data))->path);
			working_directory = file_directory;
			}

		/* just start the editor, don't care about files */
		start_editor(key, working_directory);
		file_data_list_free(flist);
		return;
		}


	if (source_fd)
		{
		/* flist is most probably NULL
		   operate on source_fd and it's sidecars
		*/
		flist = g_list_concat(filelist_copy(source_fd->sidecar_files), flist);
		flist = g_list_append(flist, file_data_ref(source_fd));
		}

	if (!flist) return;

	if (file_util_write_metadata_first(UtilityType::FILTER, phase, flist, dest_path, key, parent))
		return;

	g_autoptr(FileDataList) ungrouped = nullptr;
	flist = file_data_process_groups_in_selection(flist, TRUE, &ungrouped);

	if (!file_data_sc_add_ci_unspecified_list(flist, dest_path))
		{
		file_util_warn_op_in_progress(_("Can't run external editor"));
		file_data_disable_grouping_list(ungrouped, FALSE);
		file_data_list_free(flist);
		return;
		}

	file_util_mark_ungrouped_files(ungrouped);

	if (editor_is_filter(key))
		ud = file_util_data_new(UtilityType::FILTER);
	else
		ud = file_util_data_new(UtilityType::EDITOR);


	/* ask for destination if we don't have it */
	if (ud->type == UtilityType::FILTER && dest_path == nullptr) phase = UtilityPhase::START;

	ud->phase = phase;

	ud->with_sidecars = TRUE;

	ud->external_command = g_strdup(key);

	ud->dir_fd = nullptr;
	ud->flist = flist;
	ud->content_list = nullptr;
	ud->parent = parent;

	ud->details_func = file_util_details_dialog;

	if (dest_path) ud->dest_path = g_strdup(dest_path);

	ud->messages.title = _("Editor");
	ud->messages.question = _("Run editor?");
	ud->messages.desc_flist = _("This will copy the following files");
	ud->messages.desc_source_fd = "";
	ud->messages.fail = _("External command failed");

	file_util_dialog_run(ud);
}

static void file_util_delete_path_full(FileData *fd, GtkWidget *parent, UtilityPhase phase, gboolean trash, bool single_file = false)
{
	if (single_file ? !isfile(fd->path) : (!isdir(fd->path) && !islink(fd->path))) return;

	auto *ud = file_util_data_new(single_file ? UtilityType::DELETE_FILE :
	                              islink(fd->path) ? UtilityType::DELETE_LINK : UtilityType::DELETE_FOLDER);
	ud->phase = phase;
	ud->with_sidecars = FALSE;
	ud->dir_fd = file_data_ref(fd);
	ud->parent = parent;
	ud->directory_parent_ref = parent ? GTK_WIDGET(g_object_ref(parent)) : nullptr;
	ud->directory_trash_settings = new TrashSettings(file_util_trash_settings());
	ud->directory_trash_settings->permanent = !trash;
	ud->messages.title = trash ? _("Move folder to Trash") : _("Permanently delete folder");
	ud->messages.question = trash ? _("Move folder to Trash?") : _("Permanently delete folder?");
	ud->messages.desc_flist = "";
	ud->messages.desc_source_fd = trash ? _("The folder and its entire contents will be moved to Trash.") :
	                                    _("The folder and its entire contents will be permanently deleted.");
	ud->messages.fail = _("Folder deletion failed");
	if (ud->type == UtilityType::DELETE_LINK)
		{
		ud->messages.question = trash ? _("Move symbolic link to Trash?") : _("Permanently delete symbolic link?");
		ud->messages.desc_source_fd = _("Only the symbolic link will be removed. The folder it points to will not be affected.");
		}

	if (single_file)
		{
		ud->messages.title = trash ? _("Move to Trash") : _("Permanently Delete");
		ud->messages.question = trash ? _("Move file to Trash?") : _("Permanently delete file?");
		ud->messages.desc_source_fd = _("Only this file will be removed. Files referenced by a collection will not be affected.");
		ud->messages.fail = _("File deletion failed");
		}

	if (!file_data_add_ci(fd, FILEDATA_CHANGE_DELETE, nullptr, nullptr))
		{
		file_util_warn_op_in_progress(ud->messages.title);
		file_util_data_free(ud);
		return;
		}
	if (ud->type == UtilityType::DELETE_FOLDER && phase == UtilityPhase::START)
		{
		const std::string path = fd->path;
		auto stats = std::make_shared<FileTreeStats>();
		file_tree_task_run(_("Checking folder contents"), parent,
			[path, stats](FileTreeOperation *operation, GError **error)
				{
				g_autofree gchar *path_fs = path_from_utf8(path.c_str());
				g_autoptr(GFile) directory = g_file_new_for_path(path_fs);
				return file_tree_stats(directory, *stats, error, operation);
				},
			[ud, stats](gboolean success, const GError *error)
				{
				if (success)
					{
					ud->directory_stats = *stats;
					file_util_dialog_run(ud);
					}
				else
					{
					if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
						file_util_warning_dialog(_("Unable to check folder contents"), error ? error->message : _("Unknown error"), GQ_ICON_DIALOG_WARNING, nullptr);
					file_data_free_ci(ud->dir_fd);
					file_util_data_free(ud);
					}
				}, TRUE);
		return;
		}
	file_util_dialog_run(ud);
}

static gboolean file_util_rename_dir_scan(UtilityData *ud, FileData *fd)
{
	g_autoptr(FileDataList) dlist = nullptr;
	GList *flist;
	GList *work;

	gboolean ok = TRUE;

	if (!filelist_read_lstat(fd, &flist, &dlist))
		{
		// ud->fail_fd = fd
		return FALSE;
		}

	ud->content_list = g_list_concat(flist, ud->content_list);

	work = dlist;
	while (work && ok)
		{
		FileData *lfd;

		lfd = static_cast<FileData *>(work->data);
		work = work->next;

		ud->content_list = g_list_prepend(ud->content_list, file_data_ref(lfd));
		ok = file_util_rename_dir_scan(ud, lfd);
		}

	return ok;
}

static gboolean file_util_rename_dir_prepare(UtilityData *ud, const gchar *new_path)
{
	gboolean ok;
	GList *work;
	gint orig_len = strlen(ud->dir_fd->path);

	ok = file_util_rename_dir_scan(ud, ud->dir_fd);

	work = ud->content_list;

	while (ok && work)
		{
		FileData *fd;

		fd = static_cast<FileData *>(work->data);
		work = work->next;

		g_assert(strncmp(fd->path, ud->dir_fd->path, orig_len) == 0);

		g_autofree gchar *np = g_strconcat(new_path, fd->path + orig_len, NULL);

		ok = file_data_sc_add_ci_rename(fd, np);

		DEBUG_LOG(DebugCategory::FILES, 2, "Dir rename: %s -> %s", fd->path, np); // NOTRANSLATE: Diagnostic message.
		}

	if (ok)
		{
		ok = file_data_sc_add_ci_rename(ud->dir_fd, new_path);
		}

	if (!ok)
		{
		work = ud->content_list;
		while (work)
			{
			FileData *fd;

			fd = static_cast<FileData *>(work->data);
			work = work->next;
			file_data_sc_free_ci(fd);
			}
		}

	return ok;
}


static void file_util_rename_dir_full(FileData *fd, const gchar *new_path, GtkWidget *parent, UtilityPhase phase, const FileUtilDoneFunc &done_func)
{
	UtilityData *ud;

	ud = file_util_data_new(UtilityType::RENAME_FOLDER);

	ud->phase = phase;
	ud->with_sidecars = TRUE; /* does not matter, the directory should not have sidecars
	                            and the content must be handled including sidecars */

	ud->dir_fd = file_data_ref(fd);
	ud->flist = nullptr;
	ud->content_list = nullptr;
	ud->parent = parent;

	ud->done_func = done_func;
	ud->dest_path = g_strdup(new_path);

	ud->messages.title = _("Rename");
	ud->messages.question = _("Rename folder?");
	ud->messages.desc_flist = _("The folder contains the following files");
	ud->messages.desc_source_fd = "";
	ud->messages.fail = _("Rename failed");

	if (!file_util_rename_dir_prepare(ud, new_path))
		{
		file_util_warn_op_in_progress(ud->messages.fail);
		file_util_data_free(ud);
		return;
		}

	file_util_dialog_run(ud);
}

static gboolean file_util_write_metadata_first_after_done(gpointer data)
{
	auto dd = static_cast<UtilityDelayData *>(data);

	/* start the delayed operation with original arguments */
	switch (dd->type)
		{
		case UtilityType::FILTER:
		case UtilityType::EDITOR:
			file_util_start_editor_full(dd->editor_key, nullptr, dd->flist, dd->dest_path, nullptr, dd->parent, dd->phase);
			break;
		case UtilityType::COPY:
			file_util_copy_full(nullptr, dd->flist, dd->dest_path, dd->parent, dd->phase);
			break;
		default:
			g_warning("unsupported type");
		}
	g_free(dd->dest_path);
	g_free(dd->editor_key);
	g_free(dd);
	return G_SOURCE_REMOVE;
}

static gboolean file_util_write_metadata_first(UtilityType type, UtilityPhase phase, GList *flist, const gchar *dest_path, const gchar *editor_key, GtkWidget *parent)
{
	GList *unsaved = nullptr;
	UtilityDelayData *dd;

	GList *work;

	work = flist;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;

		if (fd->change)
			{
			file_data_list_free(unsaved);
			return FALSE; /* another op. in progress, let the caller handle it */
			}

		if (fd->modified_xmp) /* has unsaved metadata */
			{
			unsaved = g_list_prepend(unsaved, file_data_ref(fd));
			}
		}

	if (!unsaved) return FALSE;

	/* save arguments of the original operation */

	dd = g_new0(UtilityDelayData, 1);

	dd->type = type;
	dd->phase = phase;
	dd->flist = flist;
	dd->dest_path = g_strdup(dest_path);
	dd->editor_key = g_strdup(editor_key);
	dd->parent = parent;

	const auto file_util_write_metadata_first_done = [dd](gboolean success, const gchar *)
	{
		if (success)
			{
			dd->idle_id = g_idle_add(file_util_write_metadata_first_after_done, dd);
			return;
			}

		/* the operation was cancelled */
		file_data_list_free(dd->flist);
		g_free(dd->dest_path);
		g_free(dd->editor_key);
		g_free(dd);
	};
	file_util_write_metadata(nullptr, unsaved, parent, FALSE, file_util_write_metadata_first_done);
	return TRUE;
}


/* full-featured entry points
*/

void file_util_delete(FileData *source_fd, GList *source_list, GtkWidget *parent, gboolean safe_delete, gboolean force_dialog)
{
	const gboolean confirm = force_dialog || (safe_delete ? options->file_ops.confirm_move_to_trash : options->file_ops.confirm_delete);

	file_util_delete_full(source_fd, source_list, parent, safe_delete, confirm ? UtilityPhase::START : UtilityPhase::ENTERING, nullptr, force_dialog);
}

void file_util_delete_notify_done(FileData *source_fd, GList *source_list, GtkWidget *parent, gboolean safe_delete, const FileUtilDoneFunc &done_func)
{
	file_util_delete_full(source_fd, source_list, parent, safe_delete, options->file_ops.confirm_delete ? UtilityPhase::START : UtilityPhase::ENTERING, done_func);
}

void file_util_write_metadata(FileData *source_fd, GList *source_list, GtkWidget *parent, gboolean force_dialog, const FileUtilDoneFunc &done_func)
{
	file_util_write_metadata_full(source_fd, source_list, parent,
	                              ((options->metadata.save_in_image_file && options->metadata.confirm_write) || force_dialog) ? UtilityPhase::START : UtilityPhase::ENTERING,
	                              done_func);
}

void file_util_copy(FileData *source_fd, GList *source_list, const gchar *dest_path, GtkWidget *parent)
{
	file_util_copy_full(source_fd, source_list, dest_path, parent, UtilityPhase::START);
}

void file_util_move(FileData *source_fd, GList *source_list, const gchar *dest_path, GtkWidget *parent)
{
	file_util_move_full(source_fd, source_list, dest_path, parent, UtilityPhase::START);
}

void file_util_rename(FileData *source_fd, GList *source_list, GtkWidget *parent)
{
	file_util_rename_full(source_fd, source_list, nullptr, parent, UtilityPhase::START);
}

// Consumes lists containing folders; ordinary file lists use the existing file operations.
static gboolean file_util_transfer_folder(GList *list, const gchar *dest_path, GtkWidget *parent, gboolean move)
{
	bool has_folder = false;
	for (GList *work = list; work; work = work->next)
		{
		if (isdir(static_cast<FileData *>(work->data)->path)) has_folder = true;
		}
	if (!has_folder) return FALSE;

	g_autoptr(FileDataList) owned_list = list;
	const gchar *title = move ? _("Move folder") : _("Copy folder");
	if (list->next || !dest_path)
		{
		warning_dialog(title, _("Transfer one folder at a time."), GQ_ICON_DIALOG_ERROR, parent);
		return TRUE;
		}

	auto source = std::make_shared<FileDataRef>(static_cast<FileData *>(list->data));
	g_autofree gchar *canonical_source = g_canonicalize_filename((*source)->path, nullptr);
	g_autofree gchar *name = g_path_get_basename(canonical_source);
	g_autofree gchar *destination = g_build_filename(dest_path, name, nullptr);
	struct stat destination_stat;
	const gboolean exists = lstat_utf8(destination, &destination_stat);
	const gboolean merge = exists && S_ISDIR(destination_stat.st_mode) && !islink((*source)->path);
	if (exists && !merge)
		{
		g_autofree gchar *message = g_strdup_printf(_("The destination already exists:\n%s\n\nChoose another folder."), destination);
		warning_dialog(title, message, GQ_ICON_DIALOG_ERROR, parent);
		return TRUE;
		}
	if (!(move ? file_data_sc_add_ci_move(*source, dest_path) : file_data_sc_add_ci_copy(*source, dest_path)))
		{
		warning_dialog(title, _("Another operation in progress.\n"), GQ_ICON_DIALOG_ERROR, parent);
		return TRUE;
		}
	const std::string source_path = canonical_source;
	const std::string destination_path = destination;
	auto source_removed = std::make_shared<gboolean>(FALSE);
	auto actual_destination = std::make_shared<std::string>();
	file_tree_task_run(title, parent,
		[source_path, destination_path, move, merge, source_removed, actual_destination](FileTreeOperation *operation, GError **error)
			{
			g_autofree gchar *source_fs = path_from_utf8(source_path.c_str());
			g_autofree gchar *destination_fs = path_from_utf8(destination_path.c_str());
			g_autoptr(GFile) source_file = g_file_new_for_path(source_fs);
			g_autoptr(GFile) destination_file = g_file_new_for_path(destination_fs);
			g_autoptr(GFile) destination_parent = g_file_get_parent(destination_file);
			g_autofree gchar *parent_path = destination_parent ? g_file_get_path(destination_parent) : nullptr;
			g_autofree gchar *real_source = realpath(source_fs, nullptr);
			g_autofree gchar *real_parent = parent_path ? realpath(parent_path, nullptr) : nullptr;
			if (!real_source || !real_parent)
				{
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("Source or destination folder does not exist."));
				return FALSE;
				}
			g_autoptr(GFile) resolved_source = g_file_new_for_path(real_source);
			g_autoptr(GFile) resolved_parent = g_file_new_for_path(real_parent);
			if (g_file_equal(resolved_parent, resolved_source) || g_file_has_prefix(resolved_parent, resolved_source))
				{
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Cannot transfer a folder into itself or one of its subfolders."));
				return FALSE;
				}
			if (merge)
				{
				const gboolean success = file_tree_merge(source_file, destination_file, move, *source_removed, error, operation);
				*actual_destination = operation->destination;
				return success;
				}
			const gboolean success = move ? file_tree_move(source_file, destination_file, error, operation)
			                              : file_tree_copy(source_file, destination_file, error, operation);
			*source_removed = move && success;
			return success;
			},
		[source, move, source_removed, actual_destination](gboolean success, const GError *error)
			{
			if (success && (!move || *source_removed))
				{
				if (move && !actual_destination->empty() && *actual_destination != (*source)->change->dest)
					{
					// Rename records an exact path, including an automatically chosen basename.
					file_data_free_ci(*source);
					if (!file_data_sc_add_ci_rename(*source, actual_destination->c_str()))
						{
						file_data_send_notification(*source, NOTIFY_REREAD);
						return;
						}
					}
				file_data_apply_ci(*source);
				}
			else
				{
				// A partial merge keeps the source folder and refreshes both parents.
				file_data_send_notification(*source, NOTIFY_CHANGE);
				if (!success)
					{
					warning_dialog(move ? _("Move failed") : _("Copy failed"),
					               error ? error->message : _("Unknown error"), GQ_ICON_DIALOG_ERROR, nullptr);
					}
				}
			file_data_free_ci(*source);
			});
	return TRUE;
}

/* these avoid the location entry dialog unless there is an error, and
 * dest_path must be a valid directory path
 */
void file_util_move_simple(GList *list, const gchar *dest_path, GtkWidget *parent)
{
	if (file_util_transfer_folder(list, dest_path, parent, TRUE)) return;
	file_util_move_full(nullptr, list, dest_path, parent, UtilityPhase::ENTERING);
}

void file_util_copy_simple(GList *list, const gchar *dest_path, GtkWidget *parent)
{
	if (file_util_transfer_folder(list, dest_path, parent, FALSE)) return;
	file_util_copy_full(nullptr, list, dest_path, parent, UtilityPhase::ENTERING);
}

void file_util_rename_simple(FileData *fd, const gchar *dest_path, GtkWidget *parent)
{
	file_util_rename_full(fd, nullptr, dest_path, parent, UtilityPhase::ENTERING);
}


void file_util_start_editor_from_file(const gchar *key, FileData *fd, GtkWidget *parent)
{
	file_util_start_editor_full(key, fd, nullptr, nullptr, nullptr, parent, UtilityPhase::ENTERING);
}

void file_util_start_editor_from_filelist(const gchar *key, GList *list, const gchar *working_directory, GtkWidget *parent)
{
	file_util_start_editor_full(key, nullptr, list, nullptr, working_directory, parent, UtilityPhase::ENTERING);
}

void file_util_start_filter_from_filelist(const gchar *key, GList *list, const gchar *dest_path, GtkWidget *parent)
{
	file_util_start_editor_full(key, nullptr, list, dest_path, nullptr, parent, UtilityPhase::ENTERING);
}

void file_util_delete_single(FileData *fd, GtkWidget *parent, gboolean trash)
{
	const gboolean confirm = trash ? options->file_ops.confirm_move_to_trash : options->file_ops.confirm_delete;
	file_util_delete_path_full(fd, parent, confirm ? UtilityPhase::START : UtilityPhase::ENTERING, trash, true);
}

void file_util_delete_dir(FileData *fd, GtkWidget *parent)
{
	file_util_delete_dir(fd, parent, options->file_ops.safe_delete_enable && !options->file_ops.no_trash);
}

void file_util_delete_dir(FileData *fd, GtkWidget *parent, gboolean trash)
{
	const gboolean confirm = trash ? options->file_ops.confirm_move_dir_to_trash : options->file_ops.confirm_delete_dir;
	file_util_delete_path_full(fd, parent, confirm ? UtilityPhase::START : UtilityPhase::ENTERING, trash);
}

struct CreateFolderdData
{
	FileUtilDoneFunc done_func;
};

static void create_folder_cb(GFile *folder, gpointer data)
{
	auto cfd = static_cast<CreateFolderdData *>(data);

	if (folder)
		{
		g_autofree gchar *current_folder = g_file_get_path(folder);
		if (g_file_test(current_folder, G_FILE_TEST_IS_DIR))
			{
			cfd->done_func(TRUE, current_folder);
			}
		else
			{
			log_printf("warning, folder %s was not created\n", current_folder);

			g_autoptr(GNotification) notification = g_notification_new("Geeqie"); // NOTRANSLATE: Application name.
			GApplication *app = g_application_get_default ();

			g_notification_set_title(notification, _("Create Folder"));
			g_notification_set_body(notification, _("Folder was not created"));
			g_notification_set_priority(notification, G_NOTIFICATION_PRIORITY_URGENT);
			g_notification_set_default_action(notification, "app.null");

			g_application_send_notification(G_APPLICATION(app), "folder-not-created-notification", notification);
			}
		}

	g_free(cfd);
}

void file_util_create_dir(const gchar *path, GtkWidget *parent, const FileUtilDoneFunc &done_func)
{
	if (!GTK_IS_WINDOW(parent))
		{
		parent = widget_get_toplevel(parent);
		}

	auto cfd = g_new0(CreateFolderdData, 1);
	cfd->done_func = done_func;

	FileDialogData fdd{};

	/* The select-folder interface is simpler for creating a new
	 * folder than the create-folder interface
	 */
	fdd.action = FileDialogAction::SELECT_FOLDER;
	fdd.accept_text = _("Close");
	fdd.callback = create_folder_cb;
	fdd.data = cfd;
	fdd.filename = path;
	fdd.title = _("Geeqie - Create Folder");
	fdd.parent = GTK_WINDOW(parent);

	file_dialog_show(fdd);
}

void file_util_rename_dir(FileData *source_fd, const gchar *new_path, GtkWidget *parent, const FileUtilDoneFunc &done_func)
{
	file_util_rename_dir_full(source_fd, new_path, parent, UtilityPhase::ENTERING, done_func);
}

static GdkContentProvider *clipboard_build_provider(const PathList &path_list, gboolean quoted, ClipboardAction action)
{
	/* Plain text version */
	g_autoptr(GString) text = g_string_new("");

	for (auto work = path_list.cbegin(); work != path_list.cend(); ++work)
		{
		if (quoted)
			{
			g_autofree gchar *q = g_shell_quote(work->c_str());
			g_string_append(text, q);
			}
		else
			{
			g_string_append(text, work->c_str());
			}

		if (std::next(work) != path_list.cend())
			{
			g_string_append_c(text, ' ');
			}
		}

	GdkContentProvider *text_provider =
	        gdk_content_provider_new_typed(G_TYPE_STRING, text->str);

	/* GNOME copied-files format */
	g_autoptr(GString) copied = g_string_new(action == ClipboardAction::CUT ? "cut" : "copy");

	for (const std::string &path : path_list)
		{
		g_autofree gchar *uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
		g_string_append(copied, "\n");
		g_string_append(copied, uri);
		}

	g_autoptr(GBytes) copied_bytes = g_bytes_new(copied->str, copied->len);

	GdkContentProvider *copied_provider =
	        gdk_content_provider_new_for_bytes("x-special/gnome-copied-files",
	                                           copied_bytes);

	GdkContentProvider *providers[] = {
		text_provider,
		copied_provider
	};

	return gdk_content_provider_new_union(providers, G_N_ELEMENTS(providers));
}

static void path_list_to_clipboard(const PathList &path_list, gboolean quoted, ClipboardAction action)
{
	GdkDisplay *display = gdk_display_get_default();
	if (!display)
		{
		return;
		}

	g_autoptr(GdkContentProvider) provider = clipboard_build_provider(path_list, quoted, action);
	if (!provider)
		{
		return;
		}

	if (options->clipboard_selection == CLIPBOARD_PRIMARY ||
	    options->clipboard_selection == CLIPBOARD_BOTH)
		{
		GdkClipboard *clipboard = gdk_display_get_primary_clipboard(display);
		if (clipboard)
			{
			gdk_clipboard_set_content(clipboard, provider);
			}
		}

	if (options->clipboard_selection == CLIPBOARD_CLIPBOARD ||
	    options->clipboard_selection == CLIPBOARD_BOTH)
		{
		GdkClipboard *clipboard = gdk_display_get_clipboard(display);
		if (clipboard)
			{
			gdk_clipboard_set_content(clipboard, provider);
			}
		}
}

/**
 * @brief
 * @param fd
 * @param quoted
 * @param action
 */
void file_util_copy_path_to_clipboard(FileData *fd, gboolean quoted, ClipboardAction action)
{
	if (!fd || !*fd->path) return;

	path_list_to_clipboard({ fd->path }, quoted, action);
}

/**
 * @brief
 * @param fd_list List of FileData, takes ownership
 * @param quoted
 * @param action
 */
void file_util_path_list_to_clipboard(FileDataList *fd_list, gboolean quoted, ClipboardAction action)
{
	// FIXME Is it safe to use FileList::to_path_list()?
	static const auto get_path_list = [](gpointer data, gpointer user_data)
	{
		auto *fd = static_cast<FileData *>(data);
		if (!fd || !*fd->path) return;

		auto *path_list = static_cast<PathList *>(user_data);
		path_list->emplace_back(fd->path);
	};
	PathList path_list;
	g_list_foreach(fd_list, get_path_list, &path_list);

	path_list_to_clipboard(path_list, quoted, action);

	file_data_list_free(fd_list);
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
