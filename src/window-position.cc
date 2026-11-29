/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-position.cc
 * @brief Read and restore the screen position of toplevel windows.
 */

#include "window-position.h"

#ifdef GDK_WINDOWING_MACOS
#include <gdk/macos/gdkmacos.h>

#include "window-position-macos.h"
#endif

namespace
{

GdkSurface *window_get_surface(GtkWindow *window)
{
	if (!window || !gtk_widget_get_realized(GTK_WIDGET(window))) return nullptr;

	return gtk_native_get_surface(GTK_NATIVE(window));
}

} // namespace

/**
 * @brief Check whether window positions can be read and restored.
 * @return Whether the windowing system of the default display is supported
 */
bool window_position_supported()
{
#ifdef GDK_WINDOWING_MACOS
	return GDK_IS_MACOS_DISPLAY(gdk_display_get_default());
#else
	return false;
#endif
}

/**
 * @brief Get the current position of a toplevel window.
 * @param window The window, which must be realized
 * @param[out] monitor Identifier of the monitor the window is on, unchanged on failure
 * @param[out] x Left edge relative to the monitor, unchanged on failure
 * @param[out] y Top edge relative to the monitor, unchanged on failure
 * @return Whether the windowing system reported a position
 */
bool window_position_get(GtkWindow *window, [[maybe_unused]] std::string &monitor, [[maybe_unused]] gint &x, [[maybe_unused]] gint &y)
{
	GdkSurface *surface = window_get_surface(window);
	if (!surface) return false;

#ifdef GDK_WINDOWING_MACOS
	if (GDK_IS_MACOS_SURFACE(surface))
		{
		return window_position_macos_get(gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface)), monitor, x, y);
		}
#endif

	return false;
}

/**
 * @brief Move a toplevel window to a position on a monitor.
 * @param window The window, which must be realized
 * @param monitor Identifier of the monitor
 * @param x Left edge relative to the monitor
 * @param y Top edge relative to the monitor
 * @return Whether the window was moved
 *
 * The window is not moved when the monitor is not connected, or when the
 * window's title bar would not be on a connected screen.
 */
bool window_position_set(GtkWindow *window, [[maybe_unused]] const gchar *monitor, [[maybe_unused]] gint x, [[maybe_unused]] gint y)
{
	GdkSurface *surface = window_get_surface(window);
	if (!surface) return false;

#ifdef GDK_WINDOWING_MACOS
	if (GDK_IS_MACOS_SURFACE(surface))
		{
		return window_position_macos_set(gdk_macos_surface_get_native_window(GDK_MACOS_SURFACE(surface)), monitor, x, y);
		}
#endif

	return false;
}

/**
 * @brief Check whether a monitor is connected to the default display.
 * @param monitor Identifier from window_position_get()
 * @return Whether the monitor is connected; false where positions are unsupported
 */
bool window_position_monitor_connected([[maybe_unused]] const gchar *monitor)
{
#ifdef GDK_WINDOWING_MACOS
	if (GDK_IS_MACOS_DISPLAY(gdk_display_get_default()))
		{
		return window_position_macos_monitor_connected(monitor);
		}
#endif

	return false;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
