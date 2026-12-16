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

#include "bar-keywords.h"

#include <algorithm>
#include <cstdio>

#include <gdk/gdk.h>
#include <gio/gio.h>
#include <glib-object.h>

#include "bar.h"
#include "dnd.h"
#include "filedata.h"
#include "intl.h"
#include "layout.h"
#include "main-defines.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "rcfile.h"
#include "ui-fileops.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-utildlg.h"

namespace
{

KeywordList keyword_store;
gboolean keyword_store_loaded = FALSE;

void bar_pane_keywords_changed(GtkTextBuffer *buffer, gpointer data);

void autocomplete_keywords_list_load(const gchar *path);
gboolean autocomplete_keywords_list_save(const gchar *path);
gboolean autocomplete_activate_cb(GtkWidget *widget, gpointer data);

/*
 *-------------------------------------------------------------------
 * keyword / comment utils
 *-------------------------------------------------------------------
 */

GList *keyword_list_pull_selected(GtkWidget *text_widget)
{
	g_autofree gchar *text = text_widget_text_pull_selected(text_widget);

	return string_to_keywords_list(text);
}

/* the "changed" signal should be blocked before calling this */
void keyword_list_push(GtkWidget *textview, GList *list)
{
	GtkTextBuffer *buffer;
	GtkTextIter start;
	GtkTextIter end;

	buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(textview));
	gtk_text_buffer_get_bounds(buffer, &start, &end);
	gtk_text_buffer_delete(buffer, &start, &end);

	while (list)
		{
		auto word = static_cast<const gchar *>(list->data);
		GtkTextIter iter;

		gtk_text_buffer_get_end_iter(buffer, &iter);
		if (word) gtk_text_buffer_insert(buffer, &iter, word, -1);
		gtk_text_buffer_get_end_iter(buffer, &iter);
		gtk_text_buffer_insert(buffer, &iter, "\n", -1);

		list = list->next;
		}
}

bool keywords_compare(const std::string &keyword_a, const std::string &keyword_b)
{
	return g_utf8_collate(keyword_a.c_str(), keyword_b.c_str()) < 0;
}

/*
 *-------------------------------------------------------------------
 * info bar
 *-------------------------------------------------------------------
 */


enum {
	FILTER_KEYWORD_COLUMN_TOGGLE = 0,
	FILTER_KEYWORD_COLUMN_MARK,
	FILTER_KEYWORD_COLUMN_NAME,
	FILTER_KEYWORD_COLUMN_IS_KEYWORD,
	FILTER_KEYWORD_COLUMN_COUNT
};

GType filter_keyword_column_types[] = {G_TYPE_BOOLEAN, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_BOOLEAN};

struct PaneKeywordsData
{
	PaneData pane;

	GtkWidget *keyword_view;
	GtkWidget *keyword_treeview;

	GtkTreePath *click_tpath;

	gboolean expand_checked;
	gboolean collapse_unchecked;
	gboolean hide_unchecked;

	guint idle_id; /* event source id */
	gchar *key;
	gint height;

	GList *expanded_rows;

	GtkWidget *autocomplete;
	GtkWidget *autocomplete_popover;
	GtkWidget *autocomplete_list;
	GtkWidget *autocomplete_scroller;
	gboolean autocomplete_changing;
};

struct ConfDialogData
{
	PaneKeywordsData *pkd;
	GtkTreePath *click_tpath;

	/* dialog parts */
	GenericDialog *gd;
	GtkWidget *edit_widget;
	gboolean is_keyword;

	gboolean edit_existing;
};


void bar_pane_keywords_write(PaneKeywordsData *pkd)
{
	GList *list;

	if (!pkd->pane.fd) return;

	list = keyword_list_pull(pkd->keyword_view);

	metadata_write_list(pkd->pane.fd, KEYWORD_KEY, list);

	g_list_free_full(list, g_free);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
gboolean bar_keyword_tree_expand_if_set_cb(GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	gboolean set;

	gtk_tree_model_get(model, iter, FILTER_KEYWORD_COLUMN_TOGGLE, &set, -1);

	if (set && !gtk_tree_view_row_expanded(GTK_TREE_VIEW(pkd->keyword_treeview), path))
		{
		gtk_tree_view_expand_to_path(GTK_TREE_VIEW(pkd->keyword_treeview), path);
		}
	return FALSE;
}

gboolean bar_keyword_tree_collapse_if_unset_cb(GtkTreeModel *model, GtkTreePath *path, GtkTreeIter *iter, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	gboolean set;

	gtk_tree_model_get(model, iter, FILTER_KEYWORD_COLUMN_TOGGLE, &set, -1);

	if (!set && gtk_tree_view_row_expanded(GTK_TREE_VIEW(pkd->keyword_treeview), path))
		{
		gtk_tree_view_collapse_row(GTK_TREE_VIEW(pkd->keyword_treeview), path);
		}
	return FALSE;
}

void bar_keyword_tree_sync(PaneKeywordsData *pkd)
{
	GtkTreeModel *model;

	GtkTreeModel *keyword_tree;
	GList *keywords;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

	keywords = keyword_list_pull(pkd->keyword_view);
	keyword_show_set_in(GTK_TREE_STORE(keyword_tree), model, keywords);
	if (pkd->hide_unchecked) keyword_hide_unset_in(GTK_TREE_STORE(keyword_tree), model, keywords);
	g_list_free_full(keywords, g_free);

	gtk_tree_model_filter_refilter(GTK_TREE_MODEL_FILTER(model));

	if (pkd->expand_checked) gtk_tree_model_foreach(model, bar_keyword_tree_expand_if_set_cb, pkd);
	if (pkd->collapse_unchecked) gtk_tree_model_foreach(model, bar_keyword_tree_collapse_if_unset_cb, pkd);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void bar_pane_keywords_update(PaneKeywordsData *pkd)
{
	GList *keywords = nullptr;
	GList *orig_keywords = nullptr;
	GList *work1;
	GList *work2;
	GtkTextBuffer *keyword_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(pkd->keyword_view));

	keywords = metadata_read_list(pkd->pane.fd, KEYWORD_KEY, METADATA_PLAIN);
	orig_keywords = keyword_list_pull(pkd->keyword_view);

	/* compare the lists */
	work1 = keywords;
	work2 = orig_keywords;

	while (work1 && work2)
		{
		if (strcmp(static_cast<const gchar *>(work1->data), static_cast<const gchar *>(work2->data)) != 0) break;
		work1 = work1->next;
		work2 = work2->next;
		}

	if (work1 || work2) /* lists differs */
		{
		g_signal_handlers_block_by_func(keyword_buffer, (gpointer)bar_pane_keywords_changed, pkd);
		keyword_list_push(pkd->keyword_view, keywords);
		bar_keyword_tree_sync(pkd);
		g_signal_handlers_unblock_by_func(keyword_buffer, (gpointer)bar_pane_keywords_changed, pkd);
		}
	g_list_free_full(keywords, g_free);
	g_list_free_full(orig_keywords, g_free);
}

void bar_pane_keywords_update(GtkWidget *pane)
{
	auto *pkd = static_cast<PaneKeywordsData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	if (!pkd) return;

	bar_pane_keywords_update(pkd);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_keyword_tree_get_expanded_cb(GtkTreeView *keyword_treeview, GtkTreePath *path,  gpointer data)
{
	auto expanded = static_cast<GList **>(data);
	GtkTreeModel *model;
	GtkTreeIter iter;
	gchar *path_string;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(keyword_treeview));
	gtk_tree_model_get_iter(model, &iter, path);

	path_string = gtk_tree_model_get_string_from_iter(model, &iter);

	*expanded = g_list_append(*expanded, path_string);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void bar_pane_keywords_set_height(GtkWidget *pane)
{
	auto *pkd = static_cast<PaneKeywordsData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	if (!pkd) return;

	gint w;
	gtk_widget_get_size_request(pane, &w, &pkd->height);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_pane_keywords_write_config(GtkWidget *pane, RcString &rc)
{
	auto *pkd = static_cast<PaneKeywordsData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	if (!pkd) return;

	WRITE_NL(); WRITE_STRING("<pane_keywords ");
	bar_pane_common_write_config(pkd->pane, rc);
	WRITE_CHAR(*pkd, key);
	WRITE_INT(*pkd, height);
	WRITE_STRING(">");
	rc.indent++;

	GList *path_expanded = nullptr;
	gtk_tree_view_map_expanded_rows(GTK_TREE_VIEW(pkd->keyword_treeview),
								(bar_keyword_tree_get_expanded_cb), &path_expanded);

	for (GList *work = g_list_first(path_expanded); work; work = work->next)
		{
		WRITE_NL(); WRITE_STRING("<expanded ");
		WRITE_CHAR_FULL("path", static_cast<gchar *>(work->data));
		WRITE_STRING("/>");
		}
	g_list_free_full(path_expanded, g_free);

	rc.indent--;
	WRITE_NL();
	WRITE_STRING("</pane_keywords>");
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void bar_pane_keywords_update_from_config(GtkWidget *pane, const gchar **attribute_names, const gchar **attribute_values)
{
	auto pkd = static_cast<PaneKeywordsData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	if (!pkd) return;

	g_autofree gchar *title = nullptr;

	while (*attribute_names)
		{
		const gchar *option = *attribute_names++;
		const gchar *value = *attribute_values++;

		if (bar_pane_common_update_from_config(pkd->pane, option, value, &title)) continue;
		if (READ_CHAR(*pkd, key)) continue;

		config_file_error((std::string("Unknown attribute: ") + option + " = " + value).c_str()); // NOTRANSLATE: Diagnostic message.
		}

	if (title)
		{
		bar_pane_set_title(pkd->pane, title);
		}
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_pane_keywords_entry_add_from_config(GtkWidget *pane, const gchar **attribute_names, const gchar **attribute_values)
{
	auto *pkd = static_cast<PaneKeywordsData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	if (!pkd) return;

	while (*attribute_names)
		{
		const gchar *option = *attribute_names++;
		const gchar *value = *attribute_values++;
		gchar *path = nullptr;

		if (READ_CHAR_FULL("path", path))
			{
			g_autoptr(GtkTreePath) tree_path = gtk_tree_path_new_from_string(path);
			gtk_tree_view_expand_to_path(GTK_TREE_VIEW(pkd->keyword_treeview), tree_path);
			pkd->expanded_rows = g_list_append(pkd->expanded_rows, path);
			continue;
			}

		config_file_error((std::string("Unknown attribute: ") + option + " = " + value).c_str()); // NOTRANSLATE: Diagnostic message.
		}
}

void bar_pane_keywords_keyword_toggle(GtkCellRendererToggle *, const gchar *path, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;
	GtkTreeIter iter;
	gboolean active;
	GList *list;
	GtkTreeIter child_iter;
	GtkTreeModel *keyword_tree;

	GtkTextBuffer *keyword_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(pkd->keyword_view));

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));

	g_autoptr(GtkTreePath) tpath = gtk_tree_path_new_from_string(path);
	gtk_tree_model_get_iter(model, &iter, tpath);

	gtk_tree_model_get(model, &iter, FILTER_KEYWORD_COLUMN_TOGGLE, &active, -1);
	active = (!active);


	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));
	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &child_iter, &iter);

	list = keyword_list_pull(pkd->keyword_view);
	if (active)
		keyword_tree_set(keyword_tree, &child_iter, &list);
	else
		keyword_tree_reset(keyword_tree, &child_iter, &list);

	g_signal_handlers_block_by_func(keyword_buffer, (gpointer)bar_pane_keywords_changed, pkd);
	keyword_list_push(pkd->keyword_view, list);
	g_list_free_full(list, g_free);
	g_signal_handlers_unblock_by_func(keyword_buffer, (gpointer)bar_pane_keywords_changed, pkd);

	/* call this just once in the end */
	bar_pane_keywords_changed(keyword_buffer, pkd);
}

void bar_pane_keywords_filter_modify(GtkTreeModel *model, GtkTreeIter *iter, GValue *value, gint column, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));
	GtkTreeIter child_iter;

	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &child_iter, iter);

	memset(value, 0, sizeof (GValue));

	switch (column)
		{
		case FILTER_KEYWORD_COLUMN_TOGGLE:
			{
			GList *keywords = keyword_list_pull(pkd->keyword_view);
			gboolean set = keyword_tree_is_set(keyword_tree, &child_iter, keywords);
			g_list_free_full(keywords, g_free);

			g_value_init(value, G_TYPE_BOOLEAN);
			g_value_set_boolean(value, set);
			break;
			}
		case FILTER_KEYWORD_COLUMN_MARK:
			gtk_tree_model_get_value(keyword_tree, &child_iter, KEYWORD_COLUMN_MARK, value);
			break;
		case FILTER_KEYWORD_COLUMN_NAME:
			gtk_tree_model_get_value(keyword_tree, &child_iter, KEYWORD_COLUMN_NAME, value);
			break;
		case FILTER_KEYWORD_COLUMN_IS_KEYWORD:
			gtk_tree_model_get_value(keyword_tree, &child_iter, KEYWORD_COLUMN_IS_KEYWORD, value);
			break;
		default:
			break;
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

gboolean bar_pane_keywords_filter_visible(GtkTreeModel *keyword_tree, GtkTreeIter *iter, gpointer data)
{
	auto filter = static_cast<GtkTreeModel *>(data);

	return !keyword_is_hidden_in(keyword_tree, iter, filter);
}

using MetadataListFunc = gboolean(*)(FileData *fd, const gchar *key, const GList *values);

template<MetadataListFunc metadata_func>
void bar_pane_keywords_selection_cb(GSimpleAction *, GVariant *, gpointer data)
{
	auto *pkd = static_cast<PaneKeywordsData *>(data);
	GList *keywords = keyword_list_pull_selected(pkd->keyword_view);

	g_autoptr(FileDataList) list = layout_selection_list(pkd->pane.lw);
	list = file_data_process_groups_in_selection(list, FALSE, nullptr);

	for (GList *work = list; work; work = work->next)
		{
		auto *fd = static_cast<FileData *>(work->data);

		metadata_func(fd, KEYWORD_KEY, keywords);
		}

	g_list_free_full(keywords, g_free);
}


void bar_pane_keywords_notify_cb(FileData *fd, NotifyType type, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	if ((type & (NOTIFY_REREAD | NOTIFY_CHANGE | NOTIFY_METADATA)) && fd == pkd->pane.fd)
		{
		DEBUG_LOG(DebugCategory::UI, 3, "Notify pane_keywords: %s %04x", fd->path, type); // NOTRANSLATE: Diagnostic message.
		bar_pane_keywords_update(pkd);
		}
}

gboolean bar_pane_keywords_changed_idle_cb(gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);

	bar_pane_keywords_write(pkd);
	bar_keyword_tree_sync(pkd);
	pkd->idle_id = 0;
	return G_SOURCE_REMOVE;
}

void bar_pane_keywords_changed(GtkTextBuffer *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);

	if (pkd->idle_id) return;
	/* higher prio than redraw */
	pkd->idle_id = g_idle_add_full(G_PRIORITY_HIGH_IDLE, bar_pane_keywords_changed_idle_cb, pkd, nullptr);
}

void bar_pane_keywords_set_extra_menu(PaneKeywordsData *pkd)
{
	static const GActionEntry keyword_actions[] = {
		{ "append-to-selection",   bar_pane_keywords_selection_cb<metadata_append_list>, nullptr, nullptr, nullptr, {} },
		{ "remove-from-selection", bar_pane_keywords_selection_cb<metadata_remove_list>, nullptr, nullptr, nullptr, {} },
		{ "replace-in-selection",  bar_pane_keywords_selection_cb<metadata_write_list>,  nullptr, nullptr, nullptr, {} },
	};

	g_autoptr(GSimpleActionGroup) action_group = g_simple_action_group_new();
	g_action_map_add_action_entries(G_ACTION_MAP(action_group), keyword_actions, G_N_ELEMENTS(keyword_actions), pkd);
	gtk_widget_insert_action_group(pkd->keyword_view, "keywords", G_ACTION_GROUP(action_group));

	g_autoptr(GMenu) menu = g_menu_new();

	g_autoptr(GMenuItem) append_item = g_menu_item_new(_("Add selected keywords to selected files"), "keywords.append-to-selection");
	g_menu_item_set_attribute(append_item, "verb-icon", "s", GQ_ICON_ADD);
	g_menu_append_item(menu, append_item);

	g_autoptr(GMenuItem) remove_item = g_menu_item_new(_("Remove selected keywords from selected files"), "keywords.remove-from-selection");
	g_menu_item_set_attribute(remove_item, "verb-icon", "s", GQ_ICON_REMOVE);
	g_menu_append_item(menu, remove_item);

	g_autoptr(GMenuItem) replace_item = g_menu_item_new(_("Replace existing keywords in selected files with selected keywords"), "keywords.replace-in-selection");
	g_menu_item_set_attribute(replace_item, "verb-icon", "s", GQ_ICON_REPLACE);
	g_menu_append_item(menu, replace_item);

	gtk_text_view_set_extra_menu(GTK_TEXT_VIEW(pkd->keyword_view), G_MENU_MODEL(menu));
}


/*
 *-------------------------------------------------------------------
 * dnd
 *-------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
GdkContentProvider *bar_pane_keywords_dnd_prepare(GtkDragSource *, gdouble x, gdouble y, gpointer data)
{
	auto *pkd = static_cast<PaneKeywordsData *>(data);
	auto *tree_view = GTK_TREE_VIEW(pkd->keyword_treeview);
	g_autoptr(GtkTreePath) path = nullptr;

	if (!gtk_tree_view_get_path_at_pos(tree_view, static_cast<gint>(x), static_cast<gint>(y),
	                                   &path, nullptr, nullptr, nullptr))
		{
		return nullptr;
		}

	gtk_tree_view_set_cursor(tree_view, path, nullptr, FALSE);

	GtkTreeIter iter;
	GtkTreeModel *model = gtk_tree_view_get_model(tree_view);
	if (!gtk_tree_model_get_iter(model, &iter, path)) return nullptr;

	g_autofree gchar *name = nullptr;
	gtk_tree_model_get(model, &iter, FILTER_KEYWORD_COLUMN_NAME, &name, -1);

	return name ? gdk_content_provider_new_typed(G_TYPE_STRING, name) : nullptr;
}

gboolean bar_pane_keywords_dnd_drop(GtkDropTarget *, const GValue *value, gdouble x, gdouble y, gpointer data)
{
	auto *pkd = static_cast<PaneKeywordsData *>(data);
	const gchar *text = g_value_get_string(value);
	if (!text) return FALSE;

	GList *keywords = string_to_keywords_list(text);
	if (!keywords) return FALSE;

	auto *tree_view = GTK_TREE_VIEW(pkd->keyword_treeview);
	GtkTreeModel *model = gtk_tree_view_get_model(tree_view);
	GtkTreeModel *keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));
	auto *tree_store = GTK_TREE_STORE(keyword_tree);

	g_autoptr(GtkTreePath) path = nullptr;
	GtkTreeViewDropPosition position = GTK_TREE_VIEW_DROP_AFTER;
	gtk_tree_view_get_dest_row_at_pos(tree_view, static_cast<gint>(x), static_cast<gint>(y), &path, &position);

	GtkTreeIter destination;
	GtkTreeIter child_destination;
	const gboolean have_destination = path && gtk_tree_model_get_iter(model, &destination, path);
	if (have_destination)
		{
		gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &child_destination, &destination);
		}

	GtkTreeIter previous;
	gboolean have_previous = FALSE;
	gboolean added = FALSE;

	for (GList *work = keywords; work; work = work->next)
		{
		const auto *keyword = static_cast<const gchar *>(work->data);
		GtkTreeIter inserted;

		if (!have_destination)
			{
			if (keyword_exists(keyword_tree, nullptr, have_previous ? &previous : nullptr, keyword, FALSE, nullptr)) continue;
			if (have_previous)
				gtk_tree_store_insert_after(tree_store, &inserted, nullptr, &previous);
			else
				gtk_tree_store_append(tree_store, &inserted, nullptr);
			}
		else if ((position == GTK_TREE_VIEW_DROP_INTO_OR_BEFORE || position == GTK_TREE_VIEW_DROP_INTO_OR_AFTER) &&
		         !gtk_tree_model_iter_has_child(keyword_tree, &child_destination))
			{
			if (keyword_exists(keyword_tree, &child_destination, have_previous ? &previous : nullptr, keyword, FALSE, nullptr)) continue;
			if (have_previous)
				gtk_tree_store_insert_after(tree_store, &inserted, &child_destination, &previous);
			else
				gtk_tree_store_append(tree_store, &inserted, &child_destination);
			}
		else
			{
			GtkTreeIter *sibling = have_previous ? &previous : &child_destination;
			if (keyword_exists(keyword_tree, nullptr, &child_destination, keyword, FALSE, nullptr)) continue;
			if (position == GTK_TREE_VIEW_DROP_BEFORE || position == GTK_TREE_VIEW_DROP_INTO_OR_BEFORE)
				gtk_tree_store_insert_before(tree_store, &inserted, nullptr, &child_destination);
			else
				gtk_tree_store_insert_after(tree_store, &inserted, nullptr, sibling);
			}

		keyword_set(tree_store, &inserted, keyword, TRUE);
		previous = inserted;
		have_previous = TRUE;
		added = TRUE;
		}

	g_list_free_full(keywords, g_free);
	if (added) bar_keyword_tree_sync(pkd);

	return added;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-------------------------------------------------------------------
 * edit dialog
 *-------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_pane_keywords_edit_destroy_cb(GtkWidget *, gpointer data)
{
	auto cdd = static_cast<ConfDialogData *>(data);
	gtk_tree_path_free(cdd->click_tpath);
	g_free(cdd);
}


void bar_pane_keywords_edit_ok_cb(GenericDialog *, gpointer data)
{
	auto cdd = static_cast<ConfDialogData *>(data);
	PaneKeywordsData *pkd = cdd->pkd;
	GtkTreeModel *model;

	GtkTreeModel *keyword_tree;
	GtkTreeIter kw_iter;

	gboolean have_dest = FALSE;

	GList *keywords;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

        if (cdd->click_tpath)
		{
		GtkTreeIter iter;
		if (gtk_tree_model_get_iter(model, &iter, cdd->click_tpath))
			{
			gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &kw_iter, &iter);
			have_dest = TRUE;
			}
		}

	if (cdd->edit_existing && !have_dest) return;

	keywords = keyword_list_pull(cdd->edit_widget);

	if (cdd->edit_existing)
		{
		if (keywords && keywords->data && /* there should be one keyword */
		    !keyword_exists(keyword_tree, nullptr, &kw_iter, static_cast<const gchar *>(keywords->data), TRUE, nullptr))
			{
			keyword_set(GTK_TREE_STORE(keyword_tree), &kw_iter, static_cast<const gchar *>(keywords->data), cdd->is_keyword);
			}
		}
	else
		{
		GList *work = keywords;
		gboolean append_to = FALSE;

		while (work)
			{
			GtkTreeIter add;
			if (keyword_exists(keyword_tree, nullptr, (have_dest || append_to) ? &kw_iter : nullptr, static_cast<const gchar *>(work->data), FALSE, nullptr))
				{
				work = work->next;
				continue;
				}
			if (have_dest)
				{
				gtk_tree_store_append(GTK_TREE_STORE(keyword_tree), &add, &kw_iter);
				}
			else if (append_to)
				{
				gtk_tree_store_insert_after(GTK_TREE_STORE(keyword_tree), &add, nullptr, &kw_iter);
				}
			else
				{
				gtk_tree_store_append(GTK_TREE_STORE(keyword_tree), &add, nullptr);
				append_to = TRUE;
				kw_iter = add;
				}
			keyword_set(GTK_TREE_STORE(keyword_tree), &add, static_cast<const gchar *>(work->data), cdd->is_keyword);
			work = work->next;
			}
		}
	g_list_free_full(keywords, g_free);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

template<gboolean is_keyword>
void bar_pane_keywords_conf_set_is_keyword_cb(GtkWidget *, gpointer data)
{
	auto cdd = static_cast<ConfDialogData *>(data);
	cdd->is_keyword = is_keyword;
}


/*
 *-------------------------------------------------------------------
 * popup menu
 *-------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
template<gboolean edit_existing>
void bar_pane_keywords_edit_dialog_cb(GtkWidget *, gpointer data)
{
	auto *pkd = static_cast<PaneKeywordsData *>(data);
	ConfDialogData *cdd;
	GenericDialog *gd;
	GtkWidget *table;
	GtkWidget *group;
	GtkWidget *button;

	g_autofree gchar *name = nullptr;
	gboolean is_keyword = TRUE;

	if (edit_existing && pkd->click_tpath)
		{
		GtkTreeModel *model;
		GtkTreeIter iter;
		model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));

		if (gtk_tree_model_get_iter(model, &iter, pkd->click_tpath))
			{
			gtk_tree_model_get(model, &iter,
			                   FILTER_KEYWORD_COLUMN_NAME, &name,
			                   FILTER_KEYWORD_COLUMN_IS_KEYWORD, &is_keyword,
			                   -1);
			}
		else
			{
			return;
			}
		}

	if (edit_existing && !name) return;

	cdd = g_new0(ConfDialogData, 1);
	cdd->pkd =pkd;
	cdd->click_tpath = pkd->click_tpath;
	pkd->click_tpath = nullptr;
	cdd->edit_existing = edit_existing;

	cdd->gd = gd = generic_dialog_new(name ? _("Edit keyword") : _("New keyword"), "keyword_edit",
	                                  pkd->pane.widget, TRUE,
	                                  generic_dialog_dummy_cb, cdd);
	g_signal_connect(G_OBJECT(gd->dialog), "destroy",
			 G_CALLBACK(bar_pane_keywords_edit_destroy_cb), cdd);


	generic_dialog_add_message(gd, nullptr, name ? _("Configure keyword") : _("New keyword"), nullptr, FALSE);

	generic_dialog_add_button(gd, GQ_ICON_OK, "OK",
				  bar_pane_keywords_edit_ok_cb, TRUE);

	table = pref_table_new(gd->vbox, 3, 1, FALSE, TRUE);
	pref_table_label(table, 0, 0, _("Keyword:"), GTK_ALIGN_END);
	cdd->edit_widget = gtk_entry_new();
	gtk_widget_set_size_request(cdd->edit_widget, 300, -1);
	if (name) entry_set_text(GTK_ENTRY(cdd->edit_widget), name);
	gtk_grid_attach(GTK_GRID(table), cdd->edit_widget, 1, 0, 1, 1);
	/* here could eventually be a text view instead of entry */
	generic_dialog_attach_default(gd, cdd->edit_widget);

	group = pref_group_new(gd->vbox, FALSE, _("Keyword type:"), GTK_ORIENTATION_VERTICAL);

	button = pref_radiobutton_new(group, nullptr, _("Active keyword"), is_keyword,
	                              G_CALLBACK(bar_pane_keywords_conf_set_is_keyword_cb<TRUE>), cdd);
	button = pref_radiobutton_new(group, button, _("Helper"), !is_keyword,
	                              G_CALLBACK(bar_pane_keywords_conf_set_is_keyword_cb<FALSE>), cdd);

	cdd->is_keyword = is_keyword;

	gtk_widget_grab_focus(cdd->edit_widget);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

void bar_pane_keywords_connect_mark_cb(GtkWidget *menu_widget, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);

	GtkTreeModel *model;
	GtkTreeIter iter;

	GtkTreeModel *keyword_tree;
	GtkTreeIter kw_iter;

	gint mark = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(menu_widget), "mark")) - 1;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

        if (!pkd->click_tpath) return;
        if (!gtk_tree_model_get_iter(model, &iter, pkd->click_tpath)) return;

	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &kw_iter, &iter);

	meta_data_connect_mark_with_keyword(keyword_tree, &kw_iter, mark);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void bar_pane_keywords_disconnect_marks_ok_cb(GenericDialog *, gpointer)
{
	keyword_tree_disconnect_marks();
}

void bar_pane_keywords_disconnect_marks_cb(GtkWidget *menu_widget, gpointer data)
{
	GenericDialog *gd = generic_dialog_new(_("Marks Keywords"), "marks_keywords",
	                                       menu_widget, TRUE,
	                                       generic_dialog_dummy_cb, data);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_WARNING,
				_("Disconnect all Marks Keywords connections?"), _("This will disconnect all Marks Keywords connections"), TRUE);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK", bar_pane_keywords_disconnect_marks_ok_cb, TRUE);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_pane_keywords_delete_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;
	GtkTreeIter iter;

	GtkTreeModel *keyword_tree;
	GtkTreeIter kw_iter;

        if (!pkd->click_tpath) return;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

        if (!gtk_tree_model_get_iter(model, &iter, pkd->click_tpath)) return;
	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &kw_iter, &iter);

	keyword_delete(GTK_TREE_STORE(keyword_tree), &kw_iter);
}

void bar_pane_keywords_hide_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;
	GtkTreeIter iter;

	GtkTreeModel *keyword_tree;
	GtkTreeIter kw_iter;

        if (!pkd->click_tpath) return;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

        if (!gtk_tree_model_get_iter(model, &iter, pkd->click_tpath)) return;
	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &kw_iter, &iter);

	keyword_hide_in(GTK_TREE_STORE(keyword_tree), &kw_iter, model);
}

void bar_pane_keywords_show_all_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;

	GtkTreeModel *keyword_tree;

	g_list_free_full(pkd->expanded_rows, g_free);
	pkd->expanded_rows = nullptr;
	gtk_tree_view_map_expanded_rows(GTK_TREE_VIEW(pkd->keyword_treeview),
								(bar_keyword_tree_get_expanded_cb), &pkd->expanded_rows);

	pkd->hide_unchecked = FALSE;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

	keyword_show_all_in(GTK_TREE_STORE(keyword_tree), model);

	if (!pkd->collapse_unchecked) gtk_tree_view_expand_all(GTK_TREE_VIEW(pkd->keyword_treeview));
	bar_keyword_tree_sync(pkd);
}

void bar_pane_keywords_revert_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GList *work;
	gchar *path;

	gtk_tree_view_collapse_all(GTK_TREE_VIEW(pkd->keyword_treeview));

	work = pkd->expanded_rows;
	while (work)
		{
		path = static_cast<gchar *>(work->data);
		g_autoptr(GtkTreePath) tree_path = gtk_tree_path_new_from_string(path);
		gtk_tree_view_expand_to_path(GTK_TREE_VIEW(pkd->keyword_treeview), tree_path);
		work = work->next;
		}

	bar_keyword_tree_sync(pkd);
}

void bar_pane_keywords_expand_checked_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	gtk_tree_model_foreach(model, bar_keyword_tree_expand_if_set_cb, pkd);
}

void bar_pane_keywords_collapse_all_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);

	g_list_free_full(pkd->expanded_rows, g_free);
	pkd->expanded_rows = nullptr;
	gtk_tree_view_map_expanded_rows(GTK_TREE_VIEW(pkd->keyword_treeview),
								(bar_keyword_tree_get_expanded_cb), &pkd->expanded_rows);

	gtk_tree_view_collapse_all(GTK_TREE_VIEW(pkd->keyword_treeview));

	bar_keyword_tree_sync(pkd);
}

void bar_pane_keywords_revert_hidden_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;
	GtkTreeModel *keyword_tree;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

	keyword_revert_hidden_in(GTK_TREE_STORE(keyword_tree), model);

	bar_keyword_tree_sync(pkd);
}

void bar_pane_keywords_collapse_unchecked_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	gtk_tree_model_foreach(model, bar_keyword_tree_collapse_if_unset_cb, pkd);
}

void bar_pane_keywords_hide_unchecked_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeModel *model;

	GtkTreeModel *keyword_tree;
	GList *keywords;

	model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));

	keywords = keyword_list_pull(pkd->keyword_view);
	keyword_hide_unset_in(GTK_TREE_STORE(keyword_tree), model, keywords);
	g_list_free_full(keywords, g_free);
	bar_keyword_tree_sync(pkd);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void bar_pane_keywords_expand_checked_toggle_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	pkd->expand_checked = !pkd->expand_checked;
	bar_keyword_tree_sync(pkd);
}

void bar_pane_keywords_collapse_unchecked_toggle_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	pkd->collapse_unchecked = !pkd->collapse_unchecked;
	bar_keyword_tree_sync(pkd);
}

void bar_pane_keywords_hide_unchecked_toggle_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	pkd->hide_unchecked = !pkd->hide_unchecked;
	bar_keyword_tree_sync(pkd);
}

/**
 * @brief Callback for adding selected keyword to all selected images.
 */
// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_pane_keywords_add_to_selected_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTreeIter iter; /* This is the iter which initial holds the current keyword */
	GtkTreeIter child_iter;
	GtkTreeModel *model;
	GtkTreeModel *keyword_tree;
	GList *list;
	GList *work;
	GList *keywords = nullptr;

	GtkTextBuffer *keyword_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(pkd->keyword_view));

	/* Acquire selected keyword */
	if (pkd->click_tpath)
		{
		gboolean is_keyword = TRUE;

		model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	        if (!gtk_tree_model_get_iter(model, &iter, pkd->click_tpath)) return;
		gtk_tree_model_get(model, &iter, FILTER_KEYWORD_COLUMN_IS_KEYWORD, &is_keyword, -1);
		if (!is_keyword) return;
		}
	else
		return;

	keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));
	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &child_iter, &iter);

	list = keyword_list_pull(pkd->keyword_view); /* Get the left keyword view */

	/* Now set the current image */
	keyword_tree_set(keyword_tree, &child_iter, &list);

	keyword_list_push(pkd->keyword_view, list); /* Set the left keyword view */
	g_list_free_full(list, g_free);

	bar_pane_keywords_changed(keyword_buffer, pkd); /* Get list of all keywords in the hierarchy */

	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &child_iter, &iter);
	keywords = keyword_tree_get(keyword_tree, &child_iter);

	list = layout_selection_list(pkd->pane.lw);
	work = list;
	while (work)
		{
		auto fd = static_cast<FileData *>(work->data);
		work = work->next;
		metadata_append_list(fd, KEYWORD_KEY, keywords);
		}
	file_data_list_free(list);
	g_list_free_full(keywords, g_free);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/**
 * @brief Callback for removing the selected keyword from all selected images.
 */
// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_pane_keywords_remove_from_selected_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	if (!pkd->click_tpath) return;

	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));
	GtkTreeIter iter;
	if (!gtk_tree_model_get_iter(model, &iter, pkd->click_tpath)) return;

	gboolean is_keyword = TRUE;
	gtk_tree_model_get(model, &iter, FILTER_KEYWORD_COLUMN_IS_KEYWORD, &is_keyword, -1);
	if (!is_keyword) return;

	GtkTreeModel *keyword_tree = gtk_tree_model_filter_get_model(GTK_TREE_MODEL_FILTER(model));
	GtkTreeIter child_iter;
	gtk_tree_model_filter_convert_iter_to_child_iter(GTK_TREE_MODEL_FILTER(model), &child_iter, &iter);

	g_autoptr(FileDataList) list = layout_selection_list(pkd->pane.lw);
	list = file_data_process_groups_in_selection(list, FALSE, nullptr);
	for (GList *work = list; work; work = work->next)
		{
		auto fd = static_cast<FileData *>(work->data);
		GList *keywords = metadata_read_list(fd, KEYWORD_KEY, METADATA_PLAIN);
		if (keyword_tree_is_set(keyword_tree, &child_iter, keywords))
			{
			keyword_tree_reset(keyword_tree, &child_iter, &keywords);
			metadata_write_list(fd, KEYWORD_KEY, keywords);
			}
		g_list_free_full(keywords, g_free);
		}
}

void bar_pane_keywords_menu_popup(GtkWidget *widget, PaneKeywordsData *pkd, gint x, gint y)
{
	GtkWidget *menu;
	GtkWidget *item;
	GtkWidget *submenu;
	GtkTreeViewDropPosition pos;

	if (pkd->click_tpath) gtk_tree_path_free(pkd->click_tpath);
	pkd->click_tpath = nullptr;
	gtk_tree_view_get_dest_row_at_pos(GTK_TREE_VIEW(pkd->keyword_treeview), x, y, &pkd->click_tpath, &pos);

	// Keep the menu outside the tree's scroller, which dismisses popovers on adjustment changes.
	graphene_point_t point{ static_cast<float>(x), static_cast<float>(y) };
	graphene_point_t anchor;
	if (!gtk_widget_compute_point(widget, pkd->pane.widget, &point, &anchor)) return;
	menu = popover_box_new(pkd->pane.widget, anchor.x, anchor.y);

	popover_item_add_icon(menu, _("New keyword"), GQ_ICON_NEW,
	                   G_CALLBACK(bar_pane_keywords_edit_dialog_cb<FALSE>), pkd);

	popover_item_add_divider(menu);

	if (pkd->click_tpath)
		{
		/* for the entry */
		GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(pkd->keyword_treeview));

		GtkTreeIter iter;
		gtk_tree_model_get_iter(model, &iter, pkd->click_tpath);

		g_autofree gchar *name = nullptr;
		g_autofree gchar *mark = nullptr;
		gboolean is_keyword;
		gtk_tree_model_get(model, &iter,
		                   FILTER_KEYWORD_COLUMN_NAME, &name,
		                   FILTER_KEYWORD_COLUMN_MARK, &mark,
		                   FILTER_KEYWORD_COLUMN_IS_KEYWORD, &is_keyword,
		                   -1);

		if (is_keyword)
			{
			g_autofree gchar *text = g_strdup_printf(_("Add \"%s\" to all selected images"), name);
			popover_item_add_icon(menu, text, GQ_ICON_ADD, G_CALLBACK(bar_pane_keywords_add_to_selected_cb), pkd);

			g_autofree gchar *remove_text = g_strdup_printf(_("Remove \"%s\" from all selected images"), name);
			popover_item_add_icon(menu, remove_text, GQ_ICON_REMOVE, G_CALLBACK(bar_pane_keywords_remove_from_selected_cb), pkd);
			}
		popover_item_add_divider(menu);

		g_autofree gchar *hide_text = g_strdup_printf(_("Hide \"%s\""), name);
		popover_item_add(menu, hide_text, G_CALLBACK(bar_pane_keywords_hide_cb), pkd);

		if (is_keyword)
			{
			g_autofree gchar *connect_text = g_strdup_printf(_("Connect \"%s\" to mark"), name);
			submenu = popover_item_add_submenu(menu, connect_text);
			for (gint i = 0; i < FILEDATA_MARKS_SIZE; i++)
				{
				g_autofree gchar *text = g_strdup_printf(_("Mark %d"), i + 1);
				item = popover_item_add(submenu, text, G_CALLBACK(bar_pane_keywords_connect_mark_cb), pkd);
				g_object_set_data(G_OBJECT(item), "mark", GINT_TO_POINTER(i + 1));
				}
			}
		popover_item_add_divider(menu);

		g_autofree gchar *edit_text = g_strdup_printf(_("Edit \"%s\""), name);
		popover_item_add_icon(menu, edit_text, GQ_ICON_EDIT,
		                   G_CALLBACK(bar_pane_keywords_edit_dialog_cb<TRUE>), pkd);

		g_autofree gchar *delete_text = g_strdup_printf(_("Remove \"%s\""), name);
		popover_item_add_icon(menu, delete_text, GQ_ICON_DELETE, G_CALLBACK(bar_pane_keywords_delete_cb), pkd);

		if (mark && mark[0])
			{
			g_autofree gchar *text = g_strdup_printf(_("Disconnect \"%s\" from mark %s"), name, mark);
			popover_item_add_icon(menu, text, GQ_ICON_DELETE, G_CALLBACK(bar_pane_keywords_connect_mark_cb), pkd);
			}

		if (is_keyword)
			{
			const gchar *text = _("Disconnect all Mark Keyword connections");
			popover_item_add_icon(menu, text, GQ_ICON_DELETE, G_CALLBACK(bar_pane_keywords_disconnect_marks_cb), pkd);
			}
		popover_item_add_divider(menu);
		}
	/* for the pane */


	popover_item_add(menu, _("Expand checked"), G_CALLBACK(bar_pane_keywords_expand_checked_cb), pkd);
	popover_item_add(menu, _("Collapse unchecked"), G_CALLBACK(bar_pane_keywords_collapse_unchecked_cb), pkd);
	popover_item_add(menu, _("Hide unchecked"), G_CALLBACK(bar_pane_keywords_hide_unchecked_cb), pkd);
	popover_item_add(menu, _("Revert all hidden"), G_CALLBACK(bar_pane_keywords_revert_hidden_cb), pkd);
	popover_item_add_divider(menu);
	popover_item_add(menu, _("Show all"), G_CALLBACK(bar_pane_keywords_show_all_cb), pkd);
	popover_item_add(menu, _("Collapse all"), G_CALLBACK(bar_pane_keywords_collapse_all_cb), pkd);
	popover_item_add(menu, _("Revert"), G_CALLBACK(bar_pane_keywords_revert_cb), pkd);
	popover_item_add_divider(menu);

	submenu = popover_item_add_submenu(menu, _("On any change"));
	popover_item_add_check(submenu, _("Expand checked"), pkd->expand_checked, G_CALLBACK(bar_pane_keywords_expand_checked_toggle_cb), pkd);
	popover_item_add_check(submenu, _("Collapse unchecked"), pkd->collapse_unchecked, G_CALLBACK(bar_pane_keywords_collapse_unchecked_toggle_cb), pkd);
	popover_item_add_check(submenu, _("Hide unchecked"), pkd->hide_unchecked, G_CALLBACK(bar_pane_keywords_hide_unchecked_toggle_cb), pkd);

	popover_box_popup(menu);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

gboolean bar_pane_keywords_menu_common(GtkWidget *widget, gdouble x, gdouble y, guint button, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	if (button == GDK_BUTTON_SECONDARY)
		{
		bar_pane_keywords_menu_popup(widget, pkd, x, y);
		return TRUE;
		}
	return FALSE;
}

void bar_pane_keywords_gesture_menu_cb(GtkGestureClick *gesture, gint, gdouble x, gdouble y, gpointer data)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	const guint button = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture));
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
	bar_pane_keywords_menu_common(widget, x, y, button, data);
}

/*
 *-------------------------------------------------------------------
 * init
 *-------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void bar_pane_keywords_destroy(gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);

	g_autofree gchar *path = g_build_filename(get_rc_dir(), "keywords", NULL);
	autocomplete_keywords_list_save(path);

	g_list_free_full(pkd->expanded_rows, g_free);
	if (pkd->click_tpath) gtk_tree_path_free(pkd->click_tpath);
	if (pkd->idle_id) g_source_remove(pkd->idle_id);
	file_data_unregister_notify_func(bar_pane_keywords_notify_cb, pkd);

	g_free(pkd->key);
	bar_pane_common_free(pkd->pane);

	g_free(pkd);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

gboolean autocomplete_match(const std::string &keyword, const gchar *text)
{
	g_autofree gchar *normalized_keyword = g_utf8_normalize(keyword.c_str(), -1, G_NORMALIZE_DEFAULT);
	g_autofree gchar *normalized_text = g_utf8_normalize(text, -1, G_NORMALIZE_DEFAULT);
	if (!normalized_keyword || !normalized_text) return FALSE;

	g_autofree gchar *casefold_keyword = g_utf8_casefold(normalized_keyword, -1);
	g_autofree gchar *casefold_text = g_utf8_casefold(normalized_text, -1);

	return g_str_has_prefix(casefold_keyword, casefold_text);
}

void autocomplete_selected_cb(GtkListBox *, GtkListBoxRow *row, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	const auto *keyword = static_cast<const gchar *>(g_object_get_data(G_OBJECT(row), "keyword"));
	if (!keyword) return;

	pkd->autocomplete_changing = TRUE;
	entry_set_text(GTK_ENTRY(pkd->autocomplete), keyword);
	gtk_editable_set_position(GTK_EDITABLE(pkd->autocomplete), -1);
	pkd->autocomplete_changing = FALSE;
	if (pkd->autocomplete_popover) gtk_popover_popdown(GTK_POPOVER(pkd->autocomplete_popover));
}

void autocomplete_row_activated_cb(GtkListBox *list, GtkListBoxRow *row, gpointer data)
{
	autocomplete_selected_cb(list, row, data);
	autocomplete_activate_cb(nullptr, data);
}

void autocomplete_changed_cb(GtkEditable *editable, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	if (pkd->autocomplete_changing) return;

	while (GtkWidget *child = gtk_widget_get_first_child(pkd->autocomplete_list))
		{
		gtk_list_box_remove(GTK_LIST_BOX(pkd->autocomplete_list), child);
		}

	const gchar *text = gtk_editable_get_text(editable);
	if (!text[0])
		{
		if (pkd->autocomplete_popover) gtk_popover_popdown(GTK_POPOVER(pkd->autocomplete_popover));
		return;
		}

	GtkListBoxRow *first_row = nullptr;
	for (const std::string &keyword : keyword_store)
		{
		if (!autocomplete_match(keyword, text)) continue;

		GtkWidget *label = gtk_label_new(keyword.c_str());
		gtk_label_set_xalign(GTK_LABEL(label), 0.0);
		gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
		gtk_widget_set_hexpand(label, TRUE);
		gtk_widget_set_margin_start(label, 6);
		gtk_widget_set_margin_end(label, 6);
		gtk_widget_set_margin_top(label, 4);
		gtk_widget_set_margin_bottom(label, 4);

		GtkWidget *row = gtk_list_box_row_new();
		gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
		g_object_set_data_full(G_OBJECT(row), "keyword", g_strdup(keyword.c_str()), g_free);
		gtk_list_box_append(GTK_LIST_BOX(pkd->autocomplete_list), row);
		if (!first_row) first_row = GTK_LIST_BOX_ROW(row);
		}

	if (!first_row)
		{
		if (pkd->autocomplete_popover) gtk_popover_popdown(GTK_POPOVER(pkd->autocomplete_popover));
		return;
		}

	if (!pkd->autocomplete_popover)
		{
		pkd->autocomplete_popover = gtk_popover_new();
		gtk_popover_set_autohide(GTK_POPOVER(pkd->autocomplete_popover), FALSE);
		gtk_popover_set_child(GTK_POPOVER(pkd->autocomplete_popover), pkd->autocomplete_scroller);
		gtk_widget_set_parent(pkd->autocomplete_popover, pkd->autocomplete);
		}
	gtk_scrolled_window_set_min_content_width(GTK_SCROLLED_WINDOW(pkd->autocomplete_scroller),
	                                          gtk_widget_get_width(pkd->autocomplete));
	gtk_list_box_select_row(GTK_LIST_BOX(pkd->autocomplete_list), first_row);
	gtk_popover_popup(GTK_POPOVER(pkd->autocomplete_popover));
}

gboolean autocomplete_keypress_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);

	if (keyval == GDK_KEY_Escape)
		{
		if (state & gtk_accelerator_get_default_mod_mask()) return FALSE;
		if (pkd->autocomplete_popover && gtk_widget_get_visible(pkd->autocomplete_popover))
			{
			gtk_popover_popdown(GTK_POPOVER(pkd->autocomplete_popover));
			return TRUE;
			}
		return layout_focus_files(pkd->pane.lw);
		}

	if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up)
		{
		GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(pkd->autocomplete_list));
		gint index = row ? gtk_list_box_row_get_index(row) : (keyval == GDK_KEY_Down ? -1 : 1);
		index += keyval == GDK_KEY_Down ? 1 : -1;
		row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(pkd->autocomplete_list), index);
		if (row)
			{
			gtk_list_box_select_row(GTK_LIST_BOX(pkd->autocomplete_list), row);

			graphene_rect_t bounds;
			if (gtk_widget_compute_bounds(GTK_WIDGET(row), pkd->autocomplete_list, &bounds))
				{
				GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(pkd->autocomplete_scroller));
				const gdouble value = gtk_adjustment_get_value(adjustment);
				const gdouble page_size = gtk_adjustment_get_page_size(adjustment);
				const gdouble row_bottom = bounds.origin.y + bounds.size.height;
				if (bounds.origin.y < value)
					{
					gtk_adjustment_set_value(adjustment, bounds.origin.y);
					}
				else if (row_bottom > value + page_size)
					{
					gtk_adjustment_set_value(adjustment, row_bottom - page_size);
					}
				}
			}
		return TRUE;
		}

	if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)
		{
		GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(pkd->autocomplete_list));
		if (pkd->autocomplete_popover && gtk_widget_get_visible(pkd->autocomplete_popover) && row)
			{
			autocomplete_selected_cb(GTK_LIST_BOX(pkd->autocomplete_list), row, pkd);
			}
		return FALSE;
		}

	if (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab)
		{
		GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(pkd->autocomplete_list));
		if (row)
			{
			autocomplete_selected_cb(GTK_LIST_BOX(pkd->autocomplete_list), row, pkd);
			return TRUE;
			}
		}

	return FALSE;
}


// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
GtkWidget *bar_pane_keywords_new(const gchar *id, const gchar *title, const gchar *key, gboolean expanded, gint height)
{
	PaneKeywordsData *pkd;
	GtkTextBuffer *buffer;
	GtkTreeModel *store;
	GtkTreeViewColumn *column;
	GtkCellRenderer *renderer;
	GtkTreeIter iter;

	pkd = g_new0(PaneKeywordsData, 1);

	pkd->pane.pane_update = bar_pane_keywords_update;
	pkd->pane.pane_set_height = bar_pane_keywords_set_height;
	pkd->pane.pane_write_config = bar_pane_keywords_write_config;
	pkd->pane.pane_update_from_config = bar_pane_keywords_update_from_config;
	pkd->pane.pane_entry_add_from_config = bar_pane_keywords_entry_add_from_config;
	bar_pane_common_init(pkd->pane, id, title, expanded, PANE_KEYWORDS);

	pkd->height = height;
	pkd->key = g_strdup(key);

	pkd->expand_checked = TRUE;
	pkd->expanded_rows = nullptr;

	pkd->pane.widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

	GtkWidget *keyword_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_GAP);
	gtk_widget_set_hexpand(keyword_box, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(pkd->pane.widget))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(keyword_box, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(pkd->pane.widget))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(pkd->pane.widget), keyword_box);

	g_object_set_data_full(G_OBJECT(pkd->pane.widget), "pane_data", pkd, bar_pane_keywords_destroy);
	gtk_widget_set_size_request(pkd->pane.widget, -1, height);

	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
				       GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(keyword_box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(keyword_box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(keyword_box), scrolled);

	pkd->keyword_view = gtk_text_view_new();
	bar_pane_text_escape_to_files(pkd->keyword_view, &pkd->pane);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), pkd->keyword_view);
	bar_pane_keywords_set_extra_menu(pkd);

	buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(pkd->keyword_view));
	g_signal_connect(G_OBJECT(buffer), "changed",
			 G_CALLBACK(bar_pane_keywords_changed), pkd);

	if (options->show_predefined_keyword_tree)
		{
		scrolled = gtk_scrolled_window_new();
		gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
		gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
						GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
		gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(keyword_box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
		gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(keyword_box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
		gtk_box_append(GTK_BOX(keyword_box), scrolled);
		}

	GtkWidget *autocomplete_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_widget_set_valign(autocomplete_box, GTK_ALIGN_START);
	gtk_box_append(GTK_BOX(pkd->pane.widget), autocomplete_box);

	pkd->autocomplete = gtk_entry_new();
	gtk_widget_set_hexpand(pkd->autocomplete, TRUE);
	gtk_box_append(GTK_BOX(autocomplete_box), pkd->autocomplete);
	gtk_widget_set_tooltip_text(pkd->autocomplete, _("Keyword autocomplete"));

	g_autofree gchar *path = g_build_filename(get_rc_dir(), "keywords", NULL);
	autocomplete_keywords_list_load(path);

	pkd->autocomplete_list = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(pkd->autocomplete_list), GTK_SELECTION_BROWSE);
	g_signal_connect(pkd->autocomplete_list, "row-activated", G_CALLBACK(autocomplete_row_activated_cb), pkd);

	pkd->autocomplete_scroller = gtk_scrolled_window_new();
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(pkd->autocomplete_scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(pkd->autocomplete_scroller), 300);
	gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(pkd->autocomplete_scroller), TRUE);
	gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(pkd->autocomplete_scroller), TRUE);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(pkd->autocomplete_scroller), pkd->autocomplete_list);

	g_signal_connect(G_OBJECT(pkd->autocomplete), "activate",
			 G_CALLBACK(autocomplete_activate_cb), pkd);
	g_signal_connect(G_OBJECT(pkd->autocomplete), "changed",
			 G_CALLBACK(autocomplete_changed_cb), pkd);
	GtkEventController *autocomplete_controller = gtk_event_controller_key_new();
	g_signal_connect(autocomplete_controller, "key-pressed", G_CALLBACK(autocomplete_keypress_cb), pkd);
	gtk_widget_add_controller(pkd->autocomplete, autocomplete_controller);

	GtkTreeStore *keyword_tree = keyword_tree_get_or_new();
	if ((!options->keyword_tree_file || !*options->keyword_tree_file) &&
	    !gtk_tree_model_get_iter_first(GTK_TREE_MODEL(keyword_tree), &iter))
		{
		/* keyword tree is empty - fill with defaults */
		keyword_tree_set_default(keyword_tree);
		}

	store = gtk_tree_model_filter_new(GTK_TREE_MODEL(keyword_tree), nullptr);

	gtk_tree_model_filter_set_modify_func(GTK_TREE_MODEL_FILTER(store),
					      FILTER_KEYWORD_COLUMN_COUNT,
					      filter_keyword_column_types,
					      bar_pane_keywords_filter_modify,
					      pkd,
					      nullptr);
	gtk_tree_model_filter_set_visible_func(GTK_TREE_MODEL_FILTER(store),
					       bar_pane_keywords_filter_visible,
					       store,
					       nullptr);

	pkd->keyword_treeview = gtk_tree_view_new_with_model(store);
	g_object_unref(store);

	gtk_widget_set_size_request(pkd->keyword_treeview, -1, 400);

	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(pkd->keyword_treeview), FALSE);

	column = gtk_tree_view_column_new();
	gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_GROW_ONLY);

	renderer = gtk_cell_renderer_text_new();
	gtk_tree_view_column_pack_start(column, renderer, TRUE);

	gtk_tree_view_column_add_attribute(column, renderer, "text", FILTER_KEYWORD_COLUMN_MARK);

	gtk_tree_view_append_column(GTK_TREE_VIEW(pkd->keyword_treeview), column);

	column = gtk_tree_view_column_new();
	gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_AUTOSIZE);
	renderer = gtk_cell_renderer_toggle_new();
	gtk_tree_view_column_pack_start(column, renderer, FALSE);
	gtk_tree_view_column_add_attribute(column, renderer, "active", FILTER_KEYWORD_COLUMN_TOGGLE);
	gtk_tree_view_column_add_attribute(column, renderer, "visible", FILTER_KEYWORD_COLUMN_IS_KEYWORD);
	g_signal_connect(G_OBJECT(renderer), "toggled",
			 G_CALLBACK(bar_pane_keywords_keyword_toggle), pkd);

	renderer = gtk_cell_renderer_text_new();
	gtk_tree_view_column_pack_start(column, renderer, TRUE);
	gtk_tree_view_column_add_attribute(column, renderer, "text", FILTER_KEYWORD_COLUMN_NAME);

	gtk_tree_view_append_column(GTK_TREE_VIEW(pkd->keyword_treeview), column);
	gtk_tree_view_set_expander_column(GTK_TREE_VIEW(pkd->keyword_treeview), column);

	GtkGesture *gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_SECONDARY);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
	g_signal_connect(gesture, "pressed", G_CALLBACK(bar_pane_keywords_gesture_menu_cb), pkd);
	gtk_widget_add_controller(pkd->keyword_treeview, GTK_EVENT_CONTROLLER(gesture));

	GtkDragSource *drag_source = gtk_drag_source_new();
	gtk_drag_source_set_actions(drag_source, GDK_ACTION_COPY);
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag_source), GDK_BUTTON_PRIMARY);
	g_signal_connect(drag_source, "prepare", G_CALLBACK(bar_pane_keywords_dnd_prepare), pkd);
	gtk_widget_add_controller(pkd->keyword_treeview, GTK_EVENT_CONTROLLER(drag_source));

	GtkDropTarget *drop_target = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_COPY);
	g_signal_connect(drop_target, "drop", G_CALLBACK(bar_pane_keywords_dnd_drop), pkd);
	gtk_widget_add_controller(pkd->keyword_treeview, GTK_EVENT_CONTROLLER(drop_target));

	if (options->show_predefined_keyword_tree)
		{
		GtkWidget *popover_parent = popover_parent_new(pkd->keyword_treeview);
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), popover_parent);
		}

	file_data_register_notify_func(bar_pane_keywords_notify_cb, pkd, NOTIFY_PRIORITY_LOW);

	return pkd->pane.widget;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *-----------------------------------------------------------------------------
 * Autocomplete keywords
 *-----------------------------------------------------------------------------
 */

gboolean autocomplete_activate_cb(GtkWidget *, gpointer data)
{
	auto pkd = static_cast<PaneKeywordsData *>(data);
	GtkTextBuffer *buffer;
	GtkTextIter iter;
	gchar *kw_split;

	g_autofree gchar *entry_text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(pkd->autocomplete)));
	buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(pkd->keyword_view));

	kw_split = strtok(entry_text, ",");
	while (kw_split != nullptr)
		{
		g_autofree gchar *kw_cr = g_strconcat(kw_split, "\n", NULL);
		g_strchug(kw_cr);
		gtk_text_buffer_get_end_iter(buffer, &iter);
		gtk_text_buffer_insert(buffer, &iter, kw_cr, -1);

		kw_split = strtok(nullptr, ",");
		}

	g_free(entry_text);
	entry_text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(pkd->autocomplete)));

	entry_set_text(GTK_ENTRY(pkd->autocomplete), "");

	if (entry_text[0] != '\0' &&
	    std::find(keyword_store.begin(), keyword_store.end(), entry_text) == keyword_store.end())
		{
		keyword_store.emplace_back(entry_text);
		std::sort(keyword_store.begin(), keyword_store.end(), keywords_compare);
		}

	return FALSE;
}

void autocomplete_keywords_list_load(const gchar *path)
{
	gchar s_buf[1024];
	gint len;

	if (keyword_store_loaded) return;
	keyword_store_loaded = TRUE;

	g_autofree gchar *pathl = path_from_utf8(path);
	g_autoptr(FILE) f = fopen(pathl, "r");

	if (!f)
		{
		log_printf("Warning: keywords file %s not loaded", pathl); // NOTRANSLATE: Diagnostic message.
		return;
		}

	/* first line must start with Keywords comment */
	if (!fgets(s_buf, sizeof(s_buf), f) ||
	    strncmp(s_buf, "#Keywords", 9) != 0)
		{
		log_printf("Warning: keywords file %s not loaded", pathl); // NOTRANSLATE: Diagnostic message.
		return;
		}

	while (fgets(s_buf, sizeof(s_buf), f))
		{
		if (s_buf[0]=='#') continue;

		len = strlen(s_buf);
		if( s_buf[len-1] == '\n' )
			{
			s_buf[len-1] = 0;
			}
		keyword_store.emplace_back(s_buf);
		}

	std::sort(keyword_store.begin(), keyword_store.end(), keywords_compare);
}

gboolean autocomplete_keywords_list_save(const gchar *path)
{
	g_autofree gchar *pathl = path_from_utf8(path);

	g_autoptr(GString) gstring = g_string_new("#Keywords list\n");

	for (const std::string &keyword : keyword_store)
	{
		g_string_append_printf(gstring, "%s\n", keyword.c_str());
	}

	g_string_append(gstring, "#end\n");

	return secure_save(pathl, gstring->str, -1);
}

} // namespace

/*
 *-------------------------------------------------------------------
 * init
 *-------------------------------------------------------------------
 */

GtkWidget *bar_pane_keywords_new_from_config(const gchar **attribute_names, const gchar **attribute_values)
{
	g_autofree gchar *id = g_strdup("keywords");
	g_autofree gchar *title = nullptr;
	g_autofree gchar *key = g_strdup(COMMENT_KEY);
	gboolean expanded = TRUE;
	gint height = 200;

	while (*attribute_names)
		{
		const gchar *option = *attribute_names++;
		const gchar *value = *attribute_values++;

		if (bar_pane_common_read_from_config(option, value, &id, &title, expanded)) continue;
		if (READ_CHAR_FULL("key", key)) continue;
		if (READ_INT_FULL("height", height)) continue;

		config_file_error((std::string("Unknown attribute: ") + option + " = " + value).c_str()); // NOTRANSLATE: Diagnostic message.
		}

	return bar_pane_keywords_new(id, title, key, expanded, height);
}

/*
 *-------------------------------------------------------------------
 * keyword / comment utils
 *-------------------------------------------------------------------
 */

GList *keyword_list_pull(GtkWidget *text_widget)
{
	g_autofree gchar *text = text_widget_text_pull(text_widget);

	return string_to_keywords_list(text);
}

GList *keyword_list_get()
{
	GList *ret_list = nullptr;

	for (const std::string &keyword : keyword_store)
		{
		ret_list = g_list_append(ret_list, g_strdup(keyword.c_str()));
		}

	return ret_list;
}

void keyword_list_set(KeywordList keyword_list)
{
	if (keyword_list.empty()) return;

	keyword_store = std::move(keyword_list);
	keyword_store_loaded = TRUE;

	std::sort(keyword_store.begin(), keyword_store.end(), keywords_compare);
}

gboolean bar_keywords_autocomplete_focus(LayoutWindow *lw)
{
	GtkWidget *pane = bar_find_pane_by_id(lw->bar, PANE_KEYWORDS, "keywords");
	if (!pane)
		{
		GApplication *app = g_application_get_default();

		g_autoptr(GNotification) notification = g_notification_new("Geeqie"); // NOTRANSLATE: Application name.

		g_notification_set_title(notification, _("Keyword Autocomplete"));
		g_notification_set_body(notification, _("The Info Sidebar has not yet been opened"));
		g_notification_set_priority(notification, G_NOTIFICATION_PRIORITY_NORMAL);
		g_notification_set_default_action(notification, "app.null");

		g_application_send_notification(G_APPLICATION(app), "keyword-autocomplete-notification", notification);
		return FALSE;
		}

	auto pkd = static_cast<PaneKeywordsData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	if (!pkd || !pkd->autocomplete) return FALSE;

	gboolean is_focused = (gtk_window_get_focus(GTK_WINDOW(lw->window)) == pkd->autocomplete);
	if (!is_focused)
		{
		gtk_widget_grab_focus(pkd->autocomplete);
		}

	return is_focused;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
