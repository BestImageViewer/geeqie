/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "path-availability.h"

#include <memory>

#include <gio/gio.h>

#include "ui-fileops.h"

namespace
{

constexpr const char request_key[] = "path-availability-request"; // NOTRANSLATE: Object data key.

struct AvailabilityRequest
{
	GWeakRef widget;
	PathAvailabilityKind kind = PathAvailabilityKind::ANY;
	GCancellable *cancellable = g_cancellable_new();
	std::function<void(GtkWidget *, bool)> callback;

	AvailabilityRequest(GtkWidget *target, const std::function<void(GtkWidget *, bool)> &complete)
		: callback(complete)
		{
		g_weak_ref_init(&widget, target);
		}
	~AvailabilityRequest()
		{
		g_weak_ref_clear(&widget);
		g_object_unref(cancellable);
		}
};

void availability_ready(GObject *source, GAsyncResult *result, gpointer data)
{
	auto request = std::unique_ptr<AvailabilityRequest>(static_cast<AvailabilityRequest *>(data));
	g_autoptr(GFileInfo) info = g_file_query_info_finish(G_FILE(source), result, nullptr);
	g_autoptr(GObject) target = G_OBJECT(g_weak_ref_get(&request->widget));
	if (!target || g_cancellable_is_cancelled(request->cancellable)) return;
	const GFileType type = info ? g_file_info_get_file_type(info) : G_FILE_TYPE_UNKNOWN;
	const bool available = (type == G_FILE_TYPE_DIRECTORY && request->kind != PathAvailabilityKind::REGULAR_FILE) ||
	                       (type == G_FILE_TYPE_REGULAR && request->kind != PathAvailabilityKind::DIRECTORY);
	request->callback(GTK_WIDGET(target), available);
}

} // namespace

void path_availability_check(GtkWidget *widget, const char *path,
                             const std::function<void(GtkWidget *, bool)> &callback, PathAvailabilityKind kind)
{
	auto request = std::make_unique<AvailabilityRequest>(widget, callback);
	request->kind = kind;
	g_object_set_data_full(G_OBJECT(widget), request_key, g_object_ref(request->cancellable),
	                      +[](gpointer data)
		{
		auto *cancellable = G_CANCELLABLE(data);
		g_cancellable_cancel(cancellable);
		g_object_unref(cancellable);
		});
	g_autofree gchar *filename = path_from_utf8(path);
	g_autoptr(GFile) file = g_file_new_for_path(filename);
	auto *cancellable = request->cancellable;
	g_file_query_info_async(file, G_FILE_ATTRIBUTE_STANDARD_TYPE, G_FILE_QUERY_INFO_NONE,
	                        G_PRIORITY_DEFAULT, cancellable, availability_ready, request.release());
}

void path_availability_cancel(GtkWidget *widget)
{
	g_object_set_data(G_OBJECT(widget), request_key, nullptr);
}
