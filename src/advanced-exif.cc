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

#include "advanced-exif.h"

#include <cstring>
#include <string>

#include <gdk/gdk.h>
#include <glib-object.h>
#include <glib.h>
#include <pango/pango.h>

#include <config.h>

#include "accelerators.h"
#include "actions.h"
#include "dnd.h"
#include "exif.h"
#include "filedata.h"
#include "intl.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "misc.h"
#include "ui-fileops.h"
#include "ui-misc.h"
#include "window.h"

struct ExifData;
struct ExifItem;

namespace
{

/*
 *-------------------------------------------------------------------
 * EXIF window
 *-------------------------------------------------------------------
 */

enum {
	EXIF_ADVCOL_TAG = 0,
	EXIF_ADVCOL_NAME,
	EXIF_ADVCOL_VALUE,
	EXIF_ADVCOL_FORMAT,
	EXIF_ADVCOL_ELEMENTS,
	EXIF_ADVCOL_DESCRIPTION,
	EXIF_ADVCOL_COUNT
};

struct AdvancedExifRow
{
	GObject parent_instance;
	gchar *values[EXIF_ADVCOL_COUNT];
	gchar *display_values[EXIF_ADVCOL_COUNT];
};

struct AdvancedExifRowClass
{
	GObjectClass parent_class;
};

struct ExifWin
{
	GtkWidget *window;
	GtkWidget *scrolled;
	GtkWidget *column_view;
	GtkWidget *label_file_name;
	GtkWidget *source;
	gboolean updating_sources;
	GtkWidget *search_bar;
	GtkWidget *search_entry;
	GtkColumnViewColumn *columns[EXIF_ADVCOL_COUNT];
	GListStore *store;
	GtkSingleSelection *selection;
	gint search_column;

	FileData *fd;
};

constexpr gint ADVANCED_EXIF_COLUMN_WIDTHS[] = {90, 260, 200, 100, 80, 260};

constexpr gchar ADVANCED_EXIF_SOURCE_PATHS[] = "advanced-exif-source-paths";

constexpr gchar ADVANCED_EXIF_ROW_DATA[] = "advanced-exif-row-data";
constexpr gchar ADVANCED_EXIF_COLUMN_DATA[] = "advanced-exif-column-data";
constexpr gchar ADVANCED_EXIF_LIST_ITEM_DATA[] = "advanced-exif-list-item-data";

G_DEFINE_TYPE(AdvancedExifRow, advanced_exif_row, G_TYPE_OBJECT)

void advanced_exif_row_finalize(GObject *object)
{
	auto *row = reinterpret_cast<AdvancedExifRow *>(object);

	for (gint n = EXIF_ADVCOL_TAG; n < EXIF_ADVCOL_COUNT; n++)
		{
		g_free(row->values[n]);
		g_free(row->display_values[n]);
		}

	G_OBJECT_CLASS(advanced_exif_row_parent_class)->finalize(object);
}

void advanced_exif_row_class_init(AdvancedExifRowClass *row_class)
{
	GObjectClass *object_class = G_OBJECT_CLASS(row_class);
	object_class->finalize = advanced_exif_row_finalize;
}

void advanced_exif_row_init(AdvancedExifRow *)
{
}

#if HAVE_EXIV2
// Bound Pango layout work when recycled cells contain large metadata values.
gchar *advanced_exif_preview(const gchar *value)
{
	GString *preview = g_string_sized_new(512);
	const gchar *next = value ? value : "";
	for (gint count = 0; *next && count < 512; count++)
		{
		const gunichar character = g_utf8_get_char(next);
		g_string_append_unichar(preview, g_unichar_isspace(character) || g_unichar_iscntrl(character) ? ' ' : character);
		next = g_utf8_next_char(next);
		}
	if (*next) g_string_append(preview, "…");
	return g_string_free(preview, FALSE);
}

AdvancedExifRow *advanced_exif_row_new(const gchar *tag, const gchar *name, const gchar *value,
                                       const gchar *format, const gchar *elements, const gchar *description)
{
	auto *row = reinterpret_cast<AdvancedExifRow *>(g_object_new(advanced_exif_row_get_type(), nullptr));

	row->values[EXIF_ADVCOL_TAG] = g_strdup(tag);
	row->values[EXIF_ADVCOL_NAME] = g_strdup(name);
	row->values[EXIF_ADVCOL_VALUE] = g_strdup(value);
	row->values[EXIF_ADVCOL_FORMAT] = g_strdup(format);
	row->values[EXIF_ADVCOL_ELEMENTS] = g_strdup(elements);
	row->values[EXIF_ADVCOL_DESCRIPTION] = g_strdup(description);

	for (gint n = 0; n < EXIF_ADVCOL_COUNT; n++)
		{
		row->display_values[n] = advanced_exif_preview(row->values[n]);
		}

	return row;
}
#endif

} // namespace

static const gchar *advanced_exif_source_path(ExifWin *ew)
{
	auto *paths = static_cast<GPtrArray *>(g_object_get_data(G_OBJECT(ew->source), ADVANCED_EXIF_SOURCE_PATHS));
	const guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(ew->source));
	return paths && selected < paths->len ? static_cast<const gchar *>(paths->pdata[selected]) : nullptr;
}

#if HAVE_EXIV2
// Inspect sidecars independently of the metadata writing policy for this format.
static gchar *advanced_exif_sidecar_path(FileData *fd, const gchar *suffix)
{
	const gsize basename_length = fd->extension - fd->path;
	for (GList *work = fd->parent ? fd->parent->sidecar_files : fd->sidecar_files; work; work = work->next)
		{
		auto *sidecar = static_cast<FileData *>(work->data);
		if (std::strncmp(sidecar->path, fd->path, basename_length) == 0 &&
		    g_ascii_strcasecmp(sidecar->path + basename_length, suffix) == 0 && isfile(sidecar->path))
			{
			return g_strdup(sidecar->path);
			}
		}
	g_autofree gchar *basename = g_strndup(fd->path, basename_length);
	g_autofree gchar *path = g_strconcat(basename, suffix, nullptr);
	return isfile(path) ? g_steal_pointer(&path) : nullptr;
}

#endif

static void advanced_exif_update(ExifWin *ew)
{
	const gchar *path = advanced_exif_source_path(ew);
	gtk_label_set_text(GTK_LABEL(ew->label_file_name), path ? path : "");

	FileDataRef source = path ? FileData::new_simple(path) : FileDataRef(nullptr);
	ExifData *exif = exif_read_fd(source);

	gtk_widget_set_sensitive(ew->scrolled, !!exif);

	if (!exif)
		{
		g_list_store_remove_all(ew->store);
		return;
		}

#if HAVE_EXIV2
	ExifData *exif_original = exif_get_original(exif);

	g_autoptr(GPtrArray) rows = g_ptr_array_new_with_free_func(g_object_unref);

	ExifItem *item = exif_get_first_item(exif_original);
	while (item)
		{
		g_autofree gchar *tag = g_strdup_printf("0x%04x", exif_item_get_tag_id(item));
		g_autofree gchar *tag_name = exif_item_get_tag_name(item);
		g_autofree gchar *text = exif_item_get_data_as_text(item, exif);
		g_autofree gchar *utf8_text = utf8_validate_or_convert(text);
		const gchar *format = exif_item_get_format_name(item, TRUE);
		const gint elements = exif_item_get_elements(item);
		g_autofree gchar *description = exif_item_get_description(item);
		if (!description || *description == '\0')
			{
			g_free(description);
			description = g_strdup(tag_name);
			}

		const std::string elements_text = std::to_string(elements);
		AdvancedExifRow *row = advanced_exif_row_new(tag, tag_name, utf8_text, format,
		                                                elements_text.c_str(), description);
		g_ptr_array_add(rows, row);
		item = exif_get_next_item(exif_original);
		}
	g_list_store_splice(ew->store, 0, g_list_model_get_n_items(G_LIST_MODEL(ew->store)), rows->pdata, rows->len);
#endif
	exif_free_fd(source, exif);
}

static GdkContentProvider *advanced_exif_dnd_prepare(GtkDragSource *source, gdouble, gdouble, gpointer data)
{
	auto *ew = static_cast<ExifWin *>(data);
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source));
	auto *row = static_cast<AdvancedExifRow *>(g_object_get_data(G_OBJECT(widget), ADVANCED_EXIF_ROW_DATA));
	if (!row) return nullptr;

	auto *list_item = static_cast<GtkListItem *>(g_object_get_data(G_OBJECT(widget), ADVANCED_EXIF_LIST_ITEM_DATA));
	gtk_single_selection_set_selected(ew->selection, gtk_list_item_get_position(list_item));

	const gchar *key = row->values[EXIF_ADVCOL_NAME];

	return key ? gdk_content_provider_new_typed(G_TYPE_STRING, key) : nullptr;
}

static void advanced_exif_source_changed(GObject *, GParamSpec *, gpointer data)
{
	auto *ew = static_cast<ExifWin *>(data);
	if (!ew->updating_sources) advanced_exif_update(ew);
}

void advanced_exif_set_fd(GtkWidget *window, FileData *fd)
{
	ExifWin *ew;

	ew = static_cast<ExifWin *>(g_object_get_data(G_OBJECT(window), "advanced_exif_data"));
	if (!ew) return;

	g_autofree gchar *previous_source = fd && ew->fd && g_strcmp0(fd->path, ew->fd->path) == 0
	                                  ? g_strdup(advanced_exif_source_path(ew)) : nullptr;
	// Acquire the new reference before releasing the previous file.
	FileData *new_fd = file_data_ref(fd);
	file_data_unref(ew->fd);
	ew->fd = new_fd;

	g_autoptr(GPtrArray) paths = g_ptr_array_new_with_free_func(g_free);
	if (fd)
		{
		g_ptr_array_add(paths, g_strdup(fd->path));
#if HAVE_EXIV2
		if (!file_extension_match(fd->path, ".xmp"))
			{
			g_autofree gchar *normal = advanced_exif_sidecar_path(fd, ".xmp");
			g_autofree gchar *suffix = g_strconcat(fd->extension, ".xmp", nullptr);
			g_autofree gchar *extended = advanced_exif_sidecar_path(fd, suffix);
			if (normal) g_ptr_array_add(paths, g_steal_pointer(&normal));
			if (extended) g_ptr_array_add(paths, g_steal_pointer(&extended));
			}
#endif
		}

	g_autoptr(GtkStringList) names = gtk_string_list_new(nullptr);
	guint selected = 0;
	for (guint i = 0; i < paths->len; i++)
		{
		auto *path = static_cast<const gchar *>(paths->pdata[i]);
		gtk_string_list_append(names, filename_from_path(path));
		if (g_strcmp0(path, previous_source) == 0) selected = i;
		}
	ew->updating_sources = TRUE;
	g_object_set_data_full(G_OBJECT(ew->source), ADVANCED_EXIF_SOURCE_PATHS, g_ptr_array_ref(paths),
	                      [](gpointer data) { g_ptr_array_unref(static_cast<GPtrArray *>(data)); });
	gtk_drop_down_set_model(GTK_DROP_DOWN(ew->source), G_LIST_MODEL(names));
	gtk_drop_down_set_selected(GTK_DROP_DOWN(ew->source), paths->len ? selected : GTK_INVALID_LIST_POSITION);
	gtk_widget_set_sensitive(ew->source, paths->len > 1);
	ew->updating_sources = FALSE;
	advanced_exif_update(ew);
}

static void advanced_exif_cell_clicked(GtkGestureClick *gesture, gint, gdouble, gdouble, gpointer data)
{
	auto *ew = static_cast<ExifWin *>(data);
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	auto *row = static_cast<AdvancedExifRow *>(g_object_get_data(G_OBJECT(widget), ADVANCED_EXIF_ROW_DATA));
	if (!row) return;

	auto *list_item = static_cast<GtkListItem *>(g_object_get_data(G_OBJECT(widget), ADVANCED_EXIF_LIST_ITEM_DATA));
	gtk_single_selection_set_selected(ew->selection, gtk_list_item_get_position(list_item));

	const gint column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(widget), ADVANCED_EXIF_COLUMN_DATA));
	ew->search_column = column;
	const gchar *value = row->values[column];
	if (!value) return;

	GdkClipboard *clipboard = gdk_display_get_primary_clipboard(gdk_display_get_default());
	gdk_clipboard_set_text(clipboard, value);
}

static void advanced_exif_factory_setup(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer data)
{
	auto *ew = static_cast<ExifWin *>(data);
	GtkWidget *label = gtk_label_new(nullptr);
	gtk_label_set_xalign(GTK_LABEL(label), 0.0);
	gtk_label_set_single_line_mode(GTK_LABEL(label), TRUE);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(label, TRUE);
	g_object_set_data(G_OBJECT(label), ADVANCED_EXIF_COLUMN_DATA,
	                  g_object_get_data(G_OBJECT(factory), ADVANCED_EXIF_COLUMN_DATA));
	g_object_set_data(G_OBJECT(label), ADVANCED_EXIF_LIST_ITEM_DATA, list_item);

	GtkGesture *click = gtk_gesture_click_new();
	g_signal_connect(click, "released", G_CALLBACK(advanced_exif_cell_clicked), ew);
	gtk_widget_add_controller(label, GTK_EVENT_CONTROLLER(click));

	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, GDK_ACTION_COPY);
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag_source), 0);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(advanced_exif_dnd_prepare), ew);
	gtk_widget_add_controller(label, GTK_EVENT_CONTROLLER(drag_source));

	gtk_list_item_set_child(list_item, label);
}

static void advanced_exif_factory_bind(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer)
{
	GtkWidget *label = gtk_list_item_get_child(list_item);
	auto *row = static_cast<AdvancedExifRow *>(gtk_list_item_get_item(list_item));
	const gint column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(label), ADVANCED_EXIF_COLUMN_DATA));

	gtk_label_set_text(GTK_LABEL(label), row->display_values[column]);
	g_object_set_data(G_OBJECT(label), ADVANCED_EXIF_ROW_DATA, row);
}

static void advanced_exif_factory_unbind(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer)
{
	GtkWidget *label = gtk_list_item_get_child(list_item);
	g_object_set_data(G_OBJECT(label), ADVANCED_EXIF_ROW_DATA, nullptr);
}

static gint advanced_exif_sort_cb(gconstpointer item_a, gconstpointer item_b, gpointer data)
{
	const gint column = GPOINTER_TO_INT(data);
	const auto *row_a = static_cast<const AdvancedExifRow *>(item_a);
	const auto *row_b = static_cast<const AdvancedExifRow *>(item_b);

	if (row_a->values[column] && row_b->values[column])
		{
		return g_utf8_collate(row_a->values[column], row_b->values[column]);
		}
	if (!row_a->values[column] && !row_b->values[column]) return 0;

	return row_a->values[column] ? 1 : -1;
}

static GtkColumnViewColumn *advanced_exif_add_column(ExifWin *ew, const gchar *title,
                                                     gint column_id)
{
	GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
	g_object_set_data(G_OBJECT(factory), ADVANCED_EXIF_COLUMN_DATA, GINT_TO_POINTER(column_id));
	g_signal_connect(factory, "setup", G_CALLBACK(advanced_exif_factory_setup), ew);
	g_signal_connect(factory, "bind", G_CALLBACK(advanced_exif_factory_bind), nullptr);
	g_signal_connect(factory, "unbind", G_CALLBACK(advanced_exif_factory_unbind), nullptr);

	GtkColumnViewColumn *column = gtk_column_view_column_new(title, factory);
	gtk_column_view_column_set_resizable(column, TRUE);
	gtk_column_view_column_set_fixed_width(column, ADVANCED_EXIF_COLUMN_WIDTHS[column_id]);

	GtkSorter *sorter = GTK_SORTER(gtk_custom_sorter_new(advanced_exif_sort_cb,
	                                                   GINT_TO_POINTER(column_id), nullptr));
	gtk_column_view_column_set_sorter(column, sorter);
	g_object_unref(sorter);
	gtk_column_view_append_column(GTK_COLUMN_VIEW(ew->column_view), column);
	ew->columns[column_id] = column;
	g_object_unref(column);

	return column;
}

static gboolean advanced_exif_search_match(const AdvancedExifRow *row, gint column, const gchar *key)
{
	if (!row->values[column]) return FALSE;

	g_autofree gchar *value_folded = g_utf8_casefold(row->values[column], -1);
	g_autofree gchar *key_folded = g_utf8_casefold(key, -1);

	return g_strstr_len(value_folded, -1, key_folded) != nullptr;
}

static gboolean advanced_exif_search(ExifWin *ew, gint direction)
{
	const gchar *key = gtk_editable_get_text(GTK_EDITABLE(ew->search_entry));
	if (!key || *key == '\0') return FALSE;

	GListModel *model = gtk_single_selection_get_model(ew->selection);
	const guint count = g_list_model_get_n_items(model);
	if (count == 0) return FALSE;

	guint selected = gtk_single_selection_get_selected(ew->selection);
	guint start;
	if (selected == GTK_INVALID_LIST_POSITION)
		{
		start = direction > 0 ? 0 : count - 1;
		}
	else if (direction > 0)
		{
		start = (selected + 1) % count;
		}
	else
		{
		start = selected == 0 ? count - 1 : selected - 1;
		}

	for (guint offset = 0; offset < count; offset++)
		{
		const guint position = direction > 0 ? (start + offset) % count : (start + count - offset) % count;
		g_autoptr(GObject) item = static_cast<GObject *>(g_list_model_get_item(model, position));
		auto *row = reinterpret_cast<AdvancedExifRow *>(item);

		if (advanced_exif_search_match(row, ew->search_column, key))
			{
			gtk_single_selection_set_selected(ew->selection, position);
			gtk_column_view_scroll_to(GTK_COLUMN_VIEW(ew->column_view), position,
			                          ew->columns[ew->search_column], GTK_LIST_SCROLL_FOCUS, nullptr);
			return TRUE;
			}
		}

	return FALSE;
}

static void advanced_exif_search_changed(GtkSearchEntry *, gpointer data)
{
	auto *ew = static_cast<ExifWin *>(data);
	gtk_single_selection_set_selected(ew->selection, GTK_INVALID_LIST_POSITION);
	advanced_exif_search(ew, 1);
}

static void advanced_exif_search_next(GtkSearchEntry *, gpointer data)
{
	advanced_exif_search(static_cast<ExifWin *>(data), 1);
}

static void advanced_exif_search_previous(GtkSearchEntry *, gpointer data)
{
	advanced_exif_search(static_cast<ExifWin *>(data), -1);
}

static void advanced_exif_search_stop(GtkSearchEntry *, gpointer data)
{
	auto *ew = static_cast<ExifWin *>(data);
	gtk_editable_set_text(GTK_EDITABLE(ew->search_entry), "");
	gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(ew->search_bar), FALSE);
	gtk_widget_grab_focus(ew->column_view);
}

static gboolean advanced_exif_escape_key_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	if (keyval != GDK_KEY_Escape || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;

	auto *ew = static_cast<ExifWin *>(data);
	if (gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(ew->search_bar)))
		{
		advanced_exif_search_stop(nullptr, ew);
		}
	else
		{
		gtk_window_close(GTK_WINDOW(ew->window));
		}
	return TRUE;
}

static void advanced_exif_search_mode_changed(GtkSearchBar *search_bar, GParamSpec *, gpointer data)
{
	if (gtk_search_bar_get_search_mode(search_bar)) return;

	auto *ew = static_cast<ExifWin *>(data);
	gtk_editable_set_text(GTK_EDITABLE(ew->search_entry), "");
}

static void advanced_exif_window_get_geometry(ExifWin *ew)
{
	LayoutWindow *lw = get_current_layout();
	if (!ew || !lw) return;

	lw->options.advanced_exif_window = widget_get_position_geometry(ew->window);
}

static void advanced_exif_close_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto ew = static_cast<ExifWin *>(data);

	if (!ew) return;

	advanced_exif_window_get_geometry(ew);
	g_signal_handlers_disconnect_by_data(ew->source, ew);
	file_data_unref(ew->fd);
	g_clear_object(&ew->selection);
	g_clear_object(&ew->store);

	gtk_window_destroy(GTK_WINDOW(ew->window));

	g_free(ew);
}

static gboolean advanced_exif_delete_cb(GtkWidget *, gpointer data)
{
	auto ew = static_cast<ExifWin *>(data);

	if (!ew) return FALSE;

	advanced_exif_window_get_geometry(ew);
	g_signal_handlers_disconnect_by_data(ew->source, ew);
	file_data_unref(ew->fd);
	g_clear_object(&ew->selection);
	g_clear_object(&ew->store);

	g_free(ew);

	return FALSE;
}

static void exif_window_context_help_cb(GSimpleAction *, GVariant *, gpointer)
{
	help_window_show("GuideOtherWindowsExif.html"); // NOTRANSLATE: Metadata key defined by the file format.
}

static void exif_window_help_cb(GtkWidget *, gpointer)
{
	help_window_show("GuideOtherWindowsExif.html"); // NOTRANSLATE: Metadata key defined by the file format.
}

static void exif_window_close(ExifWin *ew)
{
	gtk_window_close(GTK_WINDOW(ew->window));
}

static void exif_window_close_cb(GtkWidget *, gpointer data)
{
	auto ew = static_cast<ExifWin *>(data);

	exif_window_close(ew);
}

/* const ActionDef advanced_exif_actions[]
 */
#include "advanced-exif-actions.inc"

const ActionDef *get_advanced_exif_actions()
{
	return advanced_exif_actions;
}

GtkWidget *advanced_exif_new(LayoutWindow *lw)
{
	ExifWin *ew;
	GtkWidget *box;
	GtkWidget *button_box;
	GtkWidget *hbox;

	ew = g_new0(ExifWin, 1);

	ew->window = window_new("view", nullptr, _("Metadata"));
	DEBUG_NAME(ew->window);

    gtk_widget_set_size_request(GTK_WIDGET(ew->window), 900, 600);
    gtk_window_set_default_size(GTK_WINDOW(ew->window), 900, 600);

	gtk_window_set_resizable(GTK_WINDOW(ew->window), TRUE);

	gtk_window_set_default_size(GTK_WINDOW(ew->window), lw->options.advanced_exif_window.width, lw->options.advanced_exif_window.height);
	if (lw->options.advanced_exif_window.x != 0 && lw->options.advanced_exif_window.y != 0)
		{
		}

	g_object_set_data(G_OBJECT(ew->window), "advanced_exif_data", ew);
	g_signal_connect(G_OBJECT(ew->window), "close-request", G_CALLBACK(advanced_exif_delete_cb), ew);
	GtkEventController *key_controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_BUBBLE);
	g_signal_connect(key_controller, "key-pressed", G_CALLBACK(advanced_exif_escape_key_cb), ew);
	gtk_widget_add_controller(ew->window, key_controller);

	GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	gtk_window_set_child(GTK_WINDOW(ew->window), vbox);

	box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	ew->label_file_name = gtk_label_new("");
	gtk_label_set_ellipsize(GTK_LABEL(ew->label_file_name), PANGO_ELLIPSIZE_START);
	gtk_label_set_selectable(GTK_LABEL(ew->label_file_name), TRUE);
	gtk_label_set_xalign(GTK_LABEL(ew->label_file_name), 0.5);
	gtk_label_set_yalign(GTK_LABEL(ew->label_file_name), 0.5);

	gtk_widget_set_hexpand(ew->label_file_name, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(ew->label_file_name, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box), ew->label_file_name);

	gtk_box_append(GTK_BOX(vbox), box);

	GtkWidget *source_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_GAP);
	GtkWidget *source_label = gtk_label_new_with_mnemonic(_("_Source:"));
	ew->source = gtk_drop_down_new(nullptr, nullptr);
	gtk_label_set_mnemonic_widget(GTK_LABEL(source_label), ew->source);
	gtk_widget_set_sensitive(ew->source, FALSE);
	gtk_widget_set_tooltip_text(ew->source, _("Choose the file whose raw metadata is displayed"));
	gtk_box_append(GTK_BOX(source_box), source_label);
	gtk_box_append(GTK_BOX(source_box), ew->source);
	gtk_box_append(GTK_BOX(vbox), source_box);
	g_signal_connect(ew->source, "notify::selected", G_CALLBACK(advanced_exif_source_changed), ew);

	ew->search_bar = gtk_search_bar_new();
	ew->search_entry = gtk_search_entry_new();
	gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(ew->search_entry), _("Search"));
	gtk_search_bar_set_child(GTK_SEARCH_BAR(ew->search_bar), ew->search_entry);
	gtk_search_bar_connect_entry(GTK_SEARCH_BAR(ew->search_bar), GTK_EDITABLE(ew->search_entry));
	gtk_search_bar_set_show_close_button(GTK_SEARCH_BAR(ew->search_bar), TRUE);
	gtk_box_append(GTK_BOX(vbox), ew->search_bar);

	g_signal_connect(ew->search_entry, "search-changed", G_CALLBACK(advanced_exif_search_changed), ew);
	g_signal_connect(ew->search_entry, "activate", G_CALLBACK(advanced_exif_search_next), ew);
	g_signal_connect(ew->search_entry, "next-match", G_CALLBACK(advanced_exif_search_next), ew);
	g_signal_connect(ew->search_entry, "previous-match", G_CALLBACK(advanced_exif_search_previous), ew);
	g_signal_connect(ew->search_entry, "stop-search", G_CALLBACK(advanced_exif_search_stop), ew);
	g_signal_connect(ew->search_bar, "notify::search-mode-enabled",
	                 G_CALLBACK(advanced_exif_search_mode_changed), ew);

	ew->store = g_list_store_new(advanced_exif_row_get_type());
	ew->column_view = gtk_column_view_new(nullptr);
	ew->search_column = EXIF_ADVCOL_DESCRIPTION;
	gtk_search_bar_set_key_capture_widget(GTK_SEARCH_BAR(ew->search_bar), ew->column_view);

	GtkSorter *view_sorter = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(ew->column_view));
	GtkSortListModel *sort_model = gtk_sort_list_model_new(G_LIST_MODEL(g_object_ref(ew->store)),
	                                                     g_object_ref(view_sorter));
	ew->selection = GTK_SINGLE_SELECTION(gtk_single_selection_new(G_LIST_MODEL(sort_model)));
	gtk_single_selection_set_autoselect(ew->selection, FALSE);
	gtk_single_selection_set_can_unselect(ew->selection, TRUE);
	gtk_column_view_set_model(GTK_COLUMN_VIEW(ew->column_view), GTK_SELECTION_MODEL(ew->selection));

	advanced_exif_add_column(ew, _("Description"), EXIF_ADVCOL_DESCRIPTION);
	advanced_exif_add_column(ew, _("Value"), EXIF_ADVCOL_VALUE);
	GtkColumnViewColumn *name_column = advanced_exif_add_column(ew, _("Name"), EXIF_ADVCOL_NAME);
	advanced_exif_add_column(ew, _("Tag"), EXIF_ADVCOL_TAG);
	advanced_exif_add_column(ew, _("Format"), EXIF_ADVCOL_FORMAT);
	advanced_exif_add_column(ew, _("Elements"), EXIF_ADVCOL_ELEMENTS);
	gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(ew->column_view), name_column, GTK_SORT_ASCENDING);

	ew->scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(ew->scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ew->scrolled),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
	gtk_widget_set_hexpand(ew->scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(ew->scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(vbox), ew->scrolled);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ew->scrolled), ew->column_view);

	button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_valign(button_box, GTK_ALIGN_START);
	gtk_box_append(GTK_BOX(vbox), button_box);
	gtk_widget_set_halign(button_box, GTK_ALIGN_END);

	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_set_spacing(GTK_BOX(hbox), PREF_PAD_SPACE);
	gtk_box_append(GTK_BOX(button_box), hbox);

	GtkWidget *button_help = pref_button_new(hbox, GQ_ICON_HELP, _("Help"), G_CALLBACK(exif_window_help_cb), ew);
	g_autofree gchar *help_accel = action_accelerator_label("app.help-contents");
	gtk_widget_set_tooltip_text(button_help, help_accel);
	gtk_widget_set_sensitive(button_help, TRUE);

	GtkWidget *button_close = pref_button_new(hbox, GQ_ICON_CLOSE, _("Close"), G_CALLBACK(exif_window_close_cb), ew);
	g_autofree gchar *close_accel = action_accelerator_label("win.advanced-exif-win-close");
	gtk_widget_set_tooltip_text(button_close, close_accel);
	gtk_widget_set_sensitive(button_close, TRUE);

	GApplication *app = g_application_get_default();
	register_actions_from_table(GTK_APPLICATION(app), ew->window, advanced_exif_actions, get_keyfile_merged(), ew);

	gtk_window_present(GTK_WINDOW(ew->window));
	return ew->window;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
