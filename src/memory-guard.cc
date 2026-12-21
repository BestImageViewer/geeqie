/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "memory-guard.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <string>
#include <vector>

#include <gio/gio.h>

#include "image.h"
#include "intl.h"
#include "main-defines.h"
#include "misc.h"
#include "ui-utildlg.h"
#include "view-file/view-file-thumbnail.h"

namespace
{

struct Operation
{
	std::string name;
	std::function<void()> stop;
	gulong destroy_handler;
};

GMemoryMonitor *monitor = nullptr;
gulong monitor_handler = 0;
GMutex pending_mutex;
guint pending_id = 0;
gint pending_level = 0;
bool enabled = false;
std::atomic<bool> paused{false};
std::map<GtkWidget *, Operation> operations;
GenericDialog *warning = nullptr;

void owner_destroyed(GtkWidget *owner, gpointer)
{
	operations.erase(owner);
}

gboolean handle_warning(gpointer)
{
	g_mutex_lock(&pending_mutex);
	const auto level = static_cast<GMemoryMonitorWarningLevel>(pending_level);
	pending_id = 0;
	pending_level = 0;
	g_mutex_unlock(&pending_mutex);
	DEBUG_LOG(DebugCategory::GENERAL, 1, "Low-memory guard: warning level=%d", level); // NOTRANSLATE: Memory-pressure diagnostic.
	if (level < G_MEMORY_MONITOR_WARNING_LEVEL_CRITICAL)
		{
		image_memory_pressure(level);
		vf_thumbnail_memory_pressure(level);
		return G_SOURCE_REMOVE;
		}
	paused = true;
	log_printf("%s\n", _("Memory is low. Stopping resource-intensive operations and releasing unused caches."));

	// A cancellation callback may destroy its own or another registered window.
	std::vector<GtkWidget *> owners;
	owners.reserve(operations.size());
	for (const auto &entry : operations) owners.push_back(entry.first);
	for (auto *owner : owners)
		{
		const auto found = operations.find(owner);
		if (found == operations.end()) continue;
		const auto stop = found->second.stop;
		DEBUG_LOG(DebugCategory::GENERAL, 1, "Low-memory guard: stopping %s", found->second.name.c_str()); // NOTRANSLATE: Memory-pressure diagnostic.
		stop();
		}
	image_memory_pressure(level);
	vf_thumbnail_memory_pressure(level);

	if (!warning && GTK_IS_APPLICATION(g_application_get_default()))
		{
		auto *application = GTK_APPLICATION(g_application_get_default());
		GtkWindow *parent = gtk_application_get_active_window(application);
		warning = warning_dialog(_("Operations stopped: memory is low"),
		    _("Geeqie stopped resource-intensive operations and released unused caches.\n"
		      "Results already displayed have been kept.\n\n"
		      "Close unused windows or applications before trying again.\n"
		      "Background loading is paused while this warning is open."),
		    GQ_ICON_DIALOG_WARNING, parent ? GTK_WIDGET(parent) : nullptr);
		g_signal_connect(warning->dialog, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer)
			{
			warning = nullptr;
			paused = false;
			}), nullptr);
		}
	return G_SOURCE_REMOVE;
}

void low_memory_warning(GMemoryMonitor *, GMemoryMonitorWarningLevel level, gpointer)
{
	// Always attach a source: warnings from a backend thread must not run GTK there.
	g_mutex_lock(&pending_mutex);
	if (enabled)
		{
		pending_level = std::max(pending_level, static_cast<gint>(level));
		if (!pending_id) pending_id = g_idle_add_full(G_PRIORITY_HIGH, handle_warning, nullptr, nullptr);
		}
	g_mutex_unlock(&pending_mutex);
}

} // namespace

void memory_guard_init()
{
	if (monitor) return;
	monitor = g_memory_monitor_dup_default();
	if (!monitor)
		{
		DEBUG_LOG(DebugCategory::GENERAL, 1, "System memory monitoring is unavailable"); // NOTRANSLATE: Memory-pressure diagnostic.
		return;
		}
	g_mutex_lock(&pending_mutex);
	enabled = true;
	g_mutex_unlock(&pending_mutex);
	monitor_handler = g_signal_connect(monitor, "low-memory-warning", G_CALLBACK(low_memory_warning), nullptr);
}

void memory_guard_shutdown()
{
	g_mutex_lock(&pending_mutex);
	enabled = false;
	g_clear_handle_id(&pending_id, g_source_remove);
	pending_level = 0;
	g_mutex_unlock(&pending_mutex);
	if (monitor_handler) g_signal_handler_disconnect(monitor, monitor_handler);
	monitor_handler = 0;
	g_clear_object(&monitor);
	if (warning) generic_dialog_close(warning);
	for (const auto &entry : operations) g_signal_handler_disconnect(entry.first, entry.second.destroy_handler);
	operations.clear();
	paused = false;
}

void memory_guard_register(GtkWidget *owner, const char *operation, const std::function<void()> &stop)
{
	const auto found = operations.find(owner);
	if (found != operations.end())
		{
		found->second.name = operation;
		found->second.stop = stop;
		return;
		}
	const gulong handler = g_signal_connect(owner, "destroy", G_CALLBACK(owner_destroyed), nullptr);
	operations.emplace(owner, Operation{operation, stop, handler});
}

bool memory_guard_background_paused()
{
	return paused;
}
