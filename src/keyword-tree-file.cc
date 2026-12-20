/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "keyword-tree-file.h"

#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gio/gio.h>
#include <gtk/gtk.h>

#include "intl.h"
#include "layout-util.h"
#include "metadata.h"
#include "options.h"
#include "pixbuf-util.h"
#include "rcfile.h"
#include "ui-utildlg.h"

namespace
{
struct Node
{
	std::string name;
	std::string kw = "true";
	std::string mark;
	int parent = -1;
};

struct Document
{
	std::vector<Node> nodes;
	std::vector<int> parents;
	bool root = false;
	std::string source;
	std::set<std::pair<int, std::string>> siblings;
};

std::string baseline;
std::string saved_contents;
std::string active_path;
GFileMonitor *monitor;
guint reload_id;
bool blocked;
bool warned;

std::string state()
{
	g_autoptr(GString) text = g_string_new(nullptr);
	RcString rc{text, 0};
	keyword_tree_write_config(rc);
	return text->str;
}

void invalid(GError **error)
{
	g_set_error_literal(error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT,
	                    _("Not a valid Geeqie keyword-tree file."));
}

void start(GMarkupParseContext *, const gchar *element, const gchar **names, const gchar **values, gpointer data, GError **error)
{
	auto *doc = static_cast<Document *>(data);
	if (doc->parents.empty())
		{
		if (doc->root || strcmp(element, "keyword_tree") != 0 || *names)
			{
			invalid(error);
			return;
			}
		doc->root = true;
		doc->parents.push_back(-1);
		return;
		}
	if (strcmp(element, "keyword") != 0 || doc->parents.size() > 128)
		{
		invalid(error);
		return;
		}
	Node node;
	node.parent = doc->parents.back();
	for (; *names; ++names, ++values)
		{
		if (strcmp(*names, "name") == 0) node.name = *values;
		else if (strcmp(*names, "kw") == 0) node.kw = *values;
		else if (strcmp(*names, "mark") == 0) node.mark = *values;
		else
			{
			invalid(error);
			return;
			}
		}
	if (node.name.empty() || (node.kw != "true" && node.kw != "false") ||
	    (!node.mark.empty() && (node.mark.size() != 1 || node.mark[0] < '0' || node.mark[0] > '9')))
		{
		invalid(error);
		return;
		}
	// Duplicate siblings cannot be represented faithfully by the keyword model.
	if (!doc->siblings.emplace(node.parent, node.name).second)
		{
		invalid(error);
		return;
		}
	doc->parents.push_back(doc->nodes.size());
	doc->nodes.push_back(std::move(node));
}

void end(GMarkupParseContext *, const gchar *, gpointer data, GError **)
{
	static_cast<Document *>(data)->parents.pop_back();
}

void text(GMarkupParseContext *, const gchar *value, gsize length, gpointer, GError **error)
{
	for (gsize i = 0; i < length; ++i)
		{
		if (!g_ascii_isspace(value[i]))
			{
			invalid(error);
			return;
			}
		}
}

bool parse(const gchar *contents, gsize length, Document &doc, GError **error)
{
	if (length > 8 * 1024 * 1024)
		{
		invalid(error);
		return false;
		}
	const GMarkupParser parser{start, end, text, nullptr, nullptr};
	g_autoptr(GMarkupParseContext) context = g_markup_parse_context_new(&parser, G_MARKUP_DEFAULT_FLAGS, &doc, nullptr);
	if (!g_markup_parse_context_parse(context, contents, length, error) ||
	    !g_markup_parse_context_end_parse(context, error)) return false;
	if (!doc.root)
		{
		invalid(error);
		return false;
		}
	return true;
}

// Retained GtkTreeView APIs pending migration to GTK list models.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
void apply(const Document &doc)
{
	const KeywordTreeAutosaveBlock block;
	auto *tree = keyword_tree_get_or_new();
	keyword_tree_disconnect_marks();
	GtkTreeIter iter;
	while (gtk_tree_model_get_iter_first(GTK_TREE_MODEL(tree), &iter)) keyword_delete(tree, &iter);
	std::vector<GtkTreeIter> iters;
	iters.reserve(doc.nodes.size());
	for (const auto &node : doc.nodes)
		{
		GtkTreeIter child;
		gtk_tree_store_append(tree, &child, node.parent < 0 ? nullptr : &iters[node.parent]);
		keyword_set(tree, &child, node.name.c_str(), node.kw == "true");
		if (!node.mark.empty())
			{
			const int mark = node.mark[0] == '0' ? 9 : node.mark[0] - '1';
			meta_data_connect_mark_with_keyword(GTK_TREE_MODEL(tree), &child, mark);
			}
		iters.push_back(child);
		}
}
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

void warn(const gchar *detail)
{
	if (warned) return;
	warned = true;
	g_autofree gchar *message = g_strdup_printf(_("%s\n\nThe current keyword tree is retained locally in geeqierc.xml. The external file has not been overwritten. To reload it, clear its path in Preferences → Keywords, save, then select it again. To keep your local tree separately, select a new file path."), detail);
	warning_dialog(_("External keyword tree unavailable or changed"), message, GQ_ICON_DIALOG_WARNING, nullptr);
}

bool read(GFile *file, Document &doc, std::string &etag, GError **error)
{
	g_autofree gchar *contents = nullptr;
	g_autofree gchar *value = nullptr;
	gsize length = 0;
	if (!g_file_load_contents(file, nullptr, &contents, &length, &value, error) || !parse(contents, length, doc, error)) return false;
	doc.source.assign(contents, length);
	etag = value ? value : "";
	return true;
}

gboolean reload(gpointer)
{
	reload_id = 0;
	DEBUG_LOG(DebugCategory::CONFIG, 2, "Reloading external keyword tree"); // NOTRANSLATE: Developer diagnostic.
	g_autoptr(GFile) file = g_file_new_for_path(active_path.c_str());
	g_autoptr(GError) error = nullptr;
	Document doc;
	std::string etag;
	if (!read(file, doc, etag, &error))
		{
		blocked = true;
		warn(error->message);
		return G_SOURCE_REMOVE;
		}
	DEBUG_LOG(DebugCategory::CONFIG, 2, "Keyword-tree contents changed=%d, local edits=%d", doc.source != saved_contents, state() != baseline); // NOTRANSLATE: Developer diagnostic.
	// Replacements can share a timestamp-based ETag. Compare the bytes as well.
	if (doc.source == saved_contents && !blocked)
		{
		return G_SOURCE_REMOVE;
		}
	if (options->keyword_tree_file_pending || state() != baseline)
		{
		blocked = true;
		options->keyword_tree_file_pending = TRUE;
		layout_editors_reload_finish();
		save_options(options);
		warn(_("There are unsynchronized local keyword-tree edits. Choose which version to keep before reloading the external file."));
		return G_SOURCE_REMOVE;
		}
	apply(doc);
	baseline = state();
	saved_contents = doc.source;
	options->keyword_tree_file_pending = FALSE;
	blocked = false;
	warned = false;
	// Finish editor discovery before saving, just as keyword-tree autosave does.
	layout_editors_reload_finish();
	// Persist the newly loaded tree as the local recovery copy.
	save_options(options);
	return G_SOURCE_REMOVE;
}

void file_changed(GFileMonitor *, GFile *file, GFile *other, [[maybe_unused]] GFileMonitorEvent event, gpointer)
{
	g_autoptr(GFile) target = g_file_new_for_path(active_path.c_str());
	if (!g_file_equal(target, file) && (!other || !g_file_equal(target, other))) return;
	DEBUG_LOG(DebugCategory::CONFIG, 2, "Keyword-tree directory event %d", event); // NOTRANSLATE: Developer diagnostic.
	g_clear_handle_id(&reload_id, g_source_remove);
	reload_id = g_timeout_add(300, reload, nullptr);
}

void watch()
{
	g_autoptr(GFile) file = g_file_new_for_path(active_path.c_str());
	g_autoptr(GFile) parent = g_file_get_parent(file);
	if (!parent) return;
	g_autoptr(GError) error = nullptr;
	monitor = g_file_monitor_directory(parent, G_FILE_MONITOR_WATCH_MOVES, nullptr, &error);
	if (!monitor)
		{
		warn(error->message);
		return;
		}
	g_signal_connect(monitor, "changed", G_CALLBACK(file_changed), nullptr);
}
}

void keyword_tree_file_stop()
{
	g_clear_handle_id(&reload_id, g_source_remove);
	if (monitor) g_file_monitor_cancel(monitor);
	g_clear_object(&monitor);
}

bool keyword_tree_file_select(const char *path, GError **error)
{
	if (!path || !*path)
		{
		keyword_tree_file_stop();
		active_path.clear();
		g_clear_pointer(&options->keyword_tree_file, g_free);
		options->keyword_tree_file_pending = FALSE;
		return true;
		}
	if (!g_path_is_absolute(path))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Choose an absolute file path."));
		return false;
		}
	g_autoptr(GFile) file = g_file_new_for_path(path);
	Document doc;
	std::string etag;
	g_autoptr(GError) read_error = nullptr;
	if (read(file, doc, etag, &read_error)) apply(doc);
	else if (g_error_matches(read_error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
		{
		// Exclusive creation prevents accidentally replacing another user's tree.
		const std::string contents = state();
		Document exported;
		if (!parse(contents.data(), contents.size(), exported, error)) return false;
		g_autoptr(GFileOutputStream) output = g_file_create(file, G_FILE_CREATE_PRIVATE, nullptr, error);
		if (!output) return false;
		if (!g_output_stream_write_all(G_OUTPUT_STREAM(output), contents.data(), contents.size(), nullptr, nullptr, error) ||
		    !g_output_stream_close(G_OUTPUT_STREAM(output), nullptr, error))
			{
			g_output_stream_close(G_OUTPUT_STREAM(output), nullptr, nullptr);
			g_file_delete(file, nullptr, nullptr);
			return false;
			}
		if (!read(file, doc, etag, error)) return false;
		}
	else
		{
		g_propagate_error(error, g_steal_pointer(&read_error));
		return false;
		}
	keyword_tree_file_stop();
	active_path = path;
	g_free(options->keyword_tree_file);
	options->keyword_tree_file = g_strdup(active_path.c_str());
	baseline = state();
	saved_contents = doc.source;
	options->keyword_tree_file_pending = FALSE;
	blocked = false;
	warned = false;
	watch();
	return true;
}

void keyword_tree_file_init()
{
	keyword_tree_file_stop();
	active_path = options->keyword_tree_file ? options->keyword_tree_file : "";
	if (active_path.empty()) return;
	baseline = state();
	saved_contents.clear();
	blocked = false;
	warned = false;
	reload(nullptr);
	watch();
}

void keyword_tree_file_save()
{
	if (active_path.empty()) return;
	const std::string contents = state();
	if (blocked)
		{
		if (contents != baseline) options->keyword_tree_file_pending = TRUE;
		return;
		}
	if (contents == baseline) return;
	g_autoptr(GFile) file = g_file_new_for_path(active_path.c_str());
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *etag = nullptr;
	// Check existence too: replace_contents() would recreate a deleted file.
	Document doc;
	std::string observed;
	if (!read(file, doc, observed, &error) || doc.source != saved_contents || observed.empty())
		{
		blocked = true;
		options->keyword_tree_file_pending = TRUE;
		warn(error ? error->message : _("The external keyword-tree file changed."));
		return;
		}
	if (!g_file_replace_contents(file, contents.data(), contents.size(), observed.c_str(), FALSE,
	                             G_FILE_CREATE_PRIVATE, &etag, nullptr, &error))
		{
		blocked = true;
		options->keyword_tree_file_pending = TRUE;
		warn(error->message);
		return;
		}
	baseline = contents;
	saved_contents = contents;
	options->keyword_tree_file_pending = FALSE;
}
