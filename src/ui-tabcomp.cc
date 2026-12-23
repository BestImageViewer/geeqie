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

#include "ui-tabcomp.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include <gdk/gdk.h>
#include <glib-object.h>

#include "actions.h"
#include "history-list.h"
#include "intl.h"
#include "main-defines.h"
#include "main.h"
#include "misc.h"
#include "options.h"
#include "path-availability.h"
#include "ui-file-chooser.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"


/**
 * @file ui-tabcomp.cc
 *
 * ----------------------------------------------------------------
 * Tab completion routines, can be connected to any gtkentry widget
 * using the tab_completion_add_to_entry() function.
 *
 * Use remove_trailing_slash() to strip the trailing G_DIR_SEPARATOR.
 *
 * ----------------------------------------------------------------
 */

namespace
{

constexpr gint TAB_COMP_POPUP_MAX = 1000;

struct TabCompData
{
	GtkWidget *entry;
	gchar *dir_path;
	GList *file_list;
	TabCompEnterFunc enter_func;
	TabCompTabFunc tab_func;
	TabCompTabAppendFunc tab_append_func;
	TabCompEnterFunc history_func;
	gboolean directory_only;

	GtkWidget *history_button;
	gboolean has_history;
	gchar *history_key;
	gint history_levels;

	GtkWidget *fd_button;
	gchar *fd_title;
	gboolean fd_folders_only;
	gchar *fd_filter;
	gchar *fd_filter_desc;
	gchar *fd_shortcuts;
};

struct TabCompPrefix
{
	bool match(const gchar *text) const
	{
		return strlen(text) >= prefix_len && strncmp(text, prefix, prefix_len) == 0;
	}

	const gchar *prefix;
	size_t prefix_len;
	guint choices;
};

inline TabCompData *tab_completion_get_from_entry(GtkWidget *entry)
{
	return static_cast<TabCompData *>(g_object_get_data(G_OBJECT(entry), "tab_completion_data"));
}

} // namespace


static void tab_completion_select_show(TabCompData *td);
static gint tab_completion_do(TabCompData *td);

static void tab_completion_history_rebuild(TabCompData *td);
static void tab_completion_history_refresh(GObject *button, GParamSpec *, gpointer data);

static bool tab_completion_is_path_history(const TabCompData *td)
{
	return g_strcmp0(td->history_key, "path_list") == 0;
}

static void tab_completion_history_activate(GtkWidget *entry, const char *path)
{
	auto *td = tab_completion_get_from_entry(entry);
	if (!td) return;
	entry_set_text(GTK_ENTRY(entry), path);
	gtk_editable_set_position(GTK_EDITABLE(entry), -1);
	gtk_menu_button_set_active(GTK_MENU_BUTTON(td->history_button), FALSE);
	if (td->history_func) td->history_func(path);
}

static void tab_completion_history_item_cb(GtkWidget *button, gpointer data)
{
	auto *td = static_cast<TabCompData *>(data);
	const auto *text = static_cast<const gchar *>(g_object_get_data(G_OBJECT(button), "history-text"));
	if (!text) return;
	const std::string path = text; // Rebuilding the dropdown can destroy its buttons.
	if (tab_completion_is_path_history(td))
		{
		path_availability_check(td->entry, path.c_str(), [path](GtkWidget *entry, bool available)
			{
			if (!gtk_widget_get_root(entry)) return;
			const auto *history = history_list_find_by_key("path_list");
			if (!history || std::find(history->begin(), history->end(), path) == history->end()) return;
			if (available)
				tab_completion_history_activate(entry, path.c_str());
			else if (auto *current = tab_completion_get_from_entry(entry))
				tab_completion_history_refresh(G_OBJECT(current->history_button), nullptr, current);
			});
		return;
		}
	tab_completion_history_activate(td->entry, path.c_str());
}

static void tab_completion_history_sort(GtkWidget *list)
{
	std::vector<GtkWidget *> rows;
	for (auto *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row)) rows.push_back(row);
	std::sort(rows.begin(), rows.end(), [](GtkWidget *a, GtkWidget *b)
		{
		const bool available_a = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "history-available")) == 1;
		const bool available_b = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "history-available")) == 1;
		if (available_a != available_b) return available_a;
		return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "history-index")) <
		       GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "history-index"));
		});
	GtkWidget *previous = nullptr;
	for (auto *row : rows)
		{
		gtk_box_reorder_child_after(GTK_BOX(list), row, previous);
		previous = row;
		}
}

static gboolean tab_completion_history_focus_cb(GtkWidget *list)
{
	if (!gtk_widget_get_mapped(list)) return G_SOURCE_REMOVE;
	for (auto *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row))
		{
		auto *destination = GTK_IS_BUTTON(row) ? row : gtk_widget_get_first_child(row);
		if (destination && gtk_widget_is_sensitive(destination))
			{
			gtk_widget_grab_focus(destination);
			return G_SOURCE_REMOVE;
			}
		}
	// Wait for availability checks without making removal the default action.
	gtk_widget_grab_focus(list);
	return G_SOURCE_REMOVE;
}

static void tab_completion_history_check(GtkWidget *row)
{
	auto *button = gtk_widget_get_first_child(row);
	const auto *path = static_cast<const gchar *>(g_object_get_data(G_OBJECT(button), "history-text"));
	path_availability_check(row, path, [](GtkWidget *target, bool available)
		{
		auto *button = gtk_widget_get_first_child(target);
		if (!button) return;
		gtk_widget_set_sensitive(button, available);
		gtk_widget_set_tooltip_text(button, available ? nullptr : _("Currently unavailable"));
		g_object_set_data(G_OBJECT(target), "history-available", GINT_TO_POINTER(available ? 1 : 2));
		if (auto *list = gtk_widget_get_parent(target))
			{
			tab_completion_history_sort(list);
			auto *root = gtk_widget_get_root(list);
			if (root && gtk_root_get_focus(root) == list) tab_completion_history_focus_cb(list);
			}
		});
}

static void tab_completion_history_refresh(GObject *button, GParamSpec *, gpointer data)
{
	auto *td = static_cast<TabCompData *>(data);
	if (!gtk_menu_button_get_active(GTK_MENU_BUTTON(button)) || !tab_completion_is_path_history(td)) return;
	auto *popover = gtk_menu_button_get_popover(GTK_MENU_BUTTON(button));
	auto *scrolled = gtk_popover_get_child(popover);
	auto *list = gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(scrolled));
	if (GTK_IS_VIEWPORT(list)) list = gtk_viewport_get_child(GTK_VIEWPORT(list));
	for (auto *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row))
		tab_completion_history_check(row);
}

static void tab_completion_history_remove_row(GtkWidget *row, TabCompData *td)
{
	auto *list = gtk_widget_get_parent(row);
	if (!list) return;
	auto *destination = gtk_widget_get_first_child(row);
	const auto *path = static_cast<const gchar *>(g_object_get_data(G_OBJECT(destination), "history-text"));
	if (!path) return;
	path_availability_cancel(td->entry);
	history_list_item_remove(td->history_key, path);

	auto *scrolled = GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(list, GTK_TYPE_SCROLLED_WINDOW));
	auto *adjustment = gtk_scrolled_window_get_vadjustment(scrolled);
	const double scroll_position = gtk_adjustment_get_value(adjustment);
	auto *root = gtk_widget_get_root(row);
	auto *focus = root ? gtk_root_get_focus(root) : nullptr;
	const bool navigation_focus = focus == destination || (focus && gtk_widget_is_ancestor(focus, destination));
	auto *next = gtk_widget_get_next_sibling(row);
	if (!next) next = gtk_widget_get_prev_sibling(row);
	if (next)
		{
		auto *target = gtk_widget_get_first_child(next);
		if (!navigation_focus || !gtk_widget_is_sensitive(target)) target = gtk_widget_get_last_child(next);
		gtk_widget_grab_focus(target);
		}
	gtk_box_remove(GTK_BOX(list), row);
	gtk_adjustment_set_value(adjustment, scroll_position);
	if (!next)
		{
		gtk_menu_button_popdown(GTK_MENU_BUTTON(td->history_button));
		gtk_widget_set_sensitive(td->history_button, FALSE);
		gtk_widget_grab_focus(td->entry);
		}
}

static void tab_completion_history_remove_cb(GtkWidget *button, gpointer data)
{
	tab_completion_history_remove_row(gtk_widget_get_parent(button), static_cast<TabCompData *>(data));
}

static void tab_completion_history_remove_action_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *list = GTK_WIDGET(data);
	auto *root = gtk_widget_get_root(list);
	auto *row = root ? gtk_root_get_focus(root) : nullptr;
	while (row && gtk_widget_get_parent(row) != list) row = gtk_widget_get_parent(row);
	if (!row) return;
	auto *td = static_cast<TabCompData *>(g_object_get_data(G_OBJECT(list), "history-data"));
	tab_completion_history_remove_row(row, td);
}

const ActionDef history_actions[] =
{
	{"history.remove-entry", GQ_ICON_REMOVE, N_("Remove selected history entry"), tab_completion_history_remove_action_cb,
	 nullptr, ActionStateType::NONE, FALSE, nullptr, 0, nullptr, true},
	{nullptr, nullptr, nullptr, nullptr, nullptr, ActionStateType::NONE, FALSE, nullptr, 0, nullptr}
};

const ActionDef *get_history_actions()
{
	return history_actions;
}

static gboolean tab_completion_history_key_pressed(GtkEventControllerKey *controller, guint keyval, guint,
                                                   GdkModifierType state, gpointer)
{
	return activate_context_shortcut(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller)),
	                                 history_actions, keyval, state);
}

static void tab_completion_history_map_cb(GtkWidget *list, gpointer)
{
	g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, +[](gpointer data) -> gboolean
		{
		return tab_completion_history_focus_cb(GTK_WIDGET(data));
		}, g_object_ref(list), g_object_unref);
}

static void tab_completion_history_rebuild(TabCompData *td)
{
	GtkWidget *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_focusable(list, TRUE);
	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scrolled), 400);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scrolled), TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), list);
	if (tab_completion_is_path_history(td))
		{
		g_object_set_data(G_OBJECT(list), "history-data", td);
		register_widget_context_shortcuts(list, "history", history_actions, list);
		auto *keys = gtk_event_controller_key_new();
		gtk_event_controller_set_name(keys, "history-shortcuts");
		gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
		g_signal_connect(keys, "key-pressed", G_CALLBACK(tab_completion_history_key_pressed), nullptr);
		gtk_widget_add_controller(list, keys);
		}

	gint count = 0;
	const HistoryList *history = history_list_find_by_key(td->history_key);
	if (history)
		{
		for (const std::string &item : *history)
			{
			GtkWidget *button = gtk_button_new_with_label(item.c_str());
			gtk_widget_set_halign(gtk_button_get_child(GTK_BUTTON(button)), GTK_ALIGN_START);
			gtk_widget_set_halign(button, GTK_ALIGN_FILL);
			gtk_widget_add_css_class(button, "flat");
			g_object_set_data_full(G_OBJECT(button), "history-text", g_strdup(item.c_str()), g_free);
			g_signal_connect(button, "clicked", G_CALLBACK(tab_completion_history_item_cb), td);
			if (tab_completion_is_path_history(td))
				{
				auto *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
				gtk_widget_set_hexpand(button, TRUE);
				gtk_widget_set_sensitive(button, FALSE);
				gtk_widget_set_tooltip_text(button, _("Checking availability…"));
				gtk_box_append(GTK_BOX(row), button);
				auto *remove = gtk_button_new();
				gtk_button_set_child(GTK_BUTTON(remove), ui_image_new_from_icon_name(GQ_ICON_REMOVE));
				gtk_widget_add_css_class(remove, "flat");
				gtk_widget_set_tooltip_text(remove, _("Remove from history"));
				gtk_accessible_update_property(GTK_ACCESSIBLE(remove), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Remove from history"), -1);
				g_signal_connect(remove, "clicked", G_CALLBACK(tab_completion_history_remove_cb), td);
				gtk_box_append(GTK_BOX(row), remove);
				g_object_set_data(G_OBJECT(row), "history-index", GINT_TO_POINTER(count));
				gtk_box_append(GTK_BOX(list), row);
				tab_completion_history_check(row);
				}
			else
				gtk_box_append(GTK_BOX(list), button);
			count++;
			}
		}

	GtkWidget *popover = gtk_popover_new();
	gtk_popover_set_child(GTK_POPOVER(popover), scrolled);
	g_signal_connect(list, "map", G_CALLBACK(tab_completion_history_map_cb), nullptr);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(td->history_button), popover);
	gtk_widget_set_sensitive(td->history_button, count > 0);
}

void tab_completion_show_history(GtkWidget *entry)
{
	if (!entry) return;

	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td || !td->history_button ||
	    !gtk_widget_is_sensitive(td->history_button) ||
	    !gtk_widget_get_mapped(td->history_button)) return;

	gtk_menu_button_popup(GTK_MENU_BUTTON(td->history_button));
}

static void tab_completion_read_dir(TabCompData *td, const gchar *path)
{
	g_clear_pointer(&td->dir_path, g_free);
	g_clear_list(&td->file_list, g_free);

	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(GDir) dir = g_dir_open(pathl, 0, nullptr);
	if (!dir)
		{
		/* dir not found */
		return;
		}

	GList *list = nullptr;
	const gchar *name;
	while ((name = g_dir_read_name(dir)) != nullptr)
		{
		if (name[0] == '.' && !options->file_filter.show_hidden_files) continue;

		g_autofree gchar *abspath = g_build_filename(pathl, name, NULL);

		if (g_file_test(abspath, G_FILE_TEST_IS_DIR))
			{
			g_autofree gchar *dname = g_strconcat(name, G_DIR_SEPARATOR_S, NULL);
			list = g_list_prepend(list, path_to_utf8(dname));
			}
		else if (!td->directory_only)
			{
			list = g_list_prepend(list, path_to_utf8(name));
			}
		}

	td->dir_path = g_strdup(path);
	td->file_list = list;
}

static void tab_completion_destroy(gpointer data)
{
	auto td = static_cast<TabCompData *>(data);

	g_free(td->dir_path);
	g_list_free_full(td->file_list, g_free);

	g_free(td->history_key);

	g_free(td->fd_title);
	g_free(td->fd_filter);
	g_free(td->fd_filter_desc);
	g_free(td->fd_shortcuts);

	g_free(td);
}

static gchar *tab_completion_get_text(TabCompData *td)
{
	gchar *text;

	text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(td->entry)));

	if (text[0] == '~')
		{
		g_autofree gchar *t = text;
		text = expand_tilde(text);
		}

	return text;
}

static gboolean tab_completion_emit_enter_signal(TabCompData *td)
{
	if (!td->enter_func) return FALSE;

	g_autofree gchar *text = tab_completion_get_text(td);
	td->enter_func(text);

	return TRUE;
}

static void tab_completion_emit_tab_signal(TabCompData *td)
{
	if (!td->tab_func) return;

	g_autofree gchar *text = tab_completion_get_text(td);
	td->tab_func(text);
}

static void tab_completion_iter_menu_items(GtkWidget *widget, TabCompPrefix &tp)
{
	if (!gtk_widget_get_visible(widget)) return;

	GtkWidget *child = gtk_widget_get_first_child(widget);
	if (!GTK_IS_LABEL(child)) return;

	const gchar *text = gtk_label_get_text(GTK_LABEL(child));

	if (!tp.match(text))
		{
		/* Hide menu items not matching */
		gtk_widget_set_visible(widget, FALSE);
		}
	else
		{
		/* Count how many choices are left in the menu */
		tp.choices++;
		}
}

static GtkWidget *tab_completion_popup_move_selection(GtkWidget *popover, gboolean forward)
{
	auto *menu = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(popover), "tab-completion-menu"));
	auto *selected = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(popover), "tab-completion-selected"));
	GtkWidget *item = selected;

	do
		{
		item = item ? (forward ? gtk_widget_get_next_sibling(item) : gtk_widget_get_prev_sibling(item))
		            : (forward ? gtk_widget_get_first_child(menu) : gtk_widget_get_last_child(menu));
		}
	while (item && !gtk_widget_get_visible(item));

	if (!item)
		{
		item = forward ? gtk_widget_get_first_child(menu) : gtk_widget_get_last_child(menu);
		while (item && !gtk_widget_get_visible(item))
			item = forward ? gtk_widget_get_next_sibling(item) : gtk_widget_get_prev_sibling(item);
		}

	if (item)
		{
		if (selected)
			{
			gtk_widget_unset_state_flags(selected, GTK_STATE_FLAG_SELECTED);
			gtk_widget_remove_css_class(selected, "tab-completion-selected");
			}
		g_object_set_data(G_OBJECT(popover), "tab-completion-selected", item);
		gtk_widget_set_state_flags(item, GTK_STATE_FLAG_SELECTED, FALSE);
		gtk_widget_add_css_class(item, "tab-completion-selected");
		}

	return item;
}

static void tab_completion_popup_closed_cb(GtkPopover *popover, gpointer data)
{
	auto *entry = static_cast<GtkWidget *>(data);
	if (g_object_get_data(G_OBJECT(entry), "tab-completion-popover") == popover)
		g_object_set_data(G_OBJECT(entry), "tab-completion-popover", nullptr);
}

static gboolean tab_completion_popup_focus_cb(gpointer data)
{
	auto *popover = static_cast<GtkWidget *>(data);
	if (!gtk_widget_get_mapped(popover)) return G_SOURCE_REMOVE;

	GtkWidget *item = tab_completion_popup_move_selection(popover, TRUE);
	if (item) gtk_widget_grab_focus(item);

	return G_SOURCE_REMOVE;
}

static void tab_completion_popup_map_cb(GtkWidget *popover, gpointer)
{
	g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, tab_completion_popup_focus_cb,
	                g_object_ref(popover), g_object_unref);
}

static gboolean tab_completion_popup_key_press(GtkEventControllerKey *controller, guint keyval, guint, GdkModifierType, gpointer data)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	const bool is_supported_key = keyval >= 0x20 && keyval <= 0xFF;

	if (keyval == GDK_KEY_Down || keyval == GDK_KEY_KP_Down)
		{
		GtkWidget *item = tab_completion_popup_move_selection(widget, TRUE);
		if (item) gtk_widget_grab_focus(item);
		return TRUE;
		}

	if (keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up)
		{
		GtkWidget *item = tab_completion_popup_move_selection(widget, FALSE);
		if (item) gtk_widget_grab_focus(item);
		return TRUE;
		}

	if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)
		{
		auto *selected = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(widget), "tab-completion-selected"));
		if (selected) gtk_widget_activate(selected);
		return selected != nullptr;
		}

	if (keyval == GDK_KEY_Escape)
		{
		gtk_popover_popdown(GTK_POPOVER(widget));
		return TRUE;
		}

	if (keyval != GDK_KEY_Tab &&
	    keyval != GDK_KEY_BackSpace &&
	    !is_supported_key)
		return FALSE;

	if (keyval == GDK_KEY_Tab)
		{
		auto *td = static_cast<TabCompData *>(data);
		gtk_popover_popdown(GTK_POPOVER(widget));
		if (tab_completion_do(td))
			{
			tab_completion_emit_tab_signal(td);
			}
		return TRUE;
		}

	if (is_supported_key)
		{
		auto *td = static_cast<TabCompData *>(data);
		gchar buf[2];
		gint p = -1;

		buf[0] = keyval;
		buf[1] = '\0';
		gtk_editable_insert_text(GTK_EDITABLE(td->entry), buf, 1, &p);
		gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);

		/* Reduce the number of entries in the menu */
		const char *entry_text = gtk_editable_get_text(GTK_EDITABLE(td->entry));
		const gchar *prefix = filename_from_path(entry_text);
		TabCompPrefix tp{ prefix, strlen(prefix), 0 };

		auto *menu = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(widget), "tab-completion-menu"));
		for (GtkWidget *child = gtk_widget_get_first_child(menu);
		     child;
		     child = gtk_widget_get_next_sibling(child))
			{
			tab_completion_iter_menu_items(child, tp);
			}
		g_object_set_data(G_OBJECT(widget), "tab-completion-selected", nullptr);

		if (tp.choices > 1) return TRUE; /* multiple choices */
		if (tp.choices > 0) tab_completion_do(td); /* one choice */
		}

	/* close the menu */
	gtk_popover_popdown(GTK_POPOVER(widget));

	return TRUE;
}

static void tab_completion_popup_cb(GtkWidget *widget, gpointer data)
{
	TabCompData *td = tab_completion_get_from_entry(widget);
	if (!td) return;

	auto *name = static_cast<gchar *>(data);
	g_autofree gchar *buf = g_build_filename(td->dir_path, name, NULL);
	entry_set_text(GTK_ENTRY(td->entry), buf);
	gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);

	tab_completion_emit_tab_signal(td);
}

static void tab_completion_popup_list(TabCompData *td, GList *list)
{
	GList *work;
	gint count = 0;

	if (!list) return;

#if 0
	/*
	 * well, the menu would be too long anyway...
	 * (listing /dev causes gtk+ window allocation errors, -> too big a window)
	 * this is why menu popups are disabled, this really should be a popup scrollable listview.
	 */
	if (g_list_length(list) > 200) return;
#endif

	GtkWidget *popover = gtk_popover_new();
	gtk_popover_set_autohide(GTK_POPOVER(popover), TRUE);
	GtkWidget *menu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_widget_set_size_request(scrolled, 400, -1);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scrolled), 400);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scrolled), TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), menu);
	g_object_set_data(G_OBJECT(menu), "gq-popover", popover);
	g_object_set_data(G_OBJECT(popover), "tab-completion-menu", menu);
	gtk_popover_set_child(GTK_POPOVER(popover), scrolled);

	work = list;
	while (work && count < TAB_COMP_POPUP_MAX)
		{
		auto name = static_cast<gchar *>(work->data);
		GtkWidget *item;

		item = popover_item_add_simple(menu, name, G_CALLBACK(tab_completion_popup_cb), name);
		g_object_set_data(G_OBJECT(item), "tab_completion_data", td);

		work = work->next;
		count++;
		}

	GtkEventController *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
	g_signal_connect(controller, "key-pressed", G_CALLBACK(tab_completion_popup_key_press), td);
	gtk_widget_add_controller(popover, controller);

	g_object_set_data(G_OBJECT(td->entry), "tab-completion-popover", popover);
	g_signal_connect(popover, "closed", G_CALLBACK(tab_completion_popup_closed_cb), td->entry);
	g_signal_connect(popover, "map", G_CALLBACK(tab_completion_popup_map_cb), nullptr);
	popover_set_parent(popover, td->entry);
	popover_popup(popover);
}

static gboolean tab_completion_do(TabCompData *td)
{
	const char *entry_text = gtk_editable_get_text(GTK_EDITABLE(td->entry));
	const gchar *entry_file;
	gchar *ptr;
	gboolean home_exp = FALSE;

	if (entry_text[0] == '\0')
		{
		g_autofree gchar *entry_dir = g_strdup(G_DIR_SEPARATOR_S); /** @FIXME root directory win32 */
		entry_set_text(GTK_ENTRY(td->entry), entry_dir);
		gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);
		return FALSE;
		}

	g_autofree gchar *entry_dir = nullptr;

	/* home dir expansion */
	if (entry_text[0] == '~')
		{
		entry_dir = expand_tilde(entry_text);
		home_exp = TRUE;
		}
	else
		{
		entry_dir = g_strdup(entry_text);
		}

	if (isfile(entry_dir))
		{
		if (home_exp)
			{
			entry_set_text(GTK_ENTRY(td->entry), entry_dir);
			gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);
			}
		return home_exp;
		}

	entry_file = filename_from_path(entry_text);

	if (isdir(entry_dir) && strcmp(entry_file, ".") != 0 && strcmp(entry_file, "..") != 0)
		{
		ptr = entry_dir + strlen(entry_dir) - 1;
		if (ptr[0] != G_DIR_SEPARATOR)
			{
			g_autofree gchar *tmp = entry_dir;
			entry_dir = g_strconcat(entry_dir, G_DIR_SEPARATOR_S, NULL);
			entry_set_text(GTK_ENTRY(td->entry), entry_dir);
			gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);
			}

		tab_completion_read_dir(td, entry_dir);
		td->file_list = g_list_sort(td->file_list, reinterpret_cast<GCompareFunc>(CASE_SORT));
		if (td->file_list && !td->file_list->next)
			{
			const auto *file = static_cast<const gchar *>(td->file_list->data);
			g_autofree gchar *buf = g_build_filename(entry_dir, file, NULL);
			if (isdir(buf))
				{
				g_autofree gchar *tmp = buf;
				buf = g_strconcat(buf, G_DIR_SEPARATOR_S, NULL);
				}
			entry_set_text(GTK_ENTRY(td->entry), buf);
			gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);
			}
		else
			{
			tab_completion_popup_list(td, td->file_list);
			}

		return home_exp;
		}

	ptr = const_cast<gchar *>(filename_from_path(entry_dir));
	if (ptr > entry_dir) ptr--;
	ptr[0] = '\0';

	if (entry_dir[0] == '\0')
		{
		g_free(entry_dir);
		entry_dir = g_strdup(G_DIR_SEPARATOR_S); /** @FIXME win32 */
		}

	if (isdir(entry_dir))
		{
		GList *list;
		g_autoptr(GList) poss = nullptr;
		size_t l = strlen(entry_file);

		if (!td->dir_path || !td->file_list || strcmp(td->dir_path, entry_dir) != 0)
			{
			tab_completion_read_dir(td, entry_dir);
			}

		list = td->file_list;
		while (list)
			{
			auto file = static_cast<gchar *>(list->data);
			if (strncmp(entry_file, file, l) == 0)
				{
				poss = g_list_prepend(poss, file);
				}
			list = list->next;
			}

		if (poss)
			{
			if (!poss->next)
				{
				auto file = static_cast<gchar *>(poss->data);

				g_autofree gchar *buf = g_build_filename(entry_dir, file, NULL);
				entry_set_text(GTK_ENTRY(td->entry), buf);
				gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);
				return TRUE;
				}

			static const auto prefix_not_match = [](gconstpointer data, gconstpointer user_data)
			{
				const auto *tp = static_cast<const TabCompPrefix *>(user_data);
				return (!tp->match(static_cast<const gchar *>(data))) ? 0 : 1;
			};
			TabCompPrefix tp{ static_cast<gchar *>(poss->data), l, 0 };

			while (!g_list_find_custom(poss->next, &tp, prefix_not_match))
				{
				tp.prefix_len++;
				}

			l = tp.prefix_len - 1;
			if (l > 0)
				{
				g_autofree gchar *file = g_strdup(tp.prefix); // @FIXME: Use g_strndup?
				file[l] = '\0';
				g_autofree gchar *buf = g_build_filename(entry_dir, file, NULL);
				entry_set_text(GTK_ENTRY(td->entry), buf);
				gtk_editable_set_position(GTK_EDITABLE(td->entry), -1);

				poss = g_list_sort(poss, reinterpret_cast<GCompareFunc>(CASE_SORT));
				tab_completion_popup_list(td, poss);

				return TRUE;
				}
			}
		}

	return FALSE;
}

static gboolean tab_completion_key_pressed(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	auto td = static_cast<TabCompData *>(data);
	gboolean stop_signal = FALSE;
	auto *popover = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(td->entry), "tab-completion-popover"));

	if (popover && (keyval == GDK_KEY_Down || keyval == GDK_KEY_KP_Down))
		{
		tab_completion_popup_move_selection(popover, TRUE);
		return TRUE;
		}

	if (popover && (keyval == GDK_KEY_Up || keyval == GDK_KEY_KP_Up))
		{
		tab_completion_popup_move_selection(popover, FALSE);
		return TRUE;
		}

	if (popover && (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter))
		{
		auto *selected = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(popover), "tab-completion-selected"));
		if (selected) gtk_widget_activate(selected);
		return selected != nullptr;
		}

	if (popover && keyval == GDK_KEY_Escape)
		{
		gtk_popover_popdown(GTK_POPOVER(popover));
		return TRUE;
		}

	switch (keyval)
		{
		case GDK_KEY_Tab:
			if (!(state & GDK_CONTROL_MASK))
				{
				if (tab_completion_do(td))
					{
					tab_completion_emit_tab_signal(td);
					}
				stop_signal = TRUE;
				}
			break;
		case GDK_KEY_Return: case GDK_KEY_KP_Enter:
			if (td->fd_button &&
			    (state & GDK_CONTROL_MASK))
				{
				tab_completion_select_show(td);
				stop_signal = TRUE;
				}
			else if (tab_completion_emit_enter_signal(td))
				{
				stop_signal = TRUE;
				}
			break;
		default:
			break;
		}

	return (stop_signal);
}

static void tab_completion_button_pressed(GtkWidget *, gpointer data)
{
	auto entry = static_cast<GtkWidget *>(data);

	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td) return;

	if (!gtk_widget_has_focus(entry))
		{
		gtk_widget_grab_focus(entry);
		}

	if (tab_completion_do(td))
		{
		tab_completion_emit_tab_signal(td);
		}
}

static GtkWidget *tab_completion_create_complete_button(GtkWidget *entry)
{
	GtkWidget *button;

	button = ui_button_new_from_icon_name(GQ_ICON_GO_LAST);
	gtk_widget_set_can_focus(button, FALSE);
	g_signal_connect(G_OBJECT(button), "clicked",
			 G_CALLBACK(tab_completion_button_pressed), entry);

	return button;
}

static TabCompData *tab_completion_set_to_entry(GtkWidget *entry)
{
	if (!entry)
		{
		log_printf("Tab completion error: entry != NULL\n"); // NOTRANSLATE: Diagnostic message.
		return nullptr;
		}

	auto *td = g_new0(TabCompData, 1);
	td->entry = entry;

	g_object_set_data_full(G_OBJECT(entry), "tab_completion_data", td, tab_completion_destroy);

	GtkEventController *controller = gtk_event_controller_key_new();
	/* Handle Tab before GtkEntry's focus-navigation controller consumes it. */
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
	g_signal_connect(controller, "key-pressed", G_CALLBACK(tab_completion_key_pressed), td);
	gtk_widget_add_controller(entry, controller);
	return td;
}

/*
 *----------------------------------------------------------------------------
 * public interface
 *----------------------------------------------------------------------------
 */

GtkWidget *tab_completion_new_with_history(GtkWidget *parent_box, const gchar *text,
                                           const gchar *history_key, gint max_levels)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	GtkWidget *entry = gtk_entry_new();
	gtk_widget_set_hexpand(entry, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(entry, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box), entry);

	TabCompData *td = tab_completion_set_to_entry(entry);
	td->has_history = TRUE;
	td->history_key = g_strdup(history_key);
	td->history_levels = max_levels;
	td->history_button = gtk_menu_button_new();
	ui_menu_button_set_icon_name(GTK_MENU_BUTTON(td->history_button), GQ_ICON_PAN_DOWN);
	gtk_widget_set_tooltip_text(td->history_button, _("Show history"));
	gtk_widget_set_focusable(td->history_button, FALSE);
	gtk_box_append(GTK_BOX(box), td->history_button);
	g_signal_connect(td->history_button, "notify::active", G_CALLBACK(tab_completion_history_refresh), td);
	tab_completion_history_rebuild(td);

	GtkWidget *button = tab_completion_create_complete_button(entry);
	gtk_box_append(GTK_BOX(box), button);

	const HistoryList *history_list = history_list_find_by_key(history_key);
	if (text)
		{
		entry_set_text(GTK_ENTRY(entry), text);
		}
	else if (history_list && !history_list->empty())
		{
		entry_set_text(GTK_ENTRY(entry), history_list->front().c_str());
		}

	if (parent_box)
		{
		gtk_widget_set_hexpand(box, gtk_orientable_get_orientation(GTK_ORIENTABLE(parent_box)) == GTK_ORIENTATION_HORIZONTAL);
		gtk_widget_set_vexpand(box, gtk_orientable_get_orientation(GTK_ORIENTABLE(parent_box)) == GTK_ORIENTATION_VERTICAL);
		gtk_box_append(GTK_BOX(parent_box), box);
		}

	return entry;
}

void tab_completion_append_to_history(GtkWidget *entry, const gchar *path)
{
	if (!path) return;

	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td || !td->has_history) return;

	history_list_add_to_key(td->history_key, path, td->history_levels);
	tab_completion_history_rebuild(td);

	gint n = 0;
	const HistoryList *history_list = history_list_find_by_key(td->history_key);
	if (history_list)
		{
		n = history_list->size();
		}

	if (td->tab_append_func) td->tab_append_func(path, n);
}

GtkWidget *tab_completion_new(GtkWidget *parent_box, const gchar *text)
{
	GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);

	GtkWidget *entry = gtk_entry_new();
	if (text) entry_set_text(GTK_ENTRY(entry), text);
	gtk_widget_set_hexpand(entry, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(entry, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(hbox), entry);

	GtkWidget *button = tab_completion_create_complete_button(entry);
	gtk_box_append(GTK_BOX(hbox), button);

	tab_completion_set_to_entry(entry);

	if (parent_box)
		{
		gtk_widget_set_hexpand(hbox, gtk_orientable_get_orientation(GTK_ORIENTABLE(parent_box)) == GTK_ORIENTATION_HORIZONTAL);
		gtk_widget_set_vexpand(hbox, gtk_orientable_get_orientation(GTK_ORIENTABLE(parent_box)) == GTK_ORIENTATION_VERTICAL);
		gtk_box_append(GTK_BOX(parent_box), hbox);
		}


	return entry;
}

gboolean tab_completion_complete(GtkWidget *entry, gboolean directory_only)
{
	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td)
		{
		td = tab_completion_set_to_entry(entry);
		}

	td->directory_only = directory_only;
	return tab_completion_do(td);
}

void tab_completion_set_enter_func(GtkWidget *entry, const TabCompEnterFunc &enter_func)
{
	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td) return;

	td->enter_func = enter_func;
}

void tab_completion_set_tab_func(GtkWidget *entry, const TabCompTabFunc &tab_func)
{
	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td) return;

	td->tab_func = tab_func;
}

/* Add a callback function called when a new entry is appended to the list */
void tab_completion_set_tab_append_func(GtkWidget *entry, const TabCompTabAppendFunc &tab_append_func)
{
	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td) return;

	td->tab_append_func = tab_append_func;
}

void tab_completion_set_history_func(GtkWidget *entry, const TabCompEnterFunc &history_func)
{
	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td) return;

	td->history_func = history_func;
}

void tab_completion_set_directory_only(GtkWidget *entry, gboolean directory_only)
{
	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td || td->directory_only == directory_only) return;

	td->directory_only = directory_only;
	g_clear_pointer(&td->dir_path, g_free);
	g_clear_list(&td->file_list, g_free);
}

static void tab_completion_response_cb(GFile *file, gpointer data)
{
	auto td = static_cast<TabCompData *>(data);

	if (file)
		{
		g_autofree gchar *filename = g_file_get_path(file);
		entry_set_text(GTK_ENTRY(td->entry), filename);
		}

	tab_completion_emit_enter_signal(td);
}

static void tab_completion_select_show(TabCompData *td)
{
	FileDialogData fdd{};

	fdd.action = td->fd_folders_only ? FileDialogAction::SELECT_FOLDER : FileDialogAction::OPEN;
	fdd.accept_text = _("Open");
	fdd.callback = tab_completion_response_cb;
	fdd.data = td;
	fdd.filename = gtk_editable_get_text(GTK_EDITABLE(td->entry));
	fdd.filter = td->fd_filter;
	fdd.filter_description = td->fd_filter_desc;
	fdd.history_key = td->history_key;
	fdd.title = td->fd_title;

	if (!fdd.filename || fdd.filename[0] == '\0')
		{
		fdd.filename = td->fd_shortcuts;
		}

	file_dialog_show(fdd);
}

static void tab_completion_select_pressed(GtkWidget *, gpointer data)
{
	auto td = static_cast<TabCompData *>(data);

	tab_completion_select_show(td);
}

void tab_completion_add_select_button(GtkWidget *entry, const gchar *title, gboolean folders_only,
                                      const gchar *filter, const gchar *filter_desc, const gchar *shortcuts)
{
	GtkWidget *parent;
	GtkWidget *hbox;

	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td || td->fd_button) return;

	td->fd_title = g_strdup(title);
	td->fd_folders_only = folders_only;
	td->fd_filter = g_strdup(filter);
	td->fd_filter_desc = g_strdup(filter_desc);
	td->fd_shortcuts = g_strdup(shortcuts);

	parent = td->entry;

	hbox = gtk_widget_get_parent(parent);
	if (!GTK_IS_BOX(hbox)) return;

	td->fd_button = gtk_button_new_with_label("…");
	g_signal_connect(G_OBJECT(td->fd_button), "clicked",
			 G_CALLBACK(tab_completion_select_pressed), td);

	gtk_box_append(GTK_BOX(hbox), td->fd_button);

}

GtkWidget *tab_completion_get_box(GtkWidget *entry)
{
	TabCompData *td = tab_completion_get_from_entry(entry);
	if (!td) return nullptr;

	return gtk_widget_get_parent(td->entry);
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
