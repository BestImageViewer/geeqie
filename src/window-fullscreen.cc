/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-fullscreen.cc
 * @brief Cover a monitor with a window without making it fullscreen.
 */

#include "window-fullscreen.h"

#ifdef GDK_WINDOWING_MACOS
#include <gdk/macos/gdkmacos.h>

#include "window-fullscreen-macos.h"
#endif

namespace
{

#ifdef GDK_WINDOWING_MACOS
/** Object data key of the size of a covering window, as a CoverSize. */
constexpr const gchar *COVER_SIZE_KEY = "window-fullscreen-cover-size";

struct CoverSize
{
	gint width;
	gint height;
};

/**
 * @brief Keeps a covering window at the size of what it covers.
 *
 * GDK limits windows to the work area of their monitor, which does not
 * change when the menu bar and the Dock are hidden. This handler runs after
 * the one of GtkWindow.
 */
void cover_compute_size_cb(GdkToplevel *, GdkToplevelSize *size, gpointer data)
{
	const auto *cover_size = static_cast<const CoverSize *>(g_object_get_data(G_OBJECT(data), COVER_SIZE_KEY));
	if (!cover_size) return;

	gdk_toplevel_size_set_size(size, cover_size->width, cover_size->height);
}

gpointer window_get_native(GtkWindow *window)
{
	if (!window || !gtk_widget_get_realized(GTK_WIDGET(window))) return nullptr;

	GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
	if (!GDK_IS_MACOS_SURFACE(surface)) return nullptr;

	return gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface));
}

GdkRectangle monitors_bounds(GdkDisplay *display)
{
	GdkRectangle bounds{};
	GListModel *monitors = gdk_display_get_monitors(display);

	for (guint i = 0; i < g_list_model_get_n_items(monitors); i++)
		{
		g_autoptr(GdkMonitor) monitor = GDK_MONITOR(g_list_model_get_item(monitors, i));
		GdkRectangle geometry;
		gdk_monitor_get_geometry(monitor, &geometry);

		if (i == 0)
			{
			bounds = geometry;
			}
		else
			{
			gdk_rectangle_union(&bounds, &geometry, &bounds);
			}
		}

	return bounds;
}
#endif

} // namespace

/**
 * @brief Check whether windows on the display of a widget can cover a monitor.
 * @param widget A widget on the display
 * @return Whether window_fullscreen_cover() is supported; where it is not,
 * use gtk_window_fullscreen()
 */
bool window_fullscreen_cover_supported(GtkWidget *widget)
{
#ifdef GDK_WINDOWING_MACOS
	return GDK_IS_MACOS_DISPLAY(gtk_widget_get_display(widget));
#else
	(void)widget;
	return false;
#endif
}

/**
 * @brief Prepare a window to cover a monitor.
 * @param window The window, which must be realized but not yet shown
 *
 * The window will be shown in the current space, also when that is the
 * space of a fullscreen window.
 */
void window_fullscreen_cover_prepare(GtkWindow *window)
{
#ifdef GDK_WINDOWING_MACOS
	window_fullscreen_macos_prepare(window_get_native(window));
#else
	(void)window;
#endif
}

/**
 * @brief Let a shown window cover a monitor.
 * @param window The window, prepared with window_fullscreen_cover_prepare()
 * @param monitor The monitor
 * @return Whether the window covers the monitor
 *
 * The menu bar and the Dock are hidden until window_fullscreen_uncover().
 * On displays with a camera housing, the strip next to it is covered in
 * black and the window is placed below it.
 */
bool window_fullscreen_cover(GtkWindow *window, GdkMonitor *monitor)
{
#ifdef GDK_WINDOWING_MACOS
	gpointer native_window = window_get_native(window);
	if (!native_window || !monitor) return false;

	GdkRectangle geometry;
	gdk_monitor_get_geometry(monitor, &geometry);

	auto *cover_size = g_new0(CoverSize, 1);
	if (!window_fullscreen_macos_cover(native_window, geometry, monitors_bounds(gdk_monitor_get_display(monitor)),
	                                   cover_size->width, cover_size->height))
		{
		g_free(cover_size);
		return false;
		}

	g_object_set_data_full(G_OBJECT(window), COVER_SIZE_KEY, cover_size, g_free);
	g_signal_connect(gtk_native_get_surface(GTK_NATIVE(window)), "compute-size",
	                 G_CALLBACK(cover_compute_size_cb), window);
	gtk_widget_queue_resize(GTK_WIDGET(window));

	return true;
#else
	(void)window;
	(void)monitor;
	return false;
#endif
}

/**
 * @brief Undo window_fullscreen_cover_prepare() and window_fullscreen_cover().
 * @param window The window
 *
 * Call it before the window is destroyed, or when window_fullscreen_cover()
 * fails, after which the window can be made fullscreen instead.
 */
void window_fullscreen_uncover(GtkWindow *window)
{
#ifdef GDK_WINDOWING_MACOS
	if (gtk_widget_get_realized(GTK_WIDGET(window)))
		{
		g_signal_handlers_disconnect_by_func(gtk_native_get_surface(GTK_NATIVE(window)),
		                                     reinterpret_cast<gpointer>(cover_compute_size_cb), window);
		}
	g_object_set_data(G_OBJECT(window), COVER_SIZE_KEY, nullptr);

	window_fullscreen_macos_uncover(window_get_native(window));
#else
	(void)window;
#endif
}

/**
 * @brief Hide the mouse cursor until the mouse moves.
 *
 * GDK applies the cursor of a window only once the pointer has entered it,
 * which a covering window resized under a still pointer does not notice.
 */
void window_fullscreen_cover_hide_cursor()
{
#ifdef GDK_WINDOWING_MACOS
	window_fullscreen_macos_hide_cursor();
#endif
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
