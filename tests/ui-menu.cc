/* SPDX-License-Identifier: GPL-2.0-or-later */

#include <gtk/gtk.h>

#include "gtest/gtest.h"

#include "ui-menu.h"

namespace
{

void drain_events()
{
	for (int i = 0; i < 200; ++i)
		{
		while (g_main_context_iteration(nullptr, FALSE)) {}
		g_usleep(1000);
		}
}

TEST(PopoverParent, DestroyedParentDetachesClosingPopover)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";

	auto *window = gtk_window_new();
	auto *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_window_set_child(GTK_WINDOW(window), box);
	auto *button = gtk_button_new_with_label("Parent");
	gtk_box_append(GTK_BOX(box), button);
	gtk_window_present(GTK_WINDOW(window));
	drain_events();

	g_autoptr(GMenu) menu = g_menu_new();
	auto *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	g_object_ref(popover);
	popover_set_parent(popover, button);
	popover_popup(popover);
	drain_events();

	// A menu action closes the menu, then rebuilds the widgets it was attached to.
	gtk_popover_popdown(GTK_POPOVER(popover));
	gtk_box_remove(GTK_BOX(box), button);

	// The delayed detach must not touch the destroyed parent.
	drain_events();
	EXPECT_EQ(gtk_widget_get_parent(popover), nullptr);

	g_object_unref(popover);
	gtk_window_destroy(GTK_WINDOW(window));
}

TEST(PopoverParent, PopoverDetachesNormallyWhenParentSurvives)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "Requires a display";

	auto *window = gtk_window_new();
	auto *button = gtk_button_new_with_label("Parent");
	gtk_window_set_child(GTK_WINDOW(window), button);
	gtk_window_present(GTK_WINDOW(window));
	drain_events();

	g_autoptr(GMenu) menu = g_menu_new();
	auto *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
	g_object_ref(popover);
	popover_set_parent(popover, button);
	popover_popup(popover);
	drain_events();
	EXPECT_EQ(gtk_widget_get_parent(popover), button);

	gtk_popover_popdown(GTK_POPOVER(popover));
	drain_events();
	EXPECT_EQ(gtk_widget_get_parent(popover), nullptr);

	// Destroying the former parent later leaves the popover alone.
	gtk_window_destroy(GTK_WINDOW(window));
	EXPECT_EQ(gtk_widget_get_parent(popover), nullptr);
	g_object_unref(popover);
}

} // namespace
