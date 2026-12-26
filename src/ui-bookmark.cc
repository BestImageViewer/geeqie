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

#include "ui-bookmark.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#include <glib-object.h>
#include <pango/pango.h>

#include "actions.h"
#include "compat.h"
#include "dnd.h"
#include "filedata.h"
#include "history-list.h"
#include "intl.h"
#include "layout.h"
#include "main-defines.h"
#include "misc.h"
#include "options.h"
#include "path-availability.h"
#include "pixbuf-util.h"
#include "thumb.h"
#include "ui-file-chooser.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-tabcomp.h"
#include "ui-utildlg.h"
#include "win32-compat.h"

/*
 *-----------------------------------------------------------------------------
 * bookmarks
 *-----------------------------------------------------------------------------
 */

#define BOOKMARK_DATA_KEY "bookmarkdata"
#define MARKER_PATH "[path]"
#define MARKER_ICON "[icon]"

namespace
{

/** Icon value meaning "use the last image viewed in the bookmark folder" */
constexpr const gchar *icon_last_image = "[last-image]";

constexpr gint bookmark_icon_size_default = 16;

/** Icon sizes offered in the context menu, in logical pixels */
constexpr std::array<std::pair<const gchar *, gint>, 4> bookmark_icon_sizes{{
	{N_("Small"), 16},
	{N_("Medium"), 32},
	{N_("Large"), 48},
	{N_("Extra large"), 64},
}};

struct ThumbLoaderDeleter
{
	void operator()(ThumbLoader *tl) const { thumb_loader_free(tl); }
};

struct BookButtonData
{
	std::string text;
	std::string name;
	std::string path;
	std::string icon;
	gboolean suppress_activation = FALSE;
	bool activate_image = false; /**< the pending click ends a double click that opens the destination or icon image */
	guint saved_position = 0;

	GtkWidget *icon_box = nullptr; /**< not owned, holds the icon widget */
	gint icon_size = bookmark_icon_size_default; /**< logical pixels */
	gint icon_scale = 1; /**< display scale factor */
	std::unique_ptr<ThumbLoader, ThumbLoaderDeleter> thumb_loader;
	bool destination_available = false; /**< the destination may be read without blocking */
	bool last_image_pending = false; /**< the last image icon waits to be loaded */

	[[nodiscard]] bool uses_last_image() const { return icon == icon_last_image; }
};

struct BookMarkData
{
	GtkWidget *widget;
	GtkWidget *box;
	GtkWidget *items; /**< container of the buttons, inside box */
	std::string key;
	std::string selected_key;
	std::string selected_path;
	std::string selected_style = "suggested-action"; /**< CSS class replacing "flat" on the selected entries */

	BookmarkSelectFunc select_func;
	BookmarkDropFunc drop_func;
	BookmarkTooltipFunc tooltip_func;

	gboolean no_defaults;
	gboolean editable;
	gboolean only_directories;
	gboolean select_only_on_ctrl;
	gboolean numbered;
	gboolean check_availability = FALSE;
	bool unavailable_last = false;
	guint order_idle_id = 0;
	guint icon_idle_id = 0; /**< loads pending last image icons */
	PathAvailabilityKind availability_kind = PathAvailabilityKind::ANY;
	bool check_activation = true;
	GWeakRef availability_root;
	gulong availability_handler = 0;

	gint icon_size = bookmark_icon_size_default; /**< logical pixels */
	gint icon_scale = 1; /**< display scale factor icons are rendered at */
	gboolean grid = FALSE; /**< show the buttons in a reflowing grid instead of a vertical list */
	BookmarkViewFunc view_func;
	BookmarkImageActivateFunc image_activate_func;

	GtkWidget *active_button;
};

struct BookmarkDropData
{
	GtkWidget *list;
	gchar *path;
	BookmarkDropInfo info;
	GList *files;
	GtkWidget *icon_button;
};

struct BookPropData
{
	GtkWidget *name_entry;
	GtkWidget *path_entry;
	GtkWidget *icon_entry;
	GtkWidget *last_image_check;

	std::string key;
	std::string text;
};

enum {
	TARGET_URI_LIST,
	TARGET_X_URL,
	TARGET_TEXT_PLAIN
};

std::vector<BookMarkData *> bookmark_widget_list;
std::vector<std::pair<std::string, std::string>> bookmark_default_list;

const gchar *bookmark_icon(const gchar *path)
{
	if (!isfile(path)) return nullptr;

	g_autofree gchar *real_path = realpath(path, nullptr);

	return strstr(real_path, get_collections_dir()) ? PIXBUF_INLINE_COLLECTION : GQ_ICON_FILE;
}

BookButtonData *bookmark_button_data(GtkWidget *button)
{
	return static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(button), "bookbuttondata"));
}

/**
 * @brief Returns the bookmark buttons in display order
 */
std::vector<GtkWidget *> bookmark_buttons(const BookMarkData *bm)
{
	std::vector<GtkWidget *> buttons;

	if (GTK_IS_FLOW_BOX(bm->items))
		{
		/* Flow boxes wrap each button in a GtkFlowBoxChild, kept in sorted order */
		for (gint i = 0; GtkFlowBoxChild *child = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(bm->items), i); ++i)
			{
			buttons.push_back(gtk_flow_box_child_get_child(child));
			}
		return buttons;
		}

	for (GtkWidget *child = gtk_widget_get_first_child(bm->items); child; child = gtk_widget_get_next_sibling(child))
		{
		buttons.push_back(child);
		}

	return buttons;
}

void bookmark_items_append(BookMarkData *bm, GtkWidget *button)
{
	if (GTK_IS_FLOW_BOX(bm->items))
		{
		gtk_flow_box_append(GTK_FLOW_BOX(bm->items), button);
		/* Only the button takes the focus */
		gtk_widget_set_focusable(gtk_widget_get_parent(button), FALSE);
		}
	else
		{
		gtk_box_append(GTK_BOX(bm->items), button);
		}
}

void bookmark_items_remove_all(BookMarkData *bm)
{
	/* The context menu target is one of the removed buttons */
	bm->active_button = nullptr;

	while (GtkWidget *child = gtk_widget_get_first_child(bm->items))
		{
		if (GTK_IS_FLOW_BOX(bm->items))
			{
			gtk_flow_box_remove(GTK_FLOW_BOX(bm->items), child);
			}
		else
			{
			gtk_box_remove(GTK_BOX(bm->items), child);
			}
		}
}

/**
 * @brief Returns the button in the next row (@a down) or previous row that is
 * horizontally closest to @a from, or nullptr
 */
GtkWidget *bookmark_grid_button_in_adjacent_row(const BookMarkData *bm, GtkWidget *from, bool down)
{
	graphene_rect_t from_bounds;
	if (!gtk_widget_compute_bounds(from, bm->items, &from_bounds)) return nullptr;

	const gfloat from_y = from_bounds.origin.y;
	const gfloat from_x = from_bounds.origin.x + (from_bounds.size.width / 2);

	GtkWidget *target = nullptr;
	gfloat target_y = 0;
	gfloat target_dx = 0;
	for (GtkWidget *button : bookmark_buttons(bm))
		{
		graphene_rect_t bounds;
		if (!gtk_widget_compute_bounds(button, bm->items, &bounds)) continue;

		const gfloat y = bounds.origin.y;
		if (down ? y <= from_y : y >= from_y) continue;

		const gfloat dx = std::abs(bounds.origin.x + (bounds.size.width / 2) - from_x);
		const bool closer_row = !target || (down ? y < target_y : y > target_y);
		if (closer_row || (y == target_y && dx < target_dx))
			{
			target = button;
			target_y = y;
			target_dx = dx;
			}
		}

	return target;
}

/**
 * @brief Moves the keyboard focus between the buttons of a grid
 *
 * The flow box tracks the focus on its own children, which do not take the
 * focus here, so its default cursor movement does not reach the buttons.
 */
gboolean bookmark_grid_move_cursor_cb(GtkFlowBox *, GtkMovementStep step, gint count, gboolean, gboolean, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);
	const auto buttons = bookmark_buttons(bm);
	if (buttons.empty() || count == 0) return FALSE;

	auto *root = gtk_widget_get_root(bm->items);
	GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr;
	const auto it = std::find_if(buttons.cbegin(), buttons.cend(),
	                             [focus](GtkWidget *button){ return focus && (focus == button || gtk_widget_is_ancestor(focus, button)); });
	if (it == buttons.cend()) return FALSE;

	GtkWidget *target = nullptr;
	GtkDirectionType direction;
	switch (step)
		{
		case GTK_MOVEMENT_VISUAL_POSITIONS:
			{
			if (gtk_widget_get_direction(bm->items) == GTK_TEXT_DIR_RTL) count = -count;
			direction = (count > 0) ? GTK_DIR_RIGHT : GTK_DIR_LEFT;
			const auto index = std::distance(buttons.cbegin(), it) + count;
			if (index >= 0 && static_cast<size_t>(index) < buttons.size()) target = buttons[index];
			break;
			}
		case GTK_MOVEMENT_DISPLAY_LINES:
			direction = (count > 0) ? GTK_DIR_DOWN : GTK_DIR_UP;
			target = *it;
			for (gint i = 0; target && i < std::abs(count); ++i)
				{
				target = bookmark_grid_button_in_adjacent_row(bm, target, count > 0);
				}
			break;
		case GTK_MOVEMENT_BUFFER_ENDS:
			direction = (count > 0) ? GTK_DIR_DOWN : GTK_DIR_UP;
			target = (count > 0) ? buttons.back() : buttons.front();
			break;
		default:
			return FALSE;
		}

	if (target && target != *it)
		{
		gtk_widget_grab_focus(target);
		}
	else
		{
		gtk_widget_keynav_failed(*it, direction);
		}

	return TRUE;
}

bool bookmark_unavailable(GtkWidget *button)
{
	return g_object_get_data(G_OBJECT(button), "destination-unavailable") != nullptr; // NOTRANSLATE: Object data key.
}

/**
 * @brief Checks whether button @a a is shown before button @a b
 *
 * Buttons follow their saved order, with unavailable destinations last when
 * the list asks for it.
 */
bool bookmark_order_before(const BookMarkData *bm, GtkWidget *a, GtkWidget *b)
{
	if (bm->unavailable_last && bookmark_unavailable(a) != bookmark_unavailable(b))
		return !bookmark_unavailable(a);
	auto *first = bookmark_button_data(a);
	auto *second = bookmark_button_data(b);
	if (!first || !second) return first && !second;
	return first->saved_position < second->saved_position;
}

/**
 * @brief Creates the button container for the current layout, replacing any previous one
 */
void bookmark_items_create(BookMarkData *bm)
{
	if (bm->items) gtk_box_remove(GTK_BOX(bm->box), bm->items);

	if (bm->grid)
		{
		bm->items = gtk_flow_box_new();
		gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(bm->items), GTK_SELECTION_NONE);
		gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(bm->items), TRUE);
		gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(bm->items), G_MAXINT16);
		gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(bm->items), FALSE);
		gtk_widget_set_valign(bm->items, GTK_ALIGN_START);
		g_signal_connect(bm->items, "move-cursor", G_CALLBACK(bookmark_grid_move_cursor_cb), bm);
		/* A flow box cannot reorder its children, so it sorts them instead */
		gtk_flow_box_set_sort_func(GTK_FLOW_BOX(bm->items), [](GtkFlowBoxChild *a, GtkFlowBoxChild *b, gpointer data)
			{
			auto *bm = static_cast<BookMarkData *>(data);
			GtkWidget *first = gtk_flow_box_child_get_child(a);
			GtkWidget *second = gtk_flow_box_child_get_child(b);
			if (bookmark_order_before(bm, first, second)) return -1;
			return bookmark_order_before(bm, second, first) ? 1 : 0;
			}, bm, nullptr);
		}
	else
		{
		bm->items = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
		}

	gtk_box_append(GTK_BOX(bm->box), bm->items);

	/* A grid reflows to the available width instead of scrolling horizontally */
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(bm->widget),
	                               bm->grid ? GTK_POLICY_NEVER : GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
}

/**
 * @brief Checks whether @a widget is one of the buttons of @a bm
 */
bool bookmark_is_button(const BookMarkData *bm, GtkWidget *widget)
{
	return widget && g_object_get_data(G_OBJECT(widget), "bookbuttondata") && gtk_widget_is_ancestor(widget, bm->items);
}

/**
 * @brief Returns the bookmark list data of the list containing @a button
 */
BookMarkData *bookmark_data_for_button(GtkWidget *button)
{
	for (GtkWidget *widget = gtk_widget_get_parent(button); widget; widget = gtk_widget_get_parent(widget))
		{
		if (auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(widget), BOOKMARK_DATA_KEY))) return bm;
		}

	return nullptr;
}

} // namespace

static void bookmark_populate_all(const std::string &key);
static void bookmark_availability_map_cb(GtkWidget *list, gpointer);
static void bookmark_button_load_last_image(BookButtonData *b);

static void bookmark_apply_order(BookMarkData *bm)
{
	if (GTK_IS_FLOW_BOX(bm->items))
		{
		gtk_flow_box_invalidate_sort(GTK_FLOW_BOX(bm->items));
		return;
		}

	auto buttons = bookmark_buttons(bm);
	std::stable_sort(buttons.begin(), buttons.end(), [bm](GtkWidget *a, GtkWidget *b)
		{
		return bookmark_order_before(bm, a, b);
		});
	GtkWidget *previous = nullptr;
	for (auto *button : buttons)
		{
		if (gtk_widget_get_prev_sibling(button) != previous)
			gtk_box_reorder_child_after(GTK_BOX(bm->items), button, previous);
		previous = button;
		}
}

static void bookmark_availability_changed(GtkWidget *button, bool available)
{
	if (auto *child = gtk_button_get_child(GTK_BUTTON(button)))
		gtk_widget_set_opacity(child, available ? 1.0 : 0.5);
	g_object_set_data(G_OBJECT(button), "destination-unavailable", GINT_TO_POINTER(!available)); // NOTRANSLATE: Object data key.
	if (auto *b = bookmark_button_data(button))
		{
		const bool was_available = b->destination_available;
		b->destination_available = available;
		if (!available && b->thumb_loader)
			{
			b->thumb_loader.reset();
			b->last_image_pending = true;
			}
		else if (available && !was_available && b->last_image_pending)
			{
			bookmark_button_load_last_image(b);
			}
		}
	auto *bm = bookmark_data_for_button(button);
	if (!bm || !bm->unavailable_last || bm->order_idle_id) return;
	// Coalesce completed checks without rebuilding buttons or changing focus.
	bm->order_idle_id = g_idle_add(+[](gpointer data) -> gboolean
		{
		auto *current = static_cast<BookMarkData *>(data);
		current->order_idle_id = 0;
		bookmark_apply_order(current);
		return G_SOURCE_REMOVE;
		}, bm);
}

static GtkWidget *bookmark_move_target(BookMarkData *bm, GtkWidget *button, gint direction)
{
	const auto buttons = bookmark_buttons(bm);
	const auto it = std::find(buttons.cbegin(), buttons.cend(), button);
	if (it == buttons.cend()) return nullptr;
	const auto index = std::distance(buttons.cbegin(), it) + direction;
	if (index < 0 || index >= static_cast<std::remove_const_t<decltype(index)>>(buttons.size())) return nullptr;
	auto *target = buttons[index];
	if (bm->unavailable_last && bookmark_unavailable(button) != bookmark_unavailable(target)) return nullptr;
	return target;
}


static BookButtonData *bookmark_from_string(const gchar *text)
{
	if (!text)
		{
		auto *b = new BookButtonData();
		b->name = _("New Bookmark");
		b->path = homedir();
		return b;
		}

	const gchar *path_ptr = strstr(text, MARKER_PATH);
	const gchar *icon_ptr = strstr(text, MARKER_ICON);

	if (path_ptr && icon_ptr && icon_ptr < path_ptr)
		{
		log_printf("warning, bookmark icon must be after path\n");
		return nullptr;
		}

	auto *b = new BookButtonData();
	b->text = text;

	if (path_ptr)
		{
		static const size_t marker_path_len = strlen(MARKER_PATH);
		gint l;

		l = path_ptr - text;
		b->name.assign(text, l);
		path_ptr += marker_path_len;
		if (icon_ptr)
			{
			l = icon_ptr - path_ptr;
			b->path.assign(path_ptr, l);
			}
		else
			{
			b->path = path_ptr;
			}
		}
	else
		{
		b->name = text;
		}

	if (icon_ptr)
		{
		static const size_t marker_icon_len = strlen(MARKER_ICON);
		b->icon = icon_ptr + marker_icon_len;
		}

	return b;
}

static gchar *bookmark_string(const gchar *name, const gchar *path, const gchar *icon)
{
	if (!name) name = _("New Bookmark");

	if (icon && icon[0] != '\0')
		{
		return g_strdup_printf("%s" MARKER_PATH "%s" MARKER_ICON "%s", name, path, icon);
		}

	return g_strdup_printf("%s" MARKER_PATH "%s", name, path);
}

/**
 * @brief Returns the image a double click on @a b opens
 *
 * This is the destination when it is an image, otherwise the image
 * file shown as icon.
 * @return Newly allocated path, or nullptr for folders and collections
 * without an image icon
 */
static gchar *bookmark_activation_image(const BookButtonData *b)
{
	if (b->destination_available && isfile(b->path.c_str()) && !file_extension_match(b->path.c_str(), GQ_COLLECTION_EXT))
		{
		return g_strdup(b->path.c_str());
		}

	if (b->uses_last_image())
		{
		g_autofree gchar *image_path = get_recent_viewed_folder_image(b->path.c_str());
		return image_path && isfile(image_path) ? static_cast<gchar *>(g_steal_pointer(&image_path)) : nullptr;
		}

	return !b->icon.empty() && isfile(b->icon.c_str()) ? g_strdup(b->icon.c_str()) : nullptr;
}

static void bookmark_select_cb(GtkWidget *button, gpointer data)
{
	auto bm = static_cast<BookMarkData *>(data);
	BookButtonData *b;

	b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(button), "bookbuttondata"));
	if (!b) return;
	if (b->suppress_activation)
		{
		b->suppress_activation = FALSE;
		return;
		}

	if (b->activate_image)
		{
		b->activate_image = false;
		g_autofree gchar *image_path = bookmark_activation_image(b);
		if (image_path && bm->image_activate_func)
			{
			bm->image_activate_func(image_path);
			return;
			}
		}

	if (bm->check_availability && bm->check_activation)
		{
		const std::string path = b->path;
		const std::string key = bm->key;
		const auto kind = bm->availability_kind;
		// Presentation refreshes must not cancel the user's pending selection.
		path_availability_check(bm->widget, path.c_str(), [path, key, kind](GtkWidget *list, bool available)
			{
			auto *current = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
			if (!current || !current->check_availability || current->key != key || current->availability_kind != kind || !gtk_widget_get_mapped(list)) return;
			for (GtkWidget *target : bookmark_buttons(current))
				{
				auto *item = bookmark_button_data(target);
				if (!item || item->path != path) continue;
				bookmark_availability_changed(target, available);
				const auto select = current->select_func;
				if (available && select) select(path.c_str());
				return;
				}
			}, bm->availability_kind);
		return;
		}
	if (bm->select_func) bm->select_func(b->path.c_str());
}

static void bookmark_select_only_cb(GtkGestureClick *gesture, gint n_press, gdouble, gdouble, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);
	GtkWidget *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	auto *b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(button), "bookbuttondata"));
	if (!b) return;
	b->suppress_activation = FALSE;
	const GdkModifierType state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
	/* The first click already opened the destination, the second one opens its image */
	b->activate_image = n_press == 2 && bm->image_activate_func && !(state & GDK_CONTROL_MASK);
	if (!bm->select_only_on_ctrl) return;
	if (!(state & GDK_CONTROL_MASK)) return;

	b->suppress_activation = TRUE;
	bookmark_list_set_selected_path(bm->widget, b->path.c_str());
}

static void bookmark_drop_data_free(BookmarkDropData *drop_data)
{
	g_object_unref(drop_data->list);
	g_free(drop_data->path);
	file_data_list_free(drop_data->files);
	g_clear_object(&drop_data->icon_button);
	g_free(drop_data);
}

static void bookmark_dnd_file_received(GdkDrop *drop, GList *list, gpointer data)
{
	auto *drop_data = static_cast<BookmarkDropData *>(data);
	if (list && (drop_data->info.allowed_actions & GDK_ACTION_COPY))
		{
		drop_data->files = filelist_copy(list);
		// Release the foreign drag before opening menus or changing widgets.
		// COPY completion prevents the source from deleting files; the queued
		// operation still honors the user's Copy/Move choice.
		gdk_drop_finish(drop, GDK_ACTION_COPY);
		g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer data) -> gboolean
			{
			auto *pending = static_cast<BookmarkDropData *>(data);
			bookmark_list_receive_drop(pending->path, pending->files, pending->info);
			return G_SOURCE_REMOVE;
			}, drop_data, +[](gpointer data) { bookmark_drop_data_free(static_cast<BookmarkDropData *>(data)); });
		return;
		}
	const auto action = bookmark_list_receive_drop(drop_data->path, list, drop_data->info);

	gdk_drop_finish(drop, action);
	bookmark_drop_data_free(drop_data);
}

/** Check the icon bounds rather than treating the shortcut label as an icon drop. */
static bool bookmark_drop_over_icon(GtkWidget *button, gdouble x, gdouble y)
{
	auto *b = bookmark_button_data(button);
	graphene_rect_t bounds;
	graphene_point_t point{static_cast<float>(x), static_cast<float>(y)};
	return b && gtk_widget_compute_bounds(b->icon_box, button, &bounds) && graphene_rect_contains_point(&bounds, &point);
}

/** Preserve source capabilities before Wayland narrows them to the preferred action. */
static GdkDragAction bookmark_dnd_actions(GtkDropTargetAsync *target, GdkDrop *drop)
{
	const auto saved = static_cast<GdkDragAction>(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(target), "bookmark-drop-actions")));
	if (saved) return saved;
	const auto actions = gdk_drop_get_actions(drop);
	g_object_set_data(G_OBJECT(target), "bookmark-drop-actions", GUINT_TO_POINTER(actions));
	return actions;
}

static GdkDragAction bookmark_dnd_motion(GtkDropTargetAsync *target, GdkDrop *drop, gdouble x, gdouble y, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);
	auto *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
	const auto actions = bookmark_dnd_actions(target, drop);
	auto *b = bookmark_button_data(button);
	const bool icon_drop = bm->key == "shortcuts" && bm->editable &&
	                       bookmark_drop_over_icon(button, x, y) && (actions & GDK_ACTION_COPY);
	if (icon_drop) gtk_widget_add_css_class(b->icon_box, "shortcut-icon-drop-active");
	else if (b) gtk_widget_remove_css_class(b->icon_box, "shortcut-icon-drop-active");
	if (icon_drop) return GDK_ACTION_COPY;
	if (!bm->drop_func) return GDK_ACTION_NONE;
	const auto requested = dnd_requested_action(target, drop);
	if (actions & requested) return requested;
	if (actions & GDK_ACTION_COPY) return GDK_ACTION_COPY;
	return actions & GDK_ACTION_MOVE ? GDK_ACTION_MOVE : GDK_ACTION_NONE;
}

static gboolean bookmark_dnd_drop(GtkDropTargetAsync *target, GdkDrop *drop, gdouble x, gdouble y, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);
	GtkWidget *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
	auto *b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(button), "bookbuttondata"));

	if (!bm || !b) return FALSE;
	gtk_widget_remove_css_class(b->icon_box, "shortcut-icon-drop-active");
	if (!bm->drop_func) return FALSE;

	auto *drop_data = g_new0(BookmarkDropData, 1);
	drop_data->list = GTK_WIDGET(g_object_ref(bm->widget));
	drop_data->path = g_strdup(b->path.c_str());
	drop_data->info = {bm->widget, dnd_requested_action(target, drop), bookmark_dnd_actions(target, drop), {0, 0}};
	if (bm->key == "shortcuts" && bm->editable && bookmark_drop_over_icon(button, x, y))
		{
		drop_data->icon_button = GTK_WIDGET(g_object_ref(button));
		drop_data->info.icon_target = drop_data->icon_button;
		}
	graphene_point_t point{static_cast<float>(x), static_cast<float>(y)};
	if (!gtk_widget_compute_point(button, bm->widget, &point, &drop_data->info.position))
		{
		drop_data->info.position = point;
		}

	dnd_read_file_list_async(drop, bookmark_dnd_file_received, drop_data);

	return TRUE;
}

static void bookmark_dnd_init(BookMarkData *bm, GtkWidget *button)
{
	GdkContentFormats *formats = dnd_file_drop_formats();
	GtkDropTargetAsync *drop_target = gtk_drop_target_async_new(formats, static_cast<GdkDragAction>(GDK_ACTION_COPY | GDK_ACTION_MOVE));
	g_signal_connect(drop_target, "drag-enter", G_CALLBACK(bookmark_dnd_motion), bm);
	g_signal_connect(drop_target, "drag-motion", G_CALLBACK(bookmark_dnd_motion), bm);
	g_signal_connect(drop_target, "drag-leave", G_CALLBACK(+[](GtkDropTargetAsync *target, GdkDrop *, gpointer)
		{
		g_object_set_data(G_OBJECT(target), "bookmark-drop-actions", nullptr);
		auto *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
		if (auto *b = bookmark_button_data(button)) gtk_widget_remove_css_class(b->icon_box, "shortcut-icon-drop-active");
		}), nullptr);
	g_signal_connect(drop_target, "drop", G_CALLBACK(bookmark_dnd_drop), bm);
	gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(drop_target));
}

static void bookmark_edit_ok_cb(GenericDialog *, gpointer data)
{
	auto p = static_cast<BookPropData *>(data);

	const char *name = gtk_editable_get_text(GTK_EDITABLE(p->name_entry));
	g_autofree gchar *path = remove_trailing_slash(gtk_editable_get_text(GTK_EDITABLE(p->path_entry)));
	const gboolean use_last_image = gtk_check_button_get_active(GTK_CHECK_BUTTON(p->last_image_check));
	const char *icon = use_last_image ? icon_last_image : gtk_editable_get_text(GTK_EDITABLE(p->icon_entry));

	g_autofree gchar *new_string = bookmark_string(name, path, icon);

	if (!p->text.empty())
		{
		history_list_item_change(p->key.c_str(), p->text.c_str(), new_string);
		}
	else
		{
		history_list_add_to_key(p->key.c_str(), new_string, 0);
		}

	if (path && path[0] != '\0') tab_completion_append_to_history(p->path_entry, path);
	if (!use_last_image && icon && icon[0] != '\0') tab_completion_append_to_history(p->icon_entry, icon);

	bookmark_populate_all(p->key);
}

static void bookmark_edit(const std::string &key, const BookButtonData *bb, GtkWidget *parent)
{
	GtkWidget *table;

	auto *p = new BookPropData();
	p->key = key;
	p->text = bb->text;

	GenericDialog *gd = generic_dialog_new(_("Edit Bookmark"), "bookmark_edit",
	                                       parent, TRUE,
	                                       generic_dialog_dummy_cb, p);
	g_object_set_data_full(G_OBJECT(gd->dialog), "bookpropdata", p, delete_cb<BookPropData>);

	generic_dialog_add_message(gd, nullptr, _("Edit Bookmark"), nullptr, FALSE);

	generic_dialog_add_button(gd, GQ_ICON_OK, "OK",
				  bookmark_edit_ok_cb, TRUE);

	table = pref_table_new(gd->vbox, 4, 2, FALSE, TRUE);
	pref_table_label(table, 0, 0, _("Name:"), GTK_ALIGN_END);

	p->name_entry = gtk_entry_new();
	gtk_widget_set_size_request(p->name_entry, 300, -1);
	entry_set_text(GTK_ENTRY(p->name_entry), bb->name.c_str());
	gtk_grid_attach(GTK_GRID(table), p->name_entry, 1, 0, 1, 1);
	generic_dialog_attach_default(gd, p->name_entry);

	pref_table_label(table, 0, 1, _("Path:"), GTK_ALIGN_END);

	p->path_entry = tab_completion_new_with_history(nullptr, bb->path.c_str(), "bookmark_path", -1);
	tab_completion_add_select_button(p->path_entry, nullptr, TRUE, nullptr, nullptr, nullptr);
	gtk_grid_attach(GTK_GRID(table), tab_completion_get_box(p->path_entry), 1, 1, 1, 1);
	generic_dialog_attach_default(gd, p->path_entry);

	pref_table_label(table, 0, 2, _("Icon:"), GTK_ALIGN_END);

	p->icon_entry = tab_completion_new_with_history(nullptr, bb->uses_last_image() ? "" : bb->icon.c_str(), "bookmark_icons", -1);
	tab_completion_add_select_button(p->icon_entry, _("Select icon"), FALSE, nullptr, nullptr, nullptr);
	GtkWidget *icon_box = tab_completion_get_box(p->icon_entry);
	gtk_grid_attach(GTK_GRID(table), icon_box, 1, 2, 1, 1);
	generic_dialog_attach_default(gd, p->icon_entry);

	p->last_image_check = gtk_check_button_new_with_label(_("Use last image viewed in this folder as icon"));
	gtk_check_button_set_active(GTK_CHECK_BUTTON(p->last_image_check), bb->uses_last_image());
	gtk_widget_set_sensitive(icon_box, !bb->uses_last_image());
	g_signal_connect(p->last_image_check, "toggled", G_CALLBACK(+[](GtkCheckButton *button, gpointer data)
		{
		gtk_widget_set_sensitive(GTK_WIDGET(data), !gtk_check_button_get_active(button));
		}), icon_box);
	gtk_grid_attach(GTK_GRID(table), p->last_image_check, 1, 3, 1, 1);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void bookmark_move(BookMarkData *bm, GtkWidget *button, gint direction)
{
	if (!bm->editable) return;

	auto *b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(button), "bookbuttondata"));
	if (!b) return;

	if (bm->unavailable_last)
		{
		auto *target = bookmark_move_target(bm, button, direction);
		if (!target) return;
		auto *other = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(target), "bookbuttondata"));
		auto *saved = history_list_find_by_key(bm->key.c_str());
		if (!other || !saved) return;
		auto first = std::find(saved->begin(), saved->end(), b->text);
		auto second = std::find(saved->begin(), saved->end(), other->text);
		if (first == saved->end() || second == saved->end()) return;
		std::iter_swap(first, second);
		std::swap(b->saved_position, other->saved_position);
		const auto key = bm->key;
		bm->key = "_TEMPHOLDER";
		bookmark_populate_all(key);
		bm->key = key;
		bookmark_apply_order(bm);
		return;
		}

	const auto buttons = bookmark_buttons(bm);
	const auto it = std::find(buttons.cbegin(), buttons.cend(), button);
	if (it == buttons.cend()) return;

	const gint p = std::distance(buttons.cbegin(), it);
	if (p + direction < 0) return;

	const gint position = p + direction;

	if (bm->grid)
		{
		/* Rebuild, then keep the focus on the moved entry */
		history_list_item_move(bm->key.c_str(), b->text.c_str(), -direction);
		bookmark_populate_all(bm->key);

		const auto moved = bookmark_buttons(bm);
		if (static_cast<size_t>(position) < moved.size()) gtk_widget_grab_focus(moved[position]);
		return;
		}

	std::string key_holder = bm->key;
	bm->key = "_TEMPHOLDER";
	history_list_item_move(key_holder.c_str(), b->text.c_str(), -direction);
	bookmark_populate_all(key_holder);
	bm->key = key_holder;

	GtkWidget *previous = nullptr;
	gint index = 0;
	for (GtkWidget *work : buttons)
		{
		if (work == button) continue;
		if (index >= position) break;

		previous = work;
		index++;
		}

	gtk_box_reorder_child_after(GTK_BOX(bm->items), button, previous);
}

static void bookmark_menu_prop_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto bm = static_cast<BookMarkData *>(data);

	if (!bm->active_button) return;

	auto *b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(bm->active_button), "bookbuttondata"));
	if (!b) return;

	bookmark_edit(bm->key, b, bm->active_button);
}

template<gint direction>
static void bookmark_menu_move_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);

	if (!bm->active_button) return;

	bookmark_move(bm, bm->active_button, direction);
}

static void bookmark_menu_remove_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto bm = static_cast<BookMarkData *>(data);

	if (!bm->active_button) return;

	auto *b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(bm->active_button), "bookbuttondata"));
	if (!b) return;

	history_list_item_remove(bm->key.c_str(), b->text.c_str());
	bookmark_populate_all(bm->key);
}

static void bookmark_menu_append_item(GMenu *menu, const gchar *label, const gchar *icon_name, const gchar *action_name)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(label, action_name);
	g_autoptr(GIcon) icon = ui_icon_new(icon_name);

	g_menu_item_set_icon(item, icon);
	g_menu_append_item(menu, item);
}

static void bookmark_menu_icon_size_cb(GSimpleAction *action, GVariant *value, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);
	const gint size = g_variant_get_int32(value);

	g_simple_action_set_state(action, value);
	bookmark_list_set_icon_size(bm->widget, size);
	if (bm->view_func) bm->view_func(bm->icon_size, bm->grid);
}

static void bookmark_menu_grid_cb(GSimpleAction *action, GVariant *value, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);

	g_simple_action_set_state(action, value);
	bookmark_list_set_grid(bm->widget, g_variant_get_boolean(value));
	if (bm->view_func) bm->view_func(bm->icon_size, bm->grid);
}

static void bookmark_menu_popup(BookMarkData *bm, GtkWidget *button)
{
	g_autoptr(GSimpleActionGroup) action_group = g_simple_action_group_new();
	g_autoptr(GMenu) menu = g_menu_new();

	bm->active_button = button;

	g_autoptr(GSimpleAction) properties_action = g_simple_action_new("properties", nullptr);
	g_autoptr(GSimpleAction) move_up_action = g_simple_action_new("move-up", nullptr);
	g_autoptr(GSimpleAction) move_down_action = g_simple_action_new("move-down", nullptr);
	g_autoptr(GSimpleAction) remove_action = g_simple_action_new("remove", nullptr);

	for (GSimpleAction *action : {properties_action, move_up_action, move_down_action, remove_action})
		{
		g_simple_action_set_enabled(action, bm->editable);
		}

	if (bm->unavailable_last)
		{
		g_simple_action_set_enabled(move_up_action, bm->editable && bookmark_move_target(bm, button, -1));
		g_simple_action_set_enabled(move_down_action, bm->editable && bookmark_move_target(bm, button, 1));
		}

	g_signal_connect(properties_action, "activate", G_CALLBACK(bookmark_menu_prop_cb), bm);
	g_signal_connect(move_up_action, "activate", G_CALLBACK(bookmark_menu_move_cb<-1>), bm);
	g_signal_connect(move_down_action, "activate", G_CALLBACK(bookmark_menu_move_cb<1>), bm);
	g_signal_connect(remove_action, "activate", G_CALLBACK(bookmark_menu_remove_cb), bm);

	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(properties_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(move_up_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(move_down_action));
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(remove_action));

	bookmark_menu_append_item(menu, _("_Properties…"), PIXBUF_INLINE_ICON_PROPERTIES, "bookmark.properties");
	if (bm->grid)
		{
		bookmark_menu_append_item(menu, _("Move _back"), GQ_ICON_GO_PREV, "bookmark.move-up");
		bookmark_menu_append_item(menu, _("Move _forward"), GQ_ICON_GO_NEXT, "bookmark.move-down");
		}
	else
		{
		bookmark_menu_append_item(menu, _("Move _up"), GQ_ICON_GO_UP, "bookmark.move-up");
		bookmark_menu_append_item(menu, _("Move _down"), GQ_ICON_GO_DOWN, "bookmark.move-down");
		}
	bookmark_menu_append_item(menu, _("_Remove"), GQ_ICON_REMOVE, "bookmark.remove");

	if (bm->view_func)
		{
		g_autoptr(GSimpleAction) icon_size_action = g_simple_action_new_stateful("icon-size", G_VARIANT_TYPE_INT32,
		                                                                         g_variant_new_int32(bm->icon_size));
		g_signal_connect(icon_size_action, "change-state", G_CALLBACK(bookmark_menu_icon_size_cb), bm);
		g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(icon_size_action));

		g_autoptr(GMenu) size_menu = g_menu_new();
		for (const auto &[label, size] : bookmark_icon_sizes)
			{
			g_autoptr(GMenuItem) item = g_menu_item_new(_(label), nullptr);
			g_menu_item_set_action_and_target_value(item, "bookmark.icon-size", g_variant_new_int32(size));
			g_menu_append_item(size_menu, item);
			}

		g_autoptr(GSimpleAction) grid_action = g_simple_action_new_stateful("grid", nullptr, g_variant_new_boolean(bm->grid));
		g_signal_connect(grid_action, "change-state", G_CALLBACK(bookmark_menu_grid_cb), bm);
		g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(grid_action));

		g_autoptr(GMenu) section = g_menu_new();
		g_menu_append(section, _("Show as _grid"), "bookmark.grid");
		g_menu_append_submenu(section, _("Icon _size"), G_MENU_MODEL(size_menu));
		g_menu_append_section(menu, nullptr, G_MENU_MODEL(section));
		}

	GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	gtk_widget_insert_action_group(popover, "bookmark", G_ACTION_GROUP(action_group));
	popover_set_parent(popover, button);
	popover_popup(popover);
}

static gboolean bookmark_press_common(GtkWidget *button, guint button_id, gpointer data)
{
	auto bm = static_cast<BookMarkData *>(data);

	if (button_id != GDK_BUTTON_SECONDARY) return FALSE;

	bookmark_menu_popup(bm, button);

	return TRUE;
}

static void bookmark_gesture_press_cb(GtkGestureClick *gesture, gint, gdouble, gdouble, gpointer data)
{
	GtkWidget *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	bookmark_press_common(button, gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)), data);
}

template<int direction>
static void bookmark_move_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);
	auto *root = gtk_widget_get_root(bm->box);
	auto *focus = root ? gtk_root_get_focus(root) : nullptr;
	if (bookmark_is_button(bm, focus)) bookmark_move(bm, focus, direction);
}

const ActionDef bookmark_actions[] =
{
	{"bookmark.move-up", nullptr, N_("Move bookmark or destination up"), bookmark_move_action_cb<-1>,
	 nullptr, ActionStateType::NONE, FALSE, nullptr, 0, nullptr, true},
	{"bookmark.move-down", nullptr, N_("Move bookmark or destination down"), bookmark_move_action_cb<1>,
	 nullptr, ActionStateType::NONE, FALSE, nullptr, 0, nullptr, true},
	{nullptr, nullptr, nullptr, nullptr, nullptr, ActionStateType::NONE, FALSE, nullptr, 0, nullptr}
};

static gboolean bookmark_keypress_cb(GtkEventControllerKey *controller, guint keyval, guint, GdkModifierType state, gpointer data)
{
	GtkWidget *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	auto *b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(button), "bookbuttondata"));
	if (b) b->suppress_activation = FALSE;
	auto bm = static_cast<BookMarkData *>(data);

	if (gtk_widget_has_focus(button) && activate_context_shortcut(button, bookmark_actions, keyval, state)) return TRUE;

	switch (keyval)
		{
		case GDK_KEY_F10:
			if (!(state & GDK_CONTROL_MASK)) return FALSE;
			/* fall through */
		case GDK_KEY_Menu:
			bookmark_menu_popup(bm, button);
			return TRUE;
			break;
		default:
			break;
		}

	return FALSE;
}

static gboolean bookmark_tooltip_cb(GtkWidget *button, gint, gint, gboolean,
                                    GtkTooltip *tooltip, gpointer user_data)
{
	auto *bm = static_cast<BookMarkData *>(user_data);
	auto *b = static_cast<BookButtonData *>(g_object_get_data(G_OBJECT(button), "bookbuttondata"));
	if (!b) return FALSE;

	std::string text = bm->tooltip_func ? bm->tooltip_func(b->path.c_str()) : b->path;
	if (g_object_get_data(G_OBJECT(button), "destination-unavailable"))
		text += std::string("\n") + _("Currently unavailable");
	gtk_tooltip_set_text(tooltip, text.c_str());
	return TRUE;
}

static void bookmark_button_set_icon_widget(BookButtonData *b, GtkWidget *image)
{
	while (GtkWidget *child = gtk_widget_get_first_child(b->icon_box))
		{
		gtk_box_remove(GTK_BOX(b->icon_box), child);
		}

	gtk_widget_set_size_request(b->icon_box, b->icon_size, b->icon_size);
	gtk_widget_set_valign(b->icon_box, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(b->icon_box), image);
}

static GtkWidget *bookmark_image_new_from_icon_name(const BookButtonData *b, const gchar *icon_name)
{
	GtkWidget *image = ui_image_new_from_icon_name(icon_name);
	gtk_image_set_pixel_size(GTK_IMAGE(image), b->icon_size);

	return image;
}

/**
 * @brief Creates a square icon showing @a pixbuf scaled to fit,
 * with transparent bands to preserve the aspect ratio
 *
 * The texture is rendered at the display scale, so it is shown without
 * upscaling on high resolution displays.
 */
static GtkWidget *bookmark_image_new_fit(const BookButtonData *b, GdkPixbuf *pixbuf)
{
	const gint side = b->icon_size * b->icon_scale;
	const gint w = gdk_pixbuf_get_width(pixbuf);
	const gint h = gdk_pixbuf_get_height(pixbuf);
	const gint scaled_w = (w >= h) ? side : std::max(1, (w * side) / h);
	const gint scaled_h = (w >= h) ? std::max(1, (h * side) / w) : side;

	g_autoptr(GdkPixbuf) square = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, side, side);
	gdk_pixbuf_fill(square, 0);
	gdk_pixbuf_scale(pixbuf, square,
	                 (side - scaled_w) / 2, (side - scaled_h) / 2, scaled_w, scaled_h,
	                 (side - scaled_w) / 2.0, (side - scaled_h) / 2.0,
	                 static_cast<gdouble>(scaled_w) / w, static_cast<gdouble>(scaled_h) / h,
	                 GDK_INTERP_BILINEAR);

	g_autoptr(GdkTexture) texture = pixbuf_to_texture(square);
	GtkWidget *image = gtk_image_new_from_paintable(GDK_PAINTABLE(texture));
	gtk_image_set_pixel_size(GTK_IMAGE(image), b->icon_size);

	return image;
}

static void bookmark_thumb_done_cb(ThumbLoader *tl, gpointer data)
{
	auto *b = static_cast<BookButtonData *>(data);

	g_autoptr(GdkPixbuf) pixbuf = thumb_loader_get_pixbuf(tl);
	if (pixbuf) bookmark_button_set_icon_widget(b, bookmark_image_new_fit(b, pixbuf));

	b->thumb_loader.reset();
}

static void bookmark_thumb_error_cb(ThumbLoader *, gpointer data)
{
	auto *b = static_cast<BookButtonData *>(data);

	b->thumb_loader.reset();
}

/**
 * @brief Shows the last image viewed in the bookmark folder as icon
 *
 * The current icon is kept while the thumbnail loads. If no image is
 * known, the default folder icon is shown.
 */
static void bookmark_button_load_last_image(BookButtonData *b)
{
	b->thumb_loader.reset();
	b->last_image_pending = false;

	g_autofree gchar *image_path = get_recent_viewed_folder_image(b->path.c_str());
	if (!image_path)
		{
		bookmark_button_set_icon_widget(b, bookmark_image_new_from_icon_name(b, GQ_ICON_DIRECTORY));
		return;
		}

	FileData *fd = file_data_new_group(image_path);

	if (fd->thumb_pixbuf)
		{
		bookmark_button_set_icon_widget(b, bookmark_image_new_fit(b, fd->thumb_pixbuf));
		file_data_unref(fd);
		return;
		}

	/* Use the file list thumbnail size, the loader stores its result in the shared FileData */
	b->thumb_loader.reset(thumb_loader_new(options->thumbnails.size.width, options->thumbnails.size.height));
	thumb_loader_set_callbacks(b->thumb_loader.get(),
	                           bookmark_thumb_done_cb,
	                           bookmark_thumb_error_cb,
	                           nullptr,
	                           b);

	if (!thumb_loader_start(b->thumb_loader.get(), fd))
		{
		b->thumb_loader.reset();
		}

	file_data_unref(fd);
}

static void bookmark_button_set_icon(BookButtonData *b)
{
	if (b->uses_last_image())
		{
		if (!gtk_widget_get_first_child(b->icon_box))
			{
			bookmark_button_set_icon_widget(b, bookmark_image_new_from_icon_name(b, GQ_ICON_DIRECTORY));
			}
		/* Reading the folder may block, see bookmark_schedule_icon_load() */
		b->last_image_pending = true;
		return;
		}

	if (b->icon.empty())
		{
		bookmark_button_set_icon_widget(b, bookmark_image_new_from_icon_name(b, GQ_ICON_DIRECTORY));
		return;
		}

	if (isfile(b->icon.c_str()))
		{
		g_autofree gchar *iconl = path_from_utf8(b->icon.c_str());
		g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new_from_file(iconl, nullptr);
		bookmark_button_set_icon_widget(b, pixbuf ? bookmark_image_new_fit(b, pixbuf)
		                                          : bookmark_image_new_from_icon_name(b, GQ_ICON_DIRECTORY));
		return;
		}

	/* Theme icons are rendered by GTK at the display scale */
	const gboolean known = gtk_icon_theme_has_icon(gtk_icon_theme_get_for_display(gdk_display_get_default()), b->icon.c_str());
	bookmark_button_set_icon_widget(b, bookmark_image_new_from_icon_name(b, known ? b->icon.c_str() : GQ_ICON_DIRECTORY));
}

/**
 * @brief Returns the scale factor icons of @a widget are rendered at
 *
 * Before the widget is shown, the largest scale of all monitors is used.
 */
static gint bookmark_icon_scale(GtkWidget *widget)
{
	if (gtk_widget_get_root(widget)) return gtk_widget_get_scale_factor(widget);

	gint scale = 1;
	GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
	for (guint i = 0; i < g_list_model_get_n_items(monitors); ++i)
		{
		g_autoptr(GdkMonitor) monitor = GDK_MONITOR(g_list_model_get_item(monitors, i));
		scale = std::max(scale, gdk_monitor_get_scale_factor(monitor));
		}

	return scale;
}

/**
 * @brief Loads the pending last image icons of buttons with an available destination
 *
 * Finding the last image reads the destination folder, which blocks on an
 * unresponsive mount. It is therefore never done while the buttons are built:
 * lists checking availability load the icon once the destination is known to
 * be available, other lists load it when idle.
 */
static void bookmark_schedule_icon_load(BookMarkData *bm)
{
	if (bm->icon_idle_id) return;

	bm->icon_idle_id = g_idle_add(+[](gpointer data) -> gboolean
		{
		auto *bm = static_cast<BookMarkData *>(data);
		bm->icon_idle_id = 0;

		for (GtkWidget *button : bookmark_buttons(bm))
			{
			auto *b = bookmark_button_data(button);
			if (b && b->last_image_pending && b->destination_available) bookmark_button_load_last_image(b);
			}

		return G_SOURCE_REMOVE;
		}, bm);
}

/**
 * @brief Re-renders the icons of all buttons, after a size or scale change
 */
static void bookmark_refresh_icons(BookMarkData *bm)
{
	bm->icon_scale = bookmark_icon_scale(bm->box);

	for (GtkWidget *button : bookmark_buttons(bm))
		{
		auto *b = bookmark_button_data(button);
		if (!b) continue;

		b->icon_size = bm->icon_size;
		b->icon_scale = bm->icon_scale;
		bookmark_button_set_icon_widget(b, bookmark_image_new_from_icon_name(b, GQ_ICON_DIRECTORY));
		bookmark_button_set_icon(b);
		}

	bookmark_schedule_icon_load(bm);
}

/**
 * @brief Refreshes the icons of bookmarks showing the last image viewed in the folder of @a image_path
 */
static void bookmark_recent_image_changed_cb(const gchar *image_path, gpointer)
{
	g_autofree gchar *dir = g_path_get_dirname(image_path);

	for (BookMarkData *bm : bookmark_widget_list)
		{
		for (GtkWidget *button : bookmark_buttons(bm))
			{
			auto *b = bookmark_button_data(button);
			if (!b || !b->uses_last_image() || b->path != dir) continue;

			bookmark_button_load_last_image(b);
			}
		}
}

static void bookmark_button_set_selected(const BookMarkData *bm, GtkWidget *button, bool selected)
{
	gtk_widget_remove_css_class(button, selected ? "flat" : bm->selected_style.c_str());
	gtk_widget_add_css_class(button, selected ? bm->selected_style.c_str() : "flat");
}

static void bookmark_add_button(BookMarkData *bm, const gchar *text, guint &position)
{
	BookButtonData *b = bookmark_from_string(text);
	if (!b) return;
	b->saved_position = ++position;

	if (b->name == ".")
		{
		g_autofree gchar *directory = history_list_get_last_directory();
		b->path = directory;

		g_autofree gchar *buf = bookmark_string(".", b->path.c_str(), b->icon.c_str());
		history_list_item_change("bookmarks", b->text.c_str(), buf);
		b->text = buf;
		}

	GtkWidget *button = gtk_button_new();
	if (bm->key == "shortcuts" && !bm->grid) gtk_widget_add_css_class(button, "shortcut-list-item");
	bookmark_button_set_selected(bm, button, bm->key == bm->selected_key && b->path == bm->selected_path);
	/* Attach the data first: a grid sorts its buttons by it when they are added */
	g_object_set_data_full(G_OBJECT(button), "bookbuttondata", b, delete_cb<BookButtonData>);
	bookmark_items_append(bm, button);

	/* In a grid the name is shown below the icon */
	GtkWidget *box = gtk_box_new(bm->grid ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	gtk_button_set_child(GTK_BUTTON(button), box);

	b->icon_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	if (bm->key == "shortcuts") gtk_widget_set_tooltip_text(b->icon_box, _("Drop one image here to choose whether to use it as the shortcut icon or transfer the file."));
	if (bm->grid) gtk_widget_set_halign(b->icon_box, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(box), b->icon_box);
	b->icon_size = bm->icon_size;
	b->icon_scale = bm->icon_scale;
	b->destination_available = !bm->check_availability;
	bookmark_button_set_icon(b);
	if (b->last_image_pending) bookmark_schedule_icon_load(bm);

	GtkWidget *label_box = box;
	if (bm->grid)
		{
		label_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
		gtk_widget_set_halign(label_box, GTK_ALIGN_CENTER);
		gtk_box_append(GTK_BOX(box), label_box);
		}

	if (bm->numbered && position <= 9)
		{
		g_autofree gchar *number = g_strdup_printf("%u", position);
		pref_label_new(label_box, number);
		}
	GtkWidget *name_label = pref_label_new(label_box, b->name.c_str());
	if (bm->grid)
		{
		constexpr gint grid_label_max_width_chars = 12;

		gtk_label_set_ellipsize(GTK_LABEL(name_label), PANGO_ELLIPSIZE_END);
		gtk_label_set_max_width_chars(GTK_LABEL(name_label), grid_label_max_width_chars);
		}

	if (bm->check_availability)
		{
		gtk_widget_set_opacity(box, 0.5);
		path_availability_check(button, b->path.c_str(), bookmark_availability_changed, bm->availability_kind);
		}

	g_signal_connect(G_OBJECT(button), "clicked",
	                 G_CALLBACK(bookmark_select_cb), bm);
	bookmark_dnd_init(bm, button);

	GtkGesture *gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_PRIMARY);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
	g_signal_connect(gesture, "pressed", G_CALLBACK(bookmark_select_only_cb), bm);
	gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(gesture));

	gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_SECONDARY);
	g_signal_connect(gesture, "pressed", G_CALLBACK(bookmark_gesture_press_cb), bm);
	gtk_widget_add_controller(button, GTK_EVENT_CONTROLLER(gesture));
	GtkEventController *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_name(controller, "bookmark-shortcuts");
	g_signal_connect(controller, "key-pressed", G_CALLBACK(bookmark_keypress_cb), bm);
	gtk_widget_add_controller(button, controller);

	gtk_widget_set_has_tooltip(button, TRUE);
	g_signal_connect(G_OBJECT(button), "query-tooltip", G_CALLBACK(bookmark_tooltip_cb), bm);
}

static void bookmark_populate(BookMarkData *bm)
{
	bm->icon_scale = bookmark_icon_scale(bm->box);

	bookmark_items_remove_all(bm);

	if (!bm->no_defaults && !history_list_find_by_key(bm->key.c_str()))
		{
		if (bookmark_default_list.empty())
			{
			g_autofree gchar *home_buf = bookmark_string(_("Home"), homedir(), nullptr);
			history_list_add_to_key(bm->key.c_str(), home_buf, 0);

			if (bm->key != "shortcuts")
				{
				g_autofree gchar *directory = history_list_get_last_directory();
				g_autofree gchar *buf = bookmark_string(".", directory, nullptr);
				history_list_add_to_key(bm->key.c_str(), buf, 0);
				}

			const gchar *path = get_desktop_dir();
			if (isname(path))
				{
				g_autofree gchar *buf = bookmark_string(_("Desktop"), path, nullptr);
				history_list_add_to_key(bm->key.c_str(), buf, 0);
				}
			}

		for (const auto &[name, default_path] : bookmark_default_list)
			{
			g_autofree gchar *directory = nullptr;
			const gchar *path = default_path.c_str();

			if (name == ".")
				{
				if (bm->key == "shortcuts") continue;

				directory = history_list_get_last_directory();
				path = directory;
				}

			g_autofree gchar *buf = bookmark_string(name.c_str(), path, nullptr);
			history_list_add_to_key(bm->key.c_str(), buf, 0);
			}
		}

	const HistoryList *history_list = history_list_find_by_key(bm->key.c_str());
	if (!history_list) return;

	guint position = 0;
	for (auto work = history_list->crbegin(); work != history_list->crend(); ++work)
		{
		bookmark_add_button(bm, work->c_str(), position);
		}
}

static void bookmark_populate_all(const std::string &key)
{
	for (BookMarkData *bm : bookmark_widget_list)
		{
		if (bm->key != key) continue;

		bookmark_populate(bm);
		}
}

struct BookmarkListDropData
{
	GtkWidget *list;
};

static void bookmark_list_dnd_file_received(GdkDrop *drop, GList *files, gpointer data)
{
	auto *drop_data = static_cast<BookmarkListDropData *>(data);
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(drop_data->list), BOOKMARK_DATA_KEY));
	gboolean added = FALSE;

	if (bm && bm->editable)
		{
		for (GList *work = files; work; work = work->next)
			{
			auto *fd = static_cast<FileData *>(work->data);
			if (bm->only_directories && !isdir(fd->path)) continue;

			g_autofree gchar *entry = bookmark_string(filename_from_path(fd->path), fd->path, bookmark_icon(fd->path));
			history_list_add_to_key(bm->key.c_str(), entry, 0);
			added = TRUE;
			}

		if (added) bookmark_populate_all(bm->key);
		}

	gdk_drop_finish(drop, added ? GDK_ACTION_COPY : GDK_ACTION_NONE);
	g_object_unref(drop_data->list);
	g_free(drop_data);
}

static gboolean bookmark_list_dnd_drop(GtkDropTargetAsync *, GdkDrop *drop, gdouble, gdouble, gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);
	if (!bm->editable) return FALSE;

	auto *drop_data = g_new(BookmarkListDropData, 1);
	drop_data->list = GTK_WIDGET(g_object_ref(bm->widget));
	dnd_read_file_list_async(drop, bookmark_list_dnd_file_received, drop_data);

	return TRUE;
}

static void bookmark_list_dnd_init(BookMarkData *bm)
{
	GdkContentFormats *formats = dnd_file_drop_formats();
	GtkDropTargetAsync *drop_target = gtk_drop_target_async_new(formats, GDK_ACTION_COPY);
	g_signal_connect(drop_target, "drop", G_CALLBACK(bookmark_list_dnd_drop), bm);
	gtk_widget_add_controller(bm->widget, GTK_EVENT_CONTROLLER(drop_target));
}

static void bookmark_data_destroy(gpointer data)
{
	auto *bm = static_cast<BookMarkData *>(data);

	if (bm->order_idle_id) g_source_remove(bm->order_idle_id);
	if (bm->icon_idle_id) g_source_remove(bm->icon_idle_id);

	if (auto it = std::find(bookmark_widget_list.cbegin(), bookmark_widget_list.cend(), bm);
	    it != bookmark_widget_list.cend())
		{
		bookmark_widget_list.erase(it);
		}

	g_autoptr(GObject) root = G_OBJECT(g_weak_ref_get(&bm->availability_root));
	if (root && bm->availability_handler && g_signal_handler_is_connected(root, bm->availability_handler))
		g_signal_handler_disconnect(root, bm->availability_handler);
	g_weak_ref_clear(&bm->availability_root);
	delete bm;
}

const ActionDef *get_bookmark_actions()
{
	return bookmark_actions;
}

GtkWidget *bookmark_list_new(const gchar *key, const BookmarkSelectFunc &select_func)
{
	auto *bm = new BookMarkData();
	g_weak_ref_init(&bm->availability_root, nullptr);
	bm->key = key ? key : "bookmarks";
	bm->select_func = select_func;
	bm->drop_func = nullptr;
	bm->no_defaults = FALSE;
	bm->editable = TRUE;
	bm->only_directories = FALSE;

	GtkWidget *scrolled = gtk_scrolled_window_new();

	g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout(scrolled, "reasonable width");
	GqSize size;
	pango_layout_get_pixel_size(layout, &size.width, &size.height);
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(scrolled), size.width);

	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

	bm->widget = scrolled;
	bm->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	register_widget_context_shortcuts(bm->box, "bookmark", bookmark_actions, bm);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), bm->box);

	bookmark_items_create(bm);

	bookmark_populate(bm);

	g_object_set_data_full(G_OBJECT(bm->box), BOOKMARK_DATA_KEY, bm, bookmark_data_destroy);
	g_object_set_data(G_OBJECT(scrolled), BOOKMARK_DATA_KEY, bm);
	g_signal_connect(scrolled, "map", G_CALLBACK(bookmark_availability_map_cb), nullptr);
	bookmark_list_dnd_init(bm);

	bookmark_widget_list.push_back(bm);

	g_signal_connect(bm->box, "notify::scale-factor", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer data)
		{
		auto *bm = static_cast<BookMarkData *>(data);
		if (bookmark_icon_scale(bm->box) != bm->icon_scale) bookmark_refresh_icons(bm);
		}), bm);

	static bool recent_image_notify_registered = false;
	if (!recent_image_notify_registered)
		{
		recent_viewed_folder_image_notify_add(bookmark_recent_image_changed_cb, nullptr);
		recent_image_notify_registered = true;
		}

	return scrolled;
}

void bookmark_list_refresh_availability(GtkWidget *list)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || !bm->check_availability) return;
	for (GtkWidget *button : bookmark_buttons(bm))
		{
		auto *data = bookmark_button_data(button);
		if (!data) continue;
		path_availability_check(button, data->path.c_str(), bookmark_availability_changed, bm->availability_kind);
		}
}

static void bookmark_availability_map_cb(GtkWidget *list, gpointer)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || !bm->check_availability) return;
	bookmark_list_refresh_availability(list);
	auto *root = gtk_widget_get_root(list);
	g_autoptr(GObject) previous = G_OBJECT(g_weak_ref_get(&bm->availability_root));
	if (previous == G_OBJECT(root)) return;
	if (previous && bm->availability_handler && g_signal_handler_is_connected(previous, bm->availability_handler))
		g_signal_handler_disconnect(previous, bm->availability_handler);
	g_weak_ref_set(&bm->availability_root, root);
	bm->availability_handler = 0;
	if (GTK_IS_WINDOW(root))
		bm->availability_handler = g_signal_connect_object(root, "notify::is-active",
			G_CALLBACK(+[](GObject *window, GParamSpec *, gpointer data)
				{
				if (gtk_window_is_active(GTK_WINDOW(window))) bookmark_list_refresh_availability(GTK_WIDGET(data));
				}), list, G_CONNECT_DEFAULT);
}

void bookmark_list_set_check_availability(GtkWidget *list, gboolean enabled, PathAvailabilityKind kind, bool check_activation)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || (bm->check_availability == enabled && bm->availability_kind == kind && bm->check_activation == check_activation)) return;
	bm->check_availability = enabled;
	bm->availability_kind = kind;
	bm->check_activation = check_activation;
	bookmark_populate(bm);
	if (enabled) bookmark_availability_map_cb(list, nullptr);
}

void bookmark_list_set_unavailable_last(GtkWidget *list, bool enabled)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || bm->unavailable_last == enabled) return;
	bm->unavailable_last = enabled;
	bookmark_apply_order(bm);
}

void bookmark_list_set_numbered(GtkWidget *list, gboolean numbered)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || bm->numbered == numbered) return;
	bm->numbered = numbered;
	bookmark_populate(bm);
}

void bookmark_list_set_icon_size(GtkWidget *list, gint size)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || size <= 0 || size == bm->icon_size) return;

	bm->icon_size = size;
	bookmark_refresh_icons(bm);
}

gint bookmark_list_get_icon_size(GtkWidget *list)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));

	return bm ? bm->icon_size : bookmark_icon_size_default;
}

void bookmark_list_set_grid(GtkWidget *list, gboolean grid)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || !grid == !bm->grid) return;

	bm->grid = grid;
	bookmark_items_create(bm);
	bookmark_populate(bm);
}

gboolean bookmark_list_get_grid(GtkWidget *list)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));

	return bm ? bm->grid : FALSE;
}

void bookmark_list_set_view_func(GtkWidget *list, const BookmarkViewFunc &view_func)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->view_func = view_func;
}

void bookmark_list_set_image_activate_func(GtkWidget *list, const BookmarkImageActivateFunc &image_activate_func)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->image_activate_func = image_activate_func;
}

const gchar *bookmark_list_get_path_at_index(GtkWidget *list, guint index)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return nullptr;
	const auto buttons = bookmark_buttons(bm);
	if (index >= buttons.size()) return nullptr;
	auto *b = bookmark_button_data(buttons[index]);
	return b ? b->path.c_str() : nullptr;
}

void bookmark_list_set_key(GtkWidget *list, const gchar *key)
{
	BookMarkData *bm;

	if (!list || !key) return;

	bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->key = key;

	bookmark_populate(bm);
}

void bookmark_list_set_selected_path(GtkWidget *list, const gchar *path)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->selected_key = bm->key;
	bm->selected_path = path ? path : "";
	for (GtkWidget *child : bookmark_buttons(bm))
		{
		auto *b = bookmark_button_data(child);
		bookmark_button_set_selected(bm, child, b && b->path == bm->selected_path);
		}
}

void bookmark_list_set_selected_style(GtkWidget *list, const gchar *css_class)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || !css_class || bm->selected_style == css_class) return;

	const std::string previous = bm->selected_style;
	bm->selected_style = css_class;
	for (GtkWidget *child : bookmark_buttons(bm))
		{
		if (!gtk_widget_has_css_class(child, previous.c_str())) continue;
		gtk_widget_remove_css_class(child, previous.c_str());
		gtk_widget_add_css_class(child, css_class);
		}
}

void bookmark_list_set_tooltip_func(GtkWidget *list, const BookmarkTooltipFunc &tooltip_func)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (bm) bm->tooltip_func = tooltip_func;
}

void bookmark_list_set_select_only_on_ctrl(GtkWidget *list, gboolean enabled)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (bm) bm->select_only_on_ctrl = enabled;
}

const gchar *bookmark_list_get_selected_path(GtkWidget *list)
{
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm || bm->selected_key != bm->key || bm->selected_path.empty()) return nullptr;

	for (GtkWidget *child : bookmark_buttons(bm))
		{
		auto *b = bookmark_button_data(child);
		if (b && b->path == bm->selected_path) return bm->selected_path.c_str();
		}

	return nullptr;
}

void bookmark_list_set_no_defaults(GtkWidget *list, gboolean no_defaults)
{
	BookMarkData *bm;

	bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->no_defaults = no_defaults;
}

void bookmark_list_set_editable(GtkWidget *list, gboolean editable)
{
	BookMarkData *bm;

	bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->editable = editable;
}

void bookmark_list_set_only_directories(GtkWidget *list, gboolean only_directories)
{
	BookMarkData *bm;

	bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->only_directories = only_directories;
}

void bookmark_list_set_drop_func(GtkWidget *list, const BookmarkDropFunc &drop_func)
{
	BookMarkData *bm;

	bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	bm->drop_func = drop_func;
	bookmark_populate(bm);
}

GdkDragAction bookmark_list_receive_drop(const gchar *path, GList *list, const BookmarkDropInfo &info)
{
	if (!path || !list || !gtk_widget_get_mapped(info.widget)) return GDK_ACTION_NONE;
	auto *bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(info.widget), BOOKMARK_DATA_KEY));
	if (!bm || !bm->drop_func) return GDK_ACTION_NONE;
	// A transfer can rebuild the bookmark list while the callback is running.
	const auto drop_func = bm->drop_func;
	return drop_func(path, list, info);
}

GdkDragAction bookmark_receive_icon_drop(GtkWidget *button, GList *files)
{
	if (!button || !files || files->next || !gtk_widget_get_mapped(button)) return GDK_ACTION_NONE;
	auto *bm = bookmark_data_for_button(button);
	auto *b = bookmark_button_data(button);
	if (!bm || !bm->editable || !b) return GDK_ACTION_NONE;
	auto *fd = static_cast<FileData *>(files->data);
	g_autofree gchar *path = path_from_utf8(fd->path);
	if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) return GDK_ACTION_NONE;
	g_autoptr(GdkPixbuf) image = gdk_pixbuf_new_from_file_at_scale(path, bookmark_icon_size_default,
	                                                           bookmark_icon_size_default, TRUE, nullptr);
	if (!image) return GDK_ACTION_NONE;
	g_autofree gchar *entry = bookmark_string(b->name.c_str(), b->path.c_str(), fd->path);
	history_list_item_change(bm->key.c_str(), b->text.c_str(), entry);
	// Rebuilding destroys the target button and its data.
	const std::string key = bm->key;
	bookmark_populate_all(key);
	return GDK_ACTION_COPY;
}

void bookmark_list_add(GtkWidget *list, const gchar *name, const gchar *path)
{
	BookMarkData *bm;

	bm = static_cast<BookMarkData *>(g_object_get_data(G_OBJECT(list), BOOKMARK_DATA_KEY));
	if (!bm) return;

	g_autofree gchar *buf = bookmark_string(name, path, bookmark_icon(path));
	history_list_add_to_key(bm->key.c_str(), buf, 0);

	bookmark_populate_all(bm->key);
}

/**
 * @brief Allows apps to set up the defaults
 */
static void bookmark_add_default(const gchar *name, const gchar *path)
{
	if (!name || !path) return;

	bookmark_default_list.emplace_back(name, path);
}

void bookmark_setup_default()
{
	g_autofree gchar *current_path = get_current_dir();
	bookmark_add_default(".", current_path);
	bookmark_add_default(_("Home"), homedir());
	bookmark_add_default(_("Desktop"), get_desktop_dir());
	bookmark_add_default(_("Collections"), get_collections_dir());
}

struct BookmarkAliasData
{
	GtkWidget *entry;
	GtkWidget *list;
	gchar *selected_dir;
};

static void bookmark_alias_data_free(gpointer data)
{
	auto *bad = static_cast<BookmarkAliasData *>(data);
	g_free(bad->selected_dir);
	g_free(bad);
}

static void bookmark_alias_ok_cb(GenericDialog *, gpointer data)
{
	auto *bad = static_cast<BookmarkAliasData *>(data);
	const char *name = gtk_editable_get_text(GTK_EDITABLE(bad->entry));
	gboolean empty_name = (g_strcmp0(name, "") == 0);

	bookmark_list_add(bad->list, empty_name ? filename_from_path(bad->selected_dir) : name, bad->selected_dir);
}

static void bookmark_prompt_for_alias(GtkWidget *list, const gchar *selected_dir)
{
	auto *bad = g_new0(BookmarkAliasData, 1);
	bad->list = list;
	bad->selected_dir = g_strdup(selected_dir);

	GenericDialog *gd = generic_dialog_new(_("Add Bookmark"), "bookmark_add_alias", widget_get_toplevel(list), TRUE, nullptr, bad);
	g_object_set_data_full(G_OBJECT(gd->dialog), "bookmark_alias_data", bad, bookmark_alias_data_free);

	generic_dialog_add_message(gd, nullptr, _("Optional name"), nullptr, FALSE);
	generic_dialog_add_button(gd, GQ_ICON_OK, _("OK"), bookmark_alias_ok_cb, TRUE);

	GtkWidget *entry = gtk_entry_new();
	gtk_entry_set_placeholder_text(GTK_ENTRY(entry), _("Optional name…"));
	gtk_widget_set_tooltip_text(entry, _("Optional alias name for the shortcut.\nThis may be amended or added from the Sort Manager pane.\nIf none given, the basename of the folder is used"));
	gtk_box_append(GTK_BOX(gd->vbox), entry);
	generic_dialog_attach_default(gd, entry);

	bad->entry = entry;
	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void bookmark_add_response_cb(GFile *file, gpointer data)
{
	if (!file)
		{
		return;
		}

	g_autofree gchar *selected_dir = g_file_get_path(file);
	auto *list = static_cast<GtkWidget *>(data);
	bookmark_prompt_for_alias(list, selected_dir);
}

void bookmark_add_dialog(const gchar *title, GtkWidget *list)
{
	FileDialogData fdd{};

	fdd.action = FileDialogAction::SELECT_FOLDER;
	fdd.accept_text = _("Open");
	fdd.callback = bookmark_add_response_cb;
	fdd.data = list;
	fdd.filename = layout_get_path(get_current_layout());
	fdd.title = title;

	file_dialog_show(fdd);
}

/*
 *-----------------------------------------------------------------------------
 * combo with history key
 *-----------------------------------------------------------------------------
 */

struct HistoryComboData
{
	GtkWidget *control;
	GtkWidget *entry;
	GtkWidget *history_button;
	std::string history_key;
	gint history_levels;
};

static void history_combo_item_cb(GtkWidget *button, gpointer data)
{
	auto hc = static_cast<HistoryComboData *>(data);
	const auto *text = static_cast<const gchar *>(g_object_get_data(G_OBJECT(button), "history-text"));
	if (!text) return;

	entry_set_text(GTK_ENTRY(hc->entry), text);
	gtk_editable_set_position(GTK_EDITABLE(hc->entry), -1);
	gtk_menu_button_set_active(GTK_MENU_BUTTON(hc->history_button), FALSE);
}

static void history_combo_rebuild(HistoryComboData *hc)
{
	GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scrolled), 400);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scrolled), TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);

	gint count = 0;
	const HistoryList *history = history_list_find_by_key(hc->history_key.c_str());
	if (history)
		{
		for (const std::string &item : *history)
			{
			GtkWidget *button = gtk_button_new_with_label(item.c_str());
			gtk_widget_set_halign(button, GTK_ALIGN_FILL);
			gtk_widget_add_css_class(button, "flat");
			g_object_set_data_full(G_OBJECT(button), "history-text", g_strdup(item.c_str()), g_free);
			g_signal_connect(button, "clicked", G_CALLBACK(history_combo_item_cb), hc);
			gtk_box_append(GTK_BOX(list), button);
			count++;
			}
		}

	GtkWidget *popover = gtk_popover_new();
	gtk_popover_set_child(GTK_POPOVER(popover), scrolled);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(hc->history_button), popover);
	gtk_widget_set_sensitive(hc->history_button, count > 0);
}

/* if text is NULL, entry is set to the most recent item */
GtkWidget *history_combo_new(GtkWidget **entry, const gchar *text,
                             std::string history_key, gint max_levels)
{
	auto *hc = new HistoryComboData();
	hc->history_key = std::move(history_key);
	hc->history_levels = max_levels;
	hc->control = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	hc->entry = gtk_entry_new();
	gtk_widget_set_hexpand(hc->entry, TRUE);
	gtk_box_append(GTK_BOX(hc->control), hc->entry);

	hc->history_button = gtk_menu_button_new();
	ui_menu_button_set_icon_name(GTK_MENU_BUTTON(hc->history_button), GQ_ICON_PAN_DOWN);
	gtk_widget_set_tooltip_text(hc->history_button, _("Show history"));
	gtk_widget_set_can_focus(hc->history_button, FALSE);
	gtk_box_append(GTK_BOX(hc->control), hc->history_button);

	g_object_set_data_full(G_OBJECT(hc->control), "history_combo_data", hc, delete_cb<HistoryComboData>);
	g_object_set_data(G_OBJECT(hc->entry), "history_combo_data", hc);
	history_combo_rebuild(hc);

	const HistoryList *history_list = history_list_find_by_key(hc->history_key.c_str());
	if (text)
		{
		entry_set_text(GTK_ENTRY(hc->entry), text);
		}
	else if (history_list && !history_list->empty())
		{
		entry_set_text(GTK_ENTRY(hc->entry), history_list->front().c_str());
		}

	if (entry) *entry = hc->entry;
	return hc->control;
}

/* if text is NULL, current entry text is used
 * widget can be the combo or entry widget
 */
void history_combo_append_history(GtkWidget *widget, const gchar *text)
{
	HistoryComboData *hc;

	hc = static_cast<HistoryComboData *>(g_object_get_data(G_OBJECT(widget), "history_combo_data"));
	if (!hc)
		{
		log_printf("widget is not a history combo\n");
		return;
		}

	g_autofree gchar *new_text = g_strdup(text ? text : gtk_editable_get_text(GTK_EDITABLE(hc->entry)));

	if (new_text && new_text[0] != '\0')
		{
		history_list_add_to_key(hc->history_key.c_str(), new_text, hc->history_levels);
		history_combo_rebuild(hc);
		}
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
