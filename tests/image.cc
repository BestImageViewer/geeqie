/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <gtk/gtk.h>

#include "image.h"
#include "options.h"

namespace
{

void drain_events()
{
	while (g_main_context_iteration(nullptr, FALSE)) {}
}

} // namespace

TEST(Image, RendererOutlivingViewIsFreedCleanly)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";
	if (!options) options = conf_options_new();

	GtkWidget *window = gtk_window_new();
	ImageWindow *imd = image_new(FALSE);
	gtk_window_set_child(GTK_WINDOW(window), imd->widget);

	// GTK holds an event target like this while a key press destroys the
	// fullscreen window, so the view is finalized before the renderer.
	GtkWidget *renderer = GTK_WIDGET(g_object_ref(imd->pr));
	const GLogLevelFlags old_fatal = g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
	gtk_window_destroy(GTK_WINDOW(window));
	drain_events();
	g_object_unref(renderer);
	drain_events();
	g_log_set_always_fatal(old_fatal);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
