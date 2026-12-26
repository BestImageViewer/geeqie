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

#include "view-dir-tree.h"

#include <unistd.h>

#include <cstdlib>
#include <cstring>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib-object.h>

#include "filedata.h"
#include "layout.h"
#include "misc.h"
#include "options.h"
#include "ui-fileops.h"
#include "ui-tree-edit.h"
#include "view-dir.h"
#include "win32-compat.h"

namespace
{

struct ViewDirInfoTree
{
	guint drop_expand_id; /**< event source id */
	gint busy_ref;
};

#define VDTREE(_vd_) ((ViewDirInfoTree *)((_vd_)->info))


struct PathData
{
	gchar *name;
	FileData *node;
};

void path_data_free(PathData *pd)
{
	if (!pd) return;

	g_free(pd->name);
	g_free(pd);
}

G_DEFINE_AUTOPTR_CLEANUP_FUNC(PathData, path_data_free)

} // namespace

static void vdtree_row_expanded(GtkTreeView *treeview, GtkTreeIter *iter, GtkTreePath *tpath, gpointer data);


/*
 *----------------------------------------------------------------------------
 * utils
 *----------------------------------------------------------------------------
 */

static void set_cursor(GtkWidget *widget, const gchar *cursor_name)
{
	if (!widget) return;

	gtk_widget_set_cursor_from_name(widget, cursor_name);
}

static void vdtree_busy_push(ViewDir *vd)
{
	if (VDTREE(vd)->busy_ref == 0) set_cursor(vd->view, "wait");
	VDTREE(vd)->busy_ref++;
}

static void vdtree_busy_pop(ViewDir *vd)
{
	if (VDTREE(vd)->busy_ref == 1) set_cursor(vd->view, nullptr);
	if (VDTREE(vd)->busy_ref > 0) VDTREE(vd)->busy_ref--;
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
gboolean vdtree_find_row(ViewDir *vd, FileData *fd, GtkTreeIter *iter, GtkTreeIter *parent)
{
	GtkTreeModel *store;
	gboolean valid;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	if (parent)
		{
		valid = gtk_tree_model_iter_children(store, iter, parent);
		}
	else
		{
		valid = gtk_tree_model_get_iter_first(store, iter);
		}
	while (valid)
		{
		NodeData *nd;
		GtkTreeIter found;

		gtk_tree_model_get(GTK_TREE_MODEL(store), iter, DIR_COLUMN_POINTER, &nd, -1);
		if (nd->fd == fd) return TRUE;

		if (vdtree_find_row(vd, fd, &found, iter))
			{
			memcpy(iter, &found, sizeof(found));
			return TRUE;
			}

		valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(store), iter);
		}

	return FALSE;
}

static void vdtree_icon_set_by_iter(ViewDir *vd, GtkTreeIter *iter, GIcon *icon)
{
	GtkTreeModel *store;
	GIcon *old = nullptr;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	gtk_tree_model_get(store, iter, DIR_COLUMN_ICON, &old, -1);

	if (old != vd->pf->deny && old != vd->pf->collection)
		{
		gtk_tree_store_set(GTK_TREE_STORE(store), iter, DIR_COLUMN_ICON, icon, -1);
		}

	g_clear_object(&old);
}

static void vdtree_expand_by_iter(ViewDir *vd, GtkTreeIter *iter, gboolean expand)
{
	GtkTreeModel *store;
	NodeData *nd;
	FileData *fd = nullptr;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, iter);

	if (expand)
		{
		/* block signal handler, icon is set here, the caller of vdtree_expand_by_iter must make sure
		   that the iter is populated */
		g_signal_handlers_block_by_func(G_OBJECT(vd->view), (gpointer)vdtree_row_expanded, vd);
		gtk_tree_view_expand_row(GTK_TREE_VIEW(vd->view), tpath, FALSE);
		gtk_tree_model_get(store, iter, DIR_COLUMN_POINTER, &nd, -1);
		fd = (nd) ? nd->fd : nullptr;

		if (fd && islink(fd->path))
			{
			vdtree_icon_set_by_iter(vd, iter, vd->pf->link);
			}
		else
			{
			vdtree_icon_set_by_iter(vd, iter, vd->pf->open);
			}

		g_signal_handlers_unblock_by_func(G_OBJECT(vd->view), (gpointer)vdtree_row_expanded, vd);
		}
	else
		{
		/* signal handler vdtree_row_collapsed is called, it updates the icon */
		gtk_tree_view_collapse_row(GTK_TREE_VIEW(vd->view), tpath);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vdtree_expand_by_data(ViewDir *vd, FileData *fd, gboolean expand)
{
	GtkTreeIter iter;

	if (vd_find_row(vd, fd, &iter))
		{
		vdtree_expand_by_iter(vd, &iter, expand);
		}
}

static void vdtree_node_free(NodeData *nd)
{
	if (!nd) return;

	if (nd->fd) file_data_unref(nd->fd);
	g_free(nd);
}

/*
 *----------------------------------------------------------------------------
 * dnd
 *----------------------------------------------------------------------------
 */

static gboolean vdtree_dnd_drop_expand_cb(gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	GtkTreeIter iter;

	if (vd->drop_fd && vd_find_row(vd, vd->drop_fd, &iter))
		{
		vdtree_populate_path_by_iter(vd, &iter, FALSE, vd->dir_fd);
		vdtree_expand_by_data(vd, vd->drop_fd, TRUE);
		}

	VDTREE(vd)->drop_expand_id = 0;
	return G_SOURCE_REMOVE;
}

static void vdtree_dnd_drop_expand_cancel(ViewDir *vd)
{
	g_clear_handle_id(&(VDTREE(vd)->drop_expand_id), g_source_remove);
}

static void vdtree_dnd_drop_expand(ViewDir *vd)
{
	vdtree_dnd_drop_expand_cancel(vd);
	VDTREE(vd)->drop_expand_id = g_timeout_add(1000, vdtree_dnd_drop_expand_cb, vd);
}

/*
 *----------------------------------------------------------------------------
 * parts lists
 *----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static GList *parts_list(const gchar *path, const ViewDir *vd)
{
	if (*path != G_DIR_SEPARATOR) return nullptr;

	GList *list = nullptr;

	GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	GtkTreeIter iter;
	gboolean valid = gtk_tree_model_get_iter_first(store, &iter);

	g_auto(GStrv) parts = g_strsplit(path, G_DIR_SEPARATOR_S, -1);

	for (guint i = 0; parts[i]; i++)
		{
		const gchar *name = (i == 0) ? G_DIR_SEPARATOR_S : parts[i];
		if (*name == '\0') continue;

		FileData *fd = nullptr;
		while (valid && !fd)
			{
			NodeData *nd;

			gtk_tree_model_get(store, &iter, DIR_COLUMN_POINTER, &nd, -1);
			if (nd->fd && strcmp(nd->fd->name, name) == 0)
				{
				fd = nd->fd;
				}
			else
				{
				valid = gtk_tree_model_iter_next(store, &iter);
				}
			}

		auto *pd = g_new0(PathData, 1);
		pd->name = g_strdup(name);
		pd->node = fd;

		list = g_list_prepend(list, pd);

		if (fd)
			{
			GtkTreeIter parent;
			memcpy(&parent, &iter, sizeof(parent));
			valid = gtk_tree_model_iter_children(store, &iter, &parent);
			}
		}

	return g_list_reverse(list);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif


/*
 *----------------------------------------------------------------------------
 * node traversal, management
 *----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static gboolean vdtree_find_iter_by_data(ViewDir *vd, GtkTreeIter *parent, NodeData *nd, GtkTreeIter *iter)
{
	GtkTreeModel *store;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	if (!nd || !gtk_tree_model_iter_children(store, iter, parent)) return -1;
	do	{
		NodeData *cnd;

		gtk_tree_model_get(store, iter, DIR_COLUMN_POINTER, &cnd, -1);
		if (cnd == nd) return TRUE;
		} while (gtk_tree_model_iter_next(store, iter));

	return FALSE;
}

static NodeData *vdtree_find_iter_by_name(ViewDir *vd, GtkTreeIter *parent, const gchar *name, GtkTreeIter *iter)
{
	GtkTreeModel *store;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	if (!name || !gtk_tree_model_iter_children(store, iter, parent)) return nullptr;
	do	{
		NodeData *nd;

		gtk_tree_model_get(store, iter, DIR_COLUMN_POINTER, &nd, -1);
			if (nd && nd->fd && strcmp(nd->fd->name, name) == 0) return nd;
		} while (gtk_tree_model_iter_next(store, iter));

	return nullptr;
}

static NodeData *vdtree_find_iter_by_fd(ViewDir *vd, GtkTreeIter *parent, FileData *fd, GtkTreeIter *iter)
{
	GtkTreeModel *store;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	if (!fd || !gtk_tree_model_iter_children(store, iter, parent)) return nullptr;
	do	{
		NodeData *nd;

		gtk_tree_model_get(store, iter, DIR_COLUMN_POINTER, &nd, -1);
		if (nd && nd->fd == fd) return nd;
		} while (gtk_tree_model_iter_next(store, iter));

	return nullptr;
}

static void vdtree_add_by_data(ViewDir *vd, FileData *fd, GtkTreeIter *parent)
{
	GtkTreeStore *store;
	GtkTreeIter child;
	GIcon *icon;
	GtkTreeIter empty;

	if (!fd) return;

	if (vd_is_collection(fd))
		{
		icon = vd->pf->collection;
		}
	else if (access_file(fd->path, R_OK | X_OK))
		{
		if (islink(fd->path))
			{
			icon = vd->pf->link;
			}
		else if (!access_file(fd->path, W_OK))
			{
			icon = vd->pf->read_only;
			}
		else
			{
			icon = vd->pf->close;
			}
		}
	else
		{
		icon = vd->pf->deny;
		}

	auto nd = g_new0(NodeData, 1);
	nd->fd = fd;
	nd->version = fd->version;
	nd->expanded = FALSE;
	nd->last_update = time(nullptr);

	g_autofree gchar *display_name = vd_display_name(fd);
	g_autofree gchar *link = vd_is_collection(fd) ? g_strdup(fd->path) : nullptr;
	if (!link && islink(fd->path))
		{
		link = realpath(fd->path, nullptr);
		}

	store = GTK_TREE_STORE(gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view)));
	gtk_tree_store_append(store, &child, parent);
	gtk_tree_store_set(store, &child,
	                   DIR_COLUMN_POINTER, nd,
	                   DIR_COLUMN_ICON, icon,
	                   DIR_COLUMN_NAME, display_name,
	                   DIR_COLUMN_LINK, link,
	                   DIR_COLUMN_COLOR, FALSE,
	                   -1);

	if (vd_is_collection(fd)) return;

	auto end = g_new0(NodeData, 1);
	end->fd = nullptr;
	end->expanded = TRUE;

	gtk_tree_store_append(store, &empty, &child);
	gtk_tree_store_set(store, &empty, DIR_COLUMN_POINTER, end, DIR_COLUMN_NAME, "empty", -1);

	if (parent)
		{
		NodeData *pnd;
		gtk_tree_model_get(GTK_TREE_MODEL(store), parent, DIR_COLUMN_POINTER, &pnd, -1);

		g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(GTK_TREE_MODEL(store), parent);
		if (options->tree_descend_subdirs &&
		    gtk_tree_view_row_expanded(GTK_TREE_VIEW(vd->view), tpath) &&
		    !nd->expanded)
			{
			vdtree_populate_path_by_iter(vd, &child, FALSE, vd->dir_fd);
			}
		}
}

gboolean vdtree_populate_path_by_iter(ViewDir *vd, GtkTreeIter *iter, gboolean force, FileData *target_fd)
{
	if (vd->new_folder) return TRUE;
	GtkTreeModel *store;
	GList *list;
	GList *work;
	GList *old;
	time_t current_time;
	GtkTreeIter child;
	NodeData *nd;
	g_autofree gchar *target_child = nullptr;

	store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	gtk_tree_model_get(store, iter, DIR_COLUMN_POINTER, &nd, -1);

	if (!nd) return FALSE;
	if (vd_is_collection(nd->fd)) return TRUE;

	if (target_fd && g_str_has_prefix(target_fd->path, nd->fd->path))
		{
		const gsize parent_length = strlen(nd->fd->path);
		const gchar *relative = target_fd->path + parent_length;
		if (parent_length == 1 || *relative == G_DIR_SEPARATOR)
			{
			if (*relative == G_DIR_SEPARATOR) ++relative;
			if (*relative)
				{
				const gchar *end = strchr(relative, G_DIR_SEPARATOR);
				target_child = end ? g_strndup(target_fd->path, end - target_fd->path) : g_strdup(target_fd->path);
				}
			}
		}
	GtkTreeIter target_iter;
	const gboolean target_missing = target_child &&
	    !vdtree_find_iter_by_name(vd, iter, filename_from_path(target_child), &target_iter);

	current_time = time(nullptr);

	if (nd->expanded)
		{
		if (!nd->fd || !isdir(nd->fd->path))
			{
			if (vd->click_fd == nd->fd) vd->click_fd = nullptr;
			if (vd->drop_fd == nd->fd) vd->drop_fd = nullptr;
			gtk_tree_store_remove(GTK_TREE_STORE(store), iter);
			vdtree_node_free(nd);
			return FALSE;
			}
		if (!force && !target_missing && current_time - nd->last_update < 2)
			{
			DEBUG_LOG(DebugCategory::UI, 2, "Too frequent update of %s", nd->fd->path); // NOTRANSLATE: Diagnostic message.
			return TRUE;
			}
		file_data_check_changed_files(nd->fd); /* make sure we have recent info */
		}

	if (nd->expanded && !force && !target_missing && nd->fd->version == nd->version)
		return TRUE;

	vdtree_busy_push(vd);

	vd_read_directories(nd->fd, &list);

	// Listing an ancestor may be forbidden even though a known child is
	// accessible. Also retain known hidden components of the current path.
	if (target_child)
		{
		bool found = false;
		for (GList *entry = list; entry; entry = entry->next)
			{
			auto *fd = static_cast<FileData *>(entry->data);
			if (strcmp(fd->path, target_child) == 0)
				{
				found = true;
				break;
				}
			}
		if (!found && isdir(target_child) && access_file(target_child, X_OK))
			{
			list = g_list_prepend(list, file_data_new_dir(target_child));
			}
		}

	old = nullptr;
	if (gtk_tree_model_iter_children(store, &child, iter))
		{
		do	{
			NodeData *cnd;

			gtk_tree_model_get(store, &child, DIR_COLUMN_POINTER, &cnd, -1);
			old = g_list_prepend(old, cnd);
			} while (gtk_tree_model_iter_next(store, &child));
		}

	work = list;
	while (work)
		{
		auto *fd = static_cast<FileData *>(work->data);
		work = work->next;

		if (strcmp(fd->name, ".") == 0 || strcmp(fd->name, "..") == 0)
			{
			file_data_unref(fd);
			}
		else
			{
			NodeData *cnd;

			cnd = vdtree_find_iter_by_fd(vd, iter, fd, &child);
			if (cnd)
				{
				g_autoptr(GtkTreePath) parent_path = gtk_tree_model_get_path(store, iter);
				const gboolean check_subfolders = options->tree_descend_subdirs && !cnd->expanded &&
				                                  gtk_tree_view_row_expanded(GTK_TREE_VIEW(vd->view), parent_path);
				if (check_subfolders || (cnd->expanded && cnd->version != fd->version))
					{
					vdtree_populate_path_by_iter(vd, &child, FALSE, target_fd);
					}

				g_autofree gchar *display_name = vd_display_name(fd);
				gtk_tree_store_set(GTK_TREE_STORE(store), &child, DIR_COLUMN_NAME, display_name, -1);

				g_autofree gchar *link = vd_is_collection(fd) ? g_strdup(fd->path) : nullptr;
				if (!link && islink(fd->path))
					{
					link = realpath(fd->path, nullptr);
					}

				gtk_tree_store_set(GTK_TREE_STORE(store), &child, DIR_COLUMN_LINK, link, -1);

				cnd->version = fd->version;
				old = g_list_remove(old, cnd);
				file_data_unref(fd);
				}
			else
				{
				vdtree_add_by_data(vd, fd, iter);
				}
			}
		}

	work = old;
	while (work)
		{
		auto cnd = static_cast<NodeData *>(work->data);
		work = work->next;

		if (vd->click_fd == cnd->fd) vd->click_fd = nullptr;
		if (vd->drop_fd == cnd->fd) vd->drop_fd = nullptr;

		if (vdtree_find_iter_by_data(vd, iter, cnd, &child))
			{
			gtk_tree_store_remove(GTK_TREE_STORE(store), &child);
			vdtree_node_free(cnd);
			}
		}

	g_list_free(old);
	g_list_free(list);

	vdtree_busy_pop(vd);

	nd->expanded = TRUE;
	nd->last_update = current_time;

	return TRUE;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

FileData *vdtree_populate_path(ViewDir *vd, FileData *target_fd, gboolean expand, gboolean force)
{
	if (!target_fd) return nullptr;

	vdtree_busy_push(vd);

	g_autolist(PathData) list = parts_list(target_fd->path, vd);

	for (GList *work = list; work; work = work->next)
		{
		auto pd = static_cast<PathData *>(work->data);
		if (pd->node == nullptr)
			{
			if (work == list)
				{
				/* should not happen */
				log_printf("vdtree warning, root node not found\n");
				vdtree_busy_pop(vd);
				return nullptr;
				}

			auto *parent_pd = static_cast<PathData *>(work->prev->data);
			GtkTreeIter parent_iter;
			GtkTreeIter iter;
			NodeData *nd;

			if (!vd_find_row(vd, parent_pd->node, &parent_iter) ||
			    !vdtree_populate_path_by_iter(vd, &parent_iter, force, target_fd) ||
			    (nd = vdtree_find_iter_by_name(vd, &parent_iter, pd->name, &iter)) == nullptr)
				{
				log_printf("vdtree warning, aborted at %s\n", parent_pd->name);
				vdtree_busy_pop(vd);
				return nullptr;
				}

			pd->node = nd->fd;

			if (pd->node)
				{
				if (expand)
					{
					vdtree_expand_by_iter(vd, &parent_iter, TRUE);
					vdtree_expand_by_iter(vd, &iter, TRUE);
					}
				vdtree_populate_path_by_iter(vd, &iter, force, target_fd);
				}
			}
		else
			{
			GtkTreeIter iter;

			if (vd_find_row(vd, pd->node, &iter))
				{
				if (expand)
					{
					vdtree_expand_by_iter(vd, &iter, TRUE);
					}
				vdtree_populate_path_by_iter(vd, &iter, force, target_fd);
				}
			}
		}

	FileData *fd = nullptr;

	if (list)
		{
		GList *last = g_list_last(list);
		auto *pd = static_cast<PathData *>(last->data);
		fd = pd->node;
		}

	vdtree_busy_pop(vd);

	return fd;
}

/*
 *----------------------------------------------------------------------------
 * access
 *----------------------------------------------------------------------------
 */

static gboolean selection_is_ok = FALSE;

static gboolean vdtree_select_cb(GtkTreeSelection *, GtkTreeModel *, GtkTreePath *, gboolean, gpointer)
{
	return selection_is_ok;
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
gboolean vdtree_set_fd(ViewDir *vd, FileData *dir_fd)
{
	FileData *fd;
	GtkTreeIter iter;

	if (!dir_fd) return FALSE;
	if (vd->dir_fd == dir_fd) return TRUE;

	vd->dir_fd.reset(dir_fd);

	fd = vdtree_populate_path(vd, vd->dir_fd, TRUE, FALSE);
	/* A recently populated ancestor may still omit the new target's hidden path. */
	if (!fd) fd = vdtree_populate_path(vd, vd->dir_fd, TRUE, TRUE);

	if (!fd) return FALSE;

	if (vd_find_row(vd, fd, &iter))
		{
		GtkTreeModel *store;
		GtkTreeSelection *selection;

		store = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));

		selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vd->view));

		/* hack, such that selection is only allowed to be changed from here */
		selection_is_ok = TRUE;
		gtk_tree_selection_select_iter(selection, &iter);
		selection_is_ok = FALSE;

		g_autoptr(GtkTreePath) tpath = gtk_tree_model_get_path(store, &iter);
		g_autoptr(GtkTreePath) old_tpath = nullptr;
		gtk_tree_view_get_cursor(GTK_TREE_VIEW(vd->view), &old_tpath, nullptr);
		if (!old_tpath || gtk_tree_path_compare(tpath, old_tpath) != 0)
			{
			/* setting the cursor scrolls the view; do not do that unless it is necessary */
			gtk_tree_view_set_cursor(GTK_TREE_VIEW(vd->view), tpath, nullptr, FALSE);

			/* gtk_tree_view_set_cursor scrolls the window itself, but it sometimes
			   does not work (switch from dir_list to dir_tree) */
			tree_view_row_make_visible(GTK_TREE_VIEW(vd->view), &iter, TRUE);
			}
		}

	return TRUE;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void vdtree_refresh(ViewDir *vd)
{
	vdtree_populate_path(vd, vd->dir_fd, FALSE, TRUE);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void vdtree_set_collection(ViewDir *vd, const gchar *path)
{
	struct CollectionIconData
	{
		ViewDir *vd;
		const gchar *path;
	};
	CollectionIconData data{vd, path};
	GtkTreeModel *model = gtk_tree_view_get_model(GTK_TREE_VIEW(vd->view));
	gtk_tree_model_foreach(model, +[](GtkTreeModel *model, GtkTreePath *, GtkTreeIter *iter, gpointer user_data)
		{
		auto *data = static_cast<CollectionIconData *>(user_data);
		NodeData *nd = nullptr;
		gtk_tree_model_get(model, iter, DIR_COLUMN_POINTER, &nd, -1);
		if (nd && vd_is_collection(nd->fd))
			{
			GIcon *icon = g_strcmp0(nd->fd->path, data->path) == 0 ? data->vd->pf->open : data->vd->pf->collection;
			gtk_tree_store_set(GTK_TREE_STORE(model), iter, DIR_COLUMN_ICON, icon, -1);
			}
		return FALSE;
		}, &data);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *----------------------------------------------------------------------------
 * callbacks
 *----------------------------------------------------------------------------
 */

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
gboolean vdtree_press_key_cb(GtkWidget *widget, guint keyval, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);
	GtkTreeIter iter;
	FileData *fd = nullptr;

	g_autoptr(GtkTreePath) tpath = nullptr;
	gtk_tree_view_get_cursor(GTK_TREE_VIEW(vd->view), &tpath, nullptr);
	if (tpath)
		{
		GtkTreeModel *store;
		NodeData *nd;

		store = gtk_tree_view_get_model(GTK_TREE_VIEW(widget));
		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, DIR_COLUMN_POINTER, &nd, -1);

		fd = (nd) ? nd->fd : nullptr;
		}

	switch (keyval)
		{
		case GDK_KEY_Menu:
			vd->click_fd = fd;
			vd_color_set(vd, vd->click_fd, TRUE);

			vd_pop_menu(vd, vd->click_fd);

			return TRUE;
			break;
		case GDK_KEY_plus:
		case GDK_KEY_Right:
		case GDK_KEY_KP_Add:
			if (fd)
				{
				vdtree_populate_path_by_iter(vd, &iter, FALSE, vd->dir_fd);

				if (islink(fd->path))
					{
					vdtree_icon_set_by_iter(vd, &iter, vd->pf->link);
					}
				else
					{
					vdtree_icon_set_by_iter(vd, &iter, vd->pf->open);
					}
				}
			break;
		default:
			break;
		}

	return FALSE;
}

static bool vdtree_clicked_on_expander(GtkTreeView *treeview, GtkTreePath *tpath,
                                       GtkTreeViewColumn *column, gint x, gint, bool &left_of_expander)
{
	if (column != gtk_tree_view_get_expander_column(treeview)) return false;

	const int depth = gtk_tree_path_get_depth(tpath);

	/* GTK4 no longer exposes these old GtkTreeView style properties. Use a
	 * small fixed hit area that matches the current folder icon scale. */
	constexpr int exp_width = 20;

	if (x > depth * exp_width) return false;

	left_of_expander = !(x >= (depth - 1) * exp_width);
	return true;
}

bool vdtree_press_cb(ViewDir *vd, GtkWidget *widget, guint button, gdouble x, gdouble y)
{
	NodeData *nd = nullptr;

	GtkTreeViewColumn *column;
	if (g_autoptr(GtkTreePath) tpath = nullptr;
	    gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(widget), x, y,
	                                  &tpath, &column, nullptr, nullptr))
		{
		GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(widget));
		GtkTreeIter iter;

		gtk_tree_model_get_iter(store, &iter, tpath);
		gtk_tree_model_get(store, &iter, DIR_COLUMN_POINTER, &nd, -1);
		gtk_tree_view_set_cursor(GTK_TREE_VIEW(widget), tpath, nullptr, FALSE);

		bool left_of_expander;
		if (vdtree_clicked_on_expander(GTK_TREE_VIEW(widget), tpath, column,
		                               x, y, left_of_expander))
			{
			vd->click_fd = nullptr;

			/* clicking this region should automatically reveal an expander, if necessary
			 * treeview bug: the expander will not expand until a button_motion_event highlights it.
			 */
			if (button == GDK_BUTTON_PRIMARY &&
			    !left_of_expander &&
			    !gtk_tree_view_row_expanded(GTK_TREE_VIEW(vd->view), tpath))
				{
				vdtree_populate_path_by_iter(vd, &iter, FALSE, vd->dir_fd);

				FileData *fd = nd ? nd->fd : nullptr;
				if (fd && islink(fd->path))
					{
					vdtree_icon_set_by_iter(vd, &iter, vd->pf->link);
					}
				else
					{
					vdtree_icon_set_by_iter(vd, &iter, vd->pf->open);
					}
				}

			return false;
			}
		}

	vd->click_fd = (nd) ? nd->fd : nullptr;
	vd_color_set(vd, vd->click_fd, TRUE);

	return button != GDK_BUTTON_PRIMARY;
}

static void vdtree_update_row(ViewDir *vd, GtkTreeView *treeview, GtkTreeIter *iter, GtkTreePath *tpath, GIcon *icon)
{
	const gboolean check_subfolders = options->tree_descend_subdirs && gtk_tree_view_row_expanded(treeview, tpath);
	vdtree_populate_path_by_iter(vd, iter, check_subfolders, nullptr);

	GtkTreeModel *store = gtk_tree_view_get_model(treeview);
	gtk_tree_model_get_iter(store, iter, tpath);

	NodeData *nd = nullptr;
	gtk_tree_model_get(store, iter, DIR_COLUMN_POINTER, &nd, -1);

	FileData *fd = nd ? nd->fd : nullptr;
	if (fd && islink(fd->path))
		{
		icon = vd->pf->link;
		}

	vdtree_icon_set_by_iter(vd, iter, icon);
}

static void vdtree_row_expanded(GtkTreeView *treeview, GtkTreeIter *iter, GtkTreePath *tpath, gpointer data)
{
	gtk_tree_view_set_tooltip_column(treeview, DIR_COLUMN_LINK);

	auto *vd = static_cast<ViewDir *>(data);
	vdtree_update_row(vd, treeview, iter, tpath, vd->pf->open);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

static void vdtree_row_collapsed(GtkTreeView *treeview, GtkTreeIter *iter, GtkTreePath *tpath, gpointer data)
{
	auto *vd = static_cast<ViewDir *>(data);
	vdtree_update_row(vd, treeview, iter, tpath, vd->pf->close);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static gint vdtree_sort_cb(GtkTreeModel *store, GtkTreeIter *a, GtkTreeIter *b, gpointer data)
{
	NodeData *nda;
	NodeData *ndb;
	auto vd = static_cast<ViewDir *>(data);

	gtk_tree_model_get(store, a, DIR_COLUMN_POINTER, &nda, -1);
	gtk_tree_model_get(store, b, DIR_COLUMN_POINTER, &ndb, -1);

	if (!nda->fd && !ndb->fd) return 0;
	if (!nda->fd) return 1;
	if (!ndb->fd) return -1;

	if (vd->layout->options.dir_view_list_sort.method == SORT_NUMBER)
		{
		if (vd->layout->options.dir_view_list_sort.case_sensitive)
			{
			return strcmp(nda->fd->collate_key_name_natural, ndb->fd->collate_key_name_natural);
			}

		return strcmp(nda->fd->collate_key_name_nocase_natural, ndb->fd->collate_key_name_nocase_natural);
		}

	if (vd->layout->options.dir_view_list_sort.method == SORT_TIME)
		{
		if (nda->fd->date < ndb->fd->date) return -1;
		if (nda->fd->date > ndb->fd->date) return 1;
		return 0;
		}

	if (vd->layout->options.dir_view_list_sort.case_sensitive)
		{
		return strcmp(nda->fd->collate_key_name, ndb->fd->collate_key_name);
		}

	return strcmp(nda->fd->collate_key_name_nocase, ndb->fd->collate_key_name_nocase);
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

/*
 *----------------------------------------------------------------------------
 * core
 *----------------------------------------------------------------------------
 */

static void vdtree_setup_root(ViewDir *vd)
{
	const gchar *path = G_DIR_SEPARATOR_S;
	FileData *fd;


	fd = file_data_new_dir(path);
	vdtree_add_by_data(vd, fd, nullptr);

	vdtree_expand_by_data(vd, fd, TRUE);
	vdtree_populate_path(vd, fd, FALSE, FALSE);
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
static gboolean vdtree_destroy_node_cb(GtkTreeModel *store, GtkTreePath *, GtkTreeIter *iter, gpointer)
{
	NodeData *nd;

	gtk_tree_model_get(store, iter, DIR_COLUMN_POINTER, &nd, -1);
	vdtree_node_free(nd);

	return FALSE;
}

void vdtree_destroy_cb(GtkWidget *widget, gpointer data)
{
	auto vd = static_cast<ViewDir *>(data);

	vdtree_dnd_drop_expand_cancel(vd);
	vd_dnd_drop_scroll_cancel(vd);
	widget_auto_scroll_stop(widget);

	GtkTreeModel *store = gtk_tree_view_get_model(GTK_TREE_VIEW(widget));
	gtk_tree_model_foreach(store, vdtree_destroy_node_cb, vd);
}

ViewDir *vdtree_new(ViewDir *vd)
{
	GtkTreeStore *store;
	GtkTreeSelection *selection;
	GtkTreeViewColumn *column;
	GtkCellRenderer *renderer;

	vd->info = g_new0(ViewDirInfoTree, 1);

	vd->type = DIRVIEW_TREE;

	vd->dnd_drop_leave_func = vdtree_dnd_drop_expand_cancel;
	vd->dnd_drop_update_func = vdtree_dnd_drop_expand;

	store = gtk_tree_store_new(6, G_TYPE_POINTER, G_TYPE_ICON, G_TYPE_STRING, G_TYPE_INT, G_TYPE_STRING, G_TYPE_STRING);
	vd->view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store));
	g_object_unref(store);

	gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(vd->view), FALSE);
	gtk_tree_view_set_enable_search(GTK_TREE_VIEW(vd->view), FALSE);
	gtk_tree_sortable_set_default_sort_func(GTK_TREE_SORTABLE(store), vdtree_sort_cb, vd, nullptr);
	gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(store),
					     GTK_TREE_SORTABLE_DEFAULT_SORT_COLUMN_ID, GTK_SORT_ASCENDING);

	selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(vd->view));
	gtk_tree_selection_set_mode(selection, GTK_SELECTION_SINGLE);
	gtk_tree_selection_set_select_function(selection, vdtree_select_cb, vd, nullptr);

	column = gtk_tree_view_column_new();
	gtk_tree_view_column_set_sizing(column, GTK_TREE_VIEW_COLUMN_GROW_ONLY);

	renderer = gtk_cell_renderer_pixbuf_new();
	gtk_tree_view_column_pack_start(column, renderer, FALSE);
	gtk_tree_view_column_add_attribute(column, renderer, "gicon", DIR_COLUMN_ICON);
	gtk_tree_view_column_set_cell_data_func(column, renderer, vd_color_cb, vd, nullptr);

	renderer = gtk_cell_renderer_text_new();
	gtk_tree_view_column_pack_start(column, renderer, TRUE);
	gtk_tree_view_column_add_attribute(column, renderer, "text", DIR_COLUMN_NAME);
	gtk_tree_view_column_set_cell_data_func(column, renderer, vd_color_cb, vd, nullptr);

	gtk_tree_view_append_column(GTK_TREE_VIEW(vd->view), column);

	gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(vd->view), DIR_COLUMN_LINK);

	vdtree_setup_root(vd);

	g_signal_connect(G_OBJECT(vd->view), "row-expanded",
	                 G_CALLBACK(vdtree_row_expanded), vd);
	g_signal_connect(G_OBJECT(vd->view), "row-collapsed",
	                 G_CALLBACK(vdtree_row_collapsed), vd);

	return vd;
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
