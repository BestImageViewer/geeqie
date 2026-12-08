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

#include "ui-menu.h"

#include <glib/gi18n.h>
#include <pango/pango.h>

#include "actions.h"
#include "editors.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "options.h"
#include "ui-misc.h"

/*
 *-----------------------------------------------------------------------------
 * menu items
 *-----------------------------------------------------------------------------
 */

static gboolean menu_escape_key_press_cb(GtkEventControllerKey *controller, guint keyval, guint,
                                         GdkModifierType state, gpointer)
{
	if (keyval != GDK_KEY_Escape || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;

	auto *menu = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	while (auto *parent = gtk_widget_get_ancestor(gtk_widget_get_parent(menu), GTK_TYPE_POPOVER))
		menu = parent;
	gtk_popover_popdown(GTK_POPOVER(menu));
	return TRUE;
}

static void menu_escape_setup(GtkWidget *popover)
{
	auto *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
	gtk_event_controller_set_propagation_limit(controller, GTK_LIMIT_NONE);
	g_signal_connect(controller, "key-pressed", G_CALLBACK(menu_escape_key_press_cb), nullptr);
	gtk_widget_add_controller(popover, controller);
}

static GtkWidget *menu_item_label_new(const gchar *text, gboolean use_mnemonic)
{
	GtkWidget *label = use_mnemonic ? gtk_label_new_with_mnemonic(text) : gtk_label_new(text);

	gtk_label_set_xalign(GTK_LABEL(label), 0.0);
	gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
	gtk_widget_set_hexpand(label, TRUE);
	gtk_widget_set_halign(label, GTK_ALIGN_FILL);

	return label;
}

static GtkWidget *menu_item_button_new(const gchar *text, gboolean use_mnemonic)
{
	GtkWidget *item = gtk_button_new();
	GtkWidget *label = menu_item_label_new(text, use_mnemonic);

	gtk_button_set_child(GTK_BUTTON(item), label);
	gtk_button_set_has_frame(GTK_BUTTON(item), FALSE);
	gtk_widget_add_css_class(item, "flat");
	gtk_widget_set_hexpand(item, TRUE);
	gtk_widget_set_halign(item, GTK_ALIGN_FILL);
	gtk_label_set_mnemonic_widget(GTK_LABEL(label), item);

	return item;
}

static GtkWidget *menu_item_icon_button_new(const gchar *text, const gchar *icon_name, gboolean use_mnemonic)
{
	GtkWidget *item = gtk_button_new();
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget *image = ui_image_new_from_icon_name(icon_name ? icon_name : GQ_ICON_MISSING_IMAGE);
	GtkWidget *label = menu_item_label_new(text, use_mnemonic);

	gtk_widget_set_size_request(image, 16, -1);
	gtk_widget_set_halign(image, GTK_ALIGN_CENTER);
	gtk_box_append(GTK_BOX(box), image);
	gtk_box_append(GTK_BOX(box), label);

	gtk_button_set_child(GTK_BUTTON(item), box);
	gtk_button_set_has_frame(GTK_BUTTON(item), FALSE);
	gtk_widget_add_css_class(item, "flat");
	gtk_widget_set_hexpand(item, TRUE);
	gtk_widget_set_halign(item, GTK_ALIGN_FILL);
	gtk_label_set_mnemonic_widget(GTK_LABEL(label), item);

	return item;
}

static GtkWidget *menu_item_check_new(const gchar *text)
{
	GtkWidget *item = gtk_check_button_new();
	GtkWidget *label = menu_item_label_new(text, TRUE);

	gtk_check_button_set_child(GTK_CHECK_BUTTON(item), label);
	gtk_widget_add_css_class(item, "flat");
	gtk_widget_set_hexpand(item, TRUE);
	gtk_widget_set_halign(item, GTK_ALIGN_FILL);
	gtk_label_set_mnemonic_widget(GTK_LABEL(label), item);

	return item;
}

static void menu_item_finish(GtkWidget *menu, GtkWidget *item, GCallback func, gpointer data)
{
	auto *popover = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(menu), "gq-popover"));

	if (func && GTK_IS_CHECK_BUTTON(item))
		{
		g_signal_connect(G_OBJECT(item), "toggled", func, data);
		if (popover)
			{
			g_signal_connect_swapped(G_OBJECT(item), "toggled", G_CALLBACK(gtk_popover_popdown), popover);
			}
		}
	else if (func && GTK_IS_BUTTON(item))
		{
		g_signal_connect(G_OBJECT(item), "clicked", func, data);
		if (popover)
			{
			g_signal_connect_swapped(G_OBJECT(item), "clicked", G_CALLBACK(gtk_popover_popdown), popover);
			}
		}
	if (GTK_IS_BOX(menu))
		{
		gtk_box_append(GTK_BOX(menu), item);
		}
}

GtkWidget *popover_item_add(GtkWidget *menu, const gchar *label,
			 GCallback func, gpointer data)
{
	GtkWidget *item;

	item = menu_item_button_new(label, TRUE);

	menu_item_finish(menu, item, func, data);

	return item;
}

GtkWidget *popover_item_add_icon(GtkWidget *menu, const gchar *label, const gchar *icon_name,
			       GCallback func, gpointer data)
{
	GtkWidget *item;

	item = menu_item_icon_button_new(label, icon_name, TRUE);

	menu_item_finish(menu, item, func, data);

	return item;
}

GtkWidget *popover_item_add_sensitive(GtkWidget *menu, const gchar *label, gboolean sensitive,
				   GCallback func, gpointer data)
{
	GtkWidget *item;

	item = popover_item_add(menu, label, func, data);
	gtk_widget_set_sensitive(item, sensitive);

	return item;
}

GtkWidget *popover_item_add_icon_sensitive(GtkWidget *menu, const gchar *label, const gchar *icon_name, gboolean sensitive,
					 GCallback func, gpointer data)
{
	GtkWidget *item;

	item = popover_item_add_icon(menu, label, icon_name, func, data);
	gtk_widget_set_sensitive(item, sensitive);

	return item;
}

GtkWidget *popover_item_add_check(GtkWidget *menu, const gchar *label, gboolean active,
			       GCallback func, gpointer data)
{
	GtkWidget *item;

	item = menu_item_check_new(label);
	gtk_check_button_set_active(GTK_CHECK_BUTTON(item), active);

	menu_item_finish(menu, item, func, data);

	return item;
}

GtkWidget *popover_item_add_radio(GtkWidget *menu, const gchar *label, gpointer item_data, gboolean active,
			       GCallback func, gpointer data)
{
	GtkWidget *item = popover_item_add_check(menu, label, active, func, data);

	if (item_data) g_object_set_data(G_OBJECT(item), "menu_item_radio_data", item_data);

	return item;
}

GtkWidget *popover_item_add_submenu(GtkWidget *menu, const gchar *label)
{
	GtkWidget *item = gtk_menu_button_new();
	GtkWidget *submenu = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	GtkWidget *popover = gtk_popover_new();
	menu_escape_setup(popover);

	gtk_menu_button_set_label(GTK_MENU_BUTTON(item), label);
	gtk_menu_button_set_use_underline(GTK_MENU_BUTTON(item), TRUE);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(item), popover);
	gtk_menu_button_set_direction(GTK_MENU_BUTTON(item), GTK_ARROW_RIGHT);
	auto *motion = gtk_event_controller_motion_new();
	g_signal_connect(motion, "enter", G_CALLBACK(+[](GtkEventControllerMotion *controller, gdouble, gdouble, gpointer)
		{
		auto *button = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
		gtk_menu_button_popup(GTK_MENU_BUTTON(button));
		}), nullptr);
	gtk_widget_add_controller(item, motion);
	gtk_menu_button_set_has_frame(GTK_MENU_BUTTON(item), FALSE);
	gtk_widget_add_css_class(item, "flat");
	gtk_widget_set_hexpand(item, TRUE);
	gtk_widget_set_halign(item, GTK_ALIGN_FILL);

	gtk_popover_set_child(GTK_POPOVER(popover), submenu);
	/* Selecting a submenu item should dismiss the complete context menu. */
	g_object_set_data(G_OBJECT(submenu), "gq-popover",
	                  g_object_get_data(G_OBJECT(menu), "gq-popover"));

	menu_item_finish(menu, item, nullptr, nullptr);

	return submenu;
}

gpointer popover_item_radio_get_data(GtkWidget *menu_item)
{
	return g_object_get_data(G_OBJECT(menu_item), "menu_item_radio_data");
}

void popover_item_add_divider(GtkWidget *menu)
{
	GtkWidget *item = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
	menu_item_finish(menu, item, nullptr, nullptr);
}

/**
 * @brief Use to avoid mnemonics, for example filenames
 */
GtkWidget *popover_item_add_simple(GtkWidget *menu, const gchar *label,
				GCallback func, gpointer data)
{
	GtkWidget *item = menu_item_button_new(label, FALSE);
	menu_item_finish(menu, item, func, data);

	return item;
}

/*
 *-----------------------------------------------------------------------------
 * popup menus
 *-----------------------------------------------------------------------------
 */

GtkWidget *popover_box_new(GtkWidget *parent, gdouble x, gdouble y)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

	if (parent)
		{
		GtkWidget *popover = gtk_popover_new();
		menu_escape_setup(popover);
		g_object_set_data(G_OBJECT(box), "gq-popover", popover);
		gtk_popover_set_child(GTK_POPOVER(popover), box);
		popover_set_parent(popover, parent);
		if (x >= 0 && y >= 0)
			{
			GdkRectangle pointing_to{
				static_cast<int>(x),
				static_cast<int>(y),
				1, 1
			};
			gtk_popover_set_pointing_to(GTK_POPOVER(popover), &pointing_to);
			}
		}

	return box;
}

void popover_box_popup(GtkWidget *menu)
{
	auto *popover = static_cast<GtkWidget *>(g_object_get_data(G_OBJECT(menu), "gq-popover"));
	if (GTK_IS_POPOVER(popover)) popover_popup(popover);
}

GtkWidget *popover_parent_new(GtkWidget *child)
{
#if GTK_CHECK_VERSION(4, 22, 0)
	GtkWidget *popover_parent = gtk_popover_bin_new();
	gtk_popover_bin_set_child(GTK_POPOVER_BIN(popover_parent), child);

	return popover_parent;
#else
	return child;
#endif
}

static gboolean popover_detach_cb(gpointer data)
{
	auto *popover = GTK_WIDGET(data);
	GtkWidget *parent = gtk_widget_get_parent(popover);
	if (!parent) return G_SOURCE_REMOVE;

#if GTK_CHECK_VERSION(4, 22, 0)
	if (GTK_IS_POPOVER_BIN(parent))
		{
		gtk_popover_bin_set_popover(GTK_POPOVER_BIN(parent), nullptr);
		return G_SOURCE_REMOVE;
		}
#endif

	gtk_widget_unparent(popover);
	return G_SOURCE_REMOVE;
}

static void popover_closed_cb(GtkPopover *popover, gpointer)
{
	g_idle_add_full(G_PRIORITY_LOW, popover_detach_cb,
	                g_object_ref(popover), g_object_unref);
}

/* A destroyed parent does not unparent its popover, which would keep a dangling parent */
static void popover_parent_destroy_cb(GtkWidget *parent, gpointer data)
{
	auto *popover = GTK_WIDGET(data);
	if (gtk_widget_get_parent(popover) == parent) gtk_widget_unparent(popover);
}

void popover_set_parent(GtkWidget *popover, GtkWidget *parent)
{
	g_signal_connect(popover, "closed", G_CALLBACK(popover_closed_cb), nullptr);

#if GTK_CHECK_VERSION(4, 22, 0)
	if (GTK_IS_POPOVER_BIN(parent))
		{
		gtk_popover_bin_set_popover(GTK_POPOVER_BIN(parent), popover);
		return;
		}
#endif

	gtk_widget_set_parent(popover, parent);
	g_signal_connect_object(parent, "destroy", G_CALLBACK(popover_parent_destroy_cb), popover, G_CONNECT_DEFAULT);
}

/** Avoid input grabs after foreign drops, with explicit dismissal handlers. */
void popover_setup_nonmodal(GtkWidget *popover, GtkWidget *root)
{
	gtk_popover_set_autohide(GTK_POPOVER(popover), FALSE);
	auto *clicks = gtk_gesture_click_new();
	gtk_event_controller_set_name(GTK_EVENT_CONTROLLER(clicks), "nonmodal-popover-clicks");
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(clicks), GTK_PHASE_CAPTURE);
	g_signal_connect_object(clicks, "pressed", G_CALLBACK(+[](GtkGestureClick *gesture, gint, gdouble, gdouble, gpointer data)
		{
		auto *controller = GTK_EVENT_CONTROLLER(gesture);
		auto *event = gtk_event_controller_get_current_event(controller);
		auto *root = gtk_event_controller_get_widget(controller);
		if (event && gdk_event_get_surface(event) == gtk_native_get_surface(GTK_NATIVE(root)))
			gtk_popover_popdown(GTK_POPOVER(data));
		}), popover, G_CONNECT_DEFAULT);
	gtk_widget_add_controller(root, GTK_EVENT_CONTROLLER(clicks));
	auto *keys = gtk_event_controller_key_new();
	gtk_event_controller_set_name(keys, "nonmodal-popover-keys");
	gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
	gtk_event_controller_set_propagation_limit(keys, GTK_LIMIT_NONE);
	g_signal_connect_object(keys, "key-pressed", G_CALLBACK(+[](GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer data) -> gboolean
		{
		if (key != GDK_KEY_Escape) return FALSE;
		gtk_popover_popdown(GTK_POPOVER(data));
		return TRUE;
		}), popover, G_CONNECT_DEFAULT);
	gtk_widget_add_controller(root, keys);
	for (auto *controller : {GTK_EVENT_CONTROLLER(clicks), keys})
		g_signal_connect_object(popover, "closed", G_CALLBACK(+[](GtkPopover *, gpointer data)
			{
			auto *controller = GTK_EVENT_CONTROLLER(data);
			if (auto *widget = gtk_event_controller_get_widget(controller)) gtk_widget_remove_controller(widget, controller);
			}), controller, G_CONNECT_DEFAULT);
	g_object_set_data(G_OBJECT(popover), "nonmodal-popover-was-active", GINT_TO_POINTER(gtk_window_is_active(GTK_WINDOW(root))));
	g_signal_connect_object(root, "notify::is-active", G_CALLBACK(+[](GObject *root, GParamSpec *, gpointer data)
		{
		auto *popover = GTK_WIDGET(data);
		if (gtk_window_is_active(GTK_WINDOW(root))) g_object_set_data(G_OBJECT(popover), "nonmodal-popover-was-active", GINT_TO_POINTER(TRUE));
		else if (gtk_widget_get_visible(popover) && g_object_get_data(G_OBJECT(popover), "nonmodal-popover-was-active"))
			gtk_popover_popdown(GTK_POPOVER(popover));
		}), popover, G_CONNECT_DEFAULT);

	g_signal_connect_object(root, "unmap", G_CALLBACK(+[](GtkWidget *, gpointer data)
		{
		auto *popover = GTK_WIDGET(data);
		gtk_popover_popdown(GTK_POPOVER(popover));
		if (gtk_widget_get_parent(popover)) gtk_widget_unparent(popover);
		}), popover, G_CONNECT_DEFAULT);
}

void popover_popup(GtkWidget *popover)
{
#if GTK_CHECK_VERSION(4, 22, 0)
	GtkWidget *parent = gtk_widget_get_parent(popover);
	if (parent && GTK_IS_POPOVER_BIN(parent))
		{
		GdkRectangle anchor{};
		const gboolean has_anchor = gtk_popover_get_pointing_to(GTK_POPOVER(popover), &anchor);
		gtk_popover_bin_popup(GTK_POPOVER_BIN(parent));
		// PopoverBin's programmatic popup clears the pointing rectangle. Keep
		// explicit pointer and keyboard anchors supplied by our callers.
		if (has_anchor)
			{
			gtk_popover_set_pointing_to(GTK_POPOVER(popover), &anchor);
			gtk_popover_present(GTK_POPOVER(popover));
			}
		return;
		}
#endif

	gtk_popover_present(GTK_POPOVER(popover));
	gtk_popover_popup(GTK_POPOVER(popover));
}

static gboolean nested_submenu_key_press_cb(GtkEventControllerKey *controller, guint keyval, guint,
                                           GdkModifierType state, gpointer)
{
	if (state & gtk_accelerator_get_default_mod_mask()) return FALSE;

	auto *submenu = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));
	const guint back_key = gtk_widget_get_direction(submenu) == GTK_TEXT_DIR_RTL ? GDK_KEY_Right : GDK_KEY_Left;
	if (keyval != back_key && keyval != GDK_KEY_Escape) return FALSE;

	if (keyval == GDK_KEY_Escape)
		return menu_escape_key_press_cb(controller, keyval, 0, state, nullptr);

	auto *item = gtk_widget_get_parent(submenu);
	auto *parent = gtk_widget_get_ancestor(item, GTK_TYPE_POPOVER_MENU);
	if (!parent) return FALSE;
	auto *focus = gtk_root_get_focus(gtk_widget_get_root(submenu));
	if (!focus || gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER_MENU) != submenu) return FALSE;

	// Returning to a parent menu must not dismiss the entire popover chain (#2576).
	const gboolean cascade = gtk_popover_get_cascade_popdown(GTK_POPOVER(parent));
	gtk_popover_set_cascade_popdown(GTK_POPOVER(parent), FALSE);
	gtk_popover_popdown(GTK_POPOVER(submenu));
	gtk_widget_grab_focus(item);
	gtk_widget_child_focus(parent, GTK_DIR_LEFT);
	gtk_widget_grab_focus(item);
	gtk_popover_set_cascade_popdown(GTK_POPOVER(parent), cascade);
	return TRUE;
}

void menu_nested_submenus_setup(GtkWidget *widget)
{
	if (GTK_IS_POPOVER_MENU(widget) &&
	    gtk_popover_menu_get_flags(GTK_POPOVER_MENU(widget)) == GTK_POPOVER_MENU_NESTED &&
	    !g_object_get_data(G_OBJECT(widget), "nested-submenu-keys"))
		{
		auto *controller = gtk_event_controller_key_new();
		gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
		g_signal_connect(controller, "key-pressed", G_CALLBACK(nested_submenu_key_press_cb), nullptr);
		gtk_widget_add_controller(widget, controller);
		g_object_set_data(G_OBJECT(widget), "nested-submenu-keys", controller);
		// Menu models can add new submenus between openings.
		g_signal_connect(widget, "map", G_CALLBACK(+[](GtkWidget *menu, gpointer)
			{
			menu_nested_submenus_setup(menu);
			}), nullptr);
		}

	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		menu_nested_submenus_setup(child);
}

GtkWidget *popup_menu(GMenu *menu_model, GtkWidget *window)
{
	GtkWidget *popover = gtk_popover_menu_new_from_model_full(G_MENU_MODEL(menu_model), GTK_POPOVER_MENU_NESTED);
	menu_nested_submenus_setup(popover);
	popover_set_parent(popover, window);
	gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
	popover_popup(popover);

	return popover;
}

static bool menu_limit_height(GtkWidget *widget, gint height)
{
	if (GTK_IS_SCROLLED_WINDOW(widget))
		{
		gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(widget), height);
		return true;
		}
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		if (menu_limit_height(child, height)) return true;
		}
	return false;
}

GtkWidget *popup_menu_at(GMenu *menu_model, GtkWidget *parent, gdouble x, gdouble y, gint max_height)
{
	if (max_height < 0)
		{
		auto *native = gtk_widget_get_native(parent);
		auto *surface = native ? gtk_native_get_surface(native) : nullptr;
		auto *monitor = surface ? gdk_display_get_monitor_at_surface(gtk_widget_get_display(parent), surface) : nullptr;
		if (monitor)
			{
			GdkRectangle geometry{};
			gdk_monitor_get_geometry(monitor, &geometry);
			// Fit above or below the pointer instead of sliding to the screen edge.
			// Reserve space for popup shadows, padding and desktop panels.
			max_height = MAX(100, (geometry.height / 2) - 96);
			}
		}
	GtkWidget *popover = gtk_popover_menu_new_from_model_full(G_MENU_MODEL(menu_model), GTK_POPOVER_MENU_NESTED);
	menu_nested_submenus_setup(popover);
	GdkRectangle pointing_to{
		static_cast<int>(x),
		static_cast<int>(y),
		1, 1
	};

	popover_set_parent(popover, parent);
	gtk_popover_set_pointing_to(GTK_POPOVER(popover), &pointing_to);
	if (max_height > 0) menu_limit_height(popover, max_height);
	gtk_popover_set_position(GTK_POPOVER(popover), GTK_POS_BOTTOM);
	popover_popup(popover);

	return popover;
}

static GMenuItem *menu_item_clone_with_new_label(GMenuModel *model, int index, const char *new_label)
{
	g_autoptr(GMenuItem) item = g_menu_item_new(nullptr, nullptr);

	/* Copy all attributes, replacing only "label" */
	g_autoptr(GMenuAttributeIter) attr_iter = g_menu_model_iterate_item_attributes(model, index);
	if (attr_iter)
		{
		const char *name = nullptr;
		GVariant *value = nullptr;

		while (g_menu_attribute_iter_get_next(attr_iter, &name, &value))
			{
			if (g_strcmp0(name, G_MENU_ATTRIBUTE_LABEL) == 0)
				{
				g_menu_item_set_attribute(item, G_MENU_ATTRIBUTE_LABEL, "s", new_label);
				}
			else
				{
				g_menu_item_set_attribute_value(item, name, value);
				}

			g_variant_unref(value);
			}
		}
	else
		{
		/* No attributes at all: at least set the label */
		g_menu_item_set_attribute(item, G_MENU_ATTRIBUTE_LABEL, "s", new_label);
		}

	/* If there was no label attribute originally, add it now */
	g_autofree char *existing_label = nullptr;
	g_menu_model_get_item_attribute(model, index, G_MENU_ATTRIBUTE_LABEL, "s", &existing_label);
	if (!existing_label)
		{
		g_menu_item_set_attribute(item, G_MENU_ATTRIBUTE_LABEL, "s", new_label);
		}

	/* Copy all links (submenu, section, etc.) */
	g_autoptr(GMenuLinkIter) link_iter = g_menu_model_iterate_item_links(model, index);
	if (link_iter)
		{
		const char *name = nullptr;
		GMenuModel *link_model = nullptr;

		while (g_menu_link_iter_get_next(link_iter, &name, &link_model))
			{
			g_menu_item_set_link(item, name, link_model);
			g_object_unref(link_model);
			}
		}

	return g_steal_pointer(&item);
}

bool menu_item_include_ellipsis(GMenuModel *model, const char *action)
{
	if (!model || !action) return FALSE;

	const int n = g_menu_model_get_n_items(model);

	for (int i = 0; i < n; i++)
		{
		g_autofree char *action_i = nullptr;
		g_autofree char *label_i = nullptr;

		g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_ACTION, "s", &action_i);
		g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_LABEL, "s", &label_i);

		if (action_i && g_strcmp0(action_i, action) == 0)
			{
			if (!label_i) return TRUE;
			if (g_str_has_suffix(label_i, "…")) return TRUE;

			GMenu *menu = G_MENU(model);
			g_autofree char *new_label = g_strconcat(label_i, "…", nullptr);
			g_autoptr(GMenuItem) new_item = menu_item_clone_with_new_label(model, i, new_label);

			g_menu_remove(menu, i);
			g_menu_insert_item(menu, i, new_item);

			return TRUE;
			}

		GMenuModel *section = g_menu_model_get_item_link(model, i, G_MENU_LINK_SECTION);
		if (section)
			{
			const bool found = menu_item_include_ellipsis(section, action);
			g_object_unref(section);
			if (found) return TRUE;
			}

		GMenuModel *submenu = g_menu_model_get_item_link(model, i, G_MENU_LINK_SUBMENU);
		if (submenu)
			{
			const bool found = menu_item_include_ellipsis(submenu, action);
			g_object_unref(submenu);
			if (found) return TRUE;
			}
		}

	return FALSE;
}

static void menu_icon_row_clicked(GtkButton *button, gpointer)
{
	GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
	if (popover) gtk_popover_popdown(GTK_POPOVER(popover));
}

static void menu_icon_row_update_accel(GtkWidget *button, gpointer data)
{
	auto *label = GTK_SHORTCUT_LABEL(data);
	GApplication *app = g_application_get_default();
	g_auto(GStrv) accels = nullptr;
	if (GTK_IS_APPLICATION(app))
		{
		g_autofree gchar *action = g_action_print_detailed_name(gtk_actionable_get_action_name(GTK_ACTIONABLE(button)),
		                                                     gtk_actionable_get_action_target_value(GTK_ACTIONABLE(button)));
		accels = gtk_application_get_accels_for_action(GTK_APPLICATION(app), action);
		}
	const auto *fixed = static_cast<const gchar *>(g_object_get_data(G_OBJECT(label), "menu-icon-accel"));
	const gchar *accel = accels && accels[0] ? accels[0] : fixed;
	gtk_shortcut_label_set_accelerator(label, accel ? accel : "");
	gtk_widget_set_visible(GTK_WIDGET(label), accel && *accel);
}

static bool menu_icon_row_add(GtkWidget *menu, GtkWidget *button, const gchar *id)
{
	if (GTK_IS_POPOVER_MENU_BAR(menu) && gtk_popover_menu_bar_add_child(GTK_POPOVER_MENU_BAR(menu), button, id)) return true;
	if (GTK_IS_POPOVER_MENU(menu) && gtk_popover_menu_add_child(GTK_POPOVER_MENU(menu), button, id)) return true;

	// Nested popovers own their custom slots separately from the root menu.
	for (auto *child = gtk_widget_get_first_child(menu); child; child = gtk_widget_get_next_sibling(child))
		if (menu_icon_row_add(child, button, id)) return true;
	return false;
}

static void menu_icon_rows_add(GtkWidget *menu, GMenuModel *model, GList **rows)
{
	for (int i = 0; i < g_menu_model_get_n_items(model); ++i)
		{
		for (const gchar *link : {G_MENU_LINK_SECTION, G_MENU_LINK_SUBMENU})
			{
			g_autoptr(GMenuModel) child = g_menu_model_get_item_link(model, i, link);
			if (child) menu_icon_rows_add(menu, child, rows);
			}
		g_autofree gchar *id = nullptr;
		if (!g_menu_model_get_item_attribute(model, i, "custom", "s", &id)) continue;
		g_autofree gchar *label = nullptr;
		g_autofree gchar *action = nullptr;
		g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
		g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
		g_autoptr(GVariant) target = g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_TARGET, nullptr);
		g_autoptr(GVariant) serialized = g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_ICON, nullptr);
		if (!serialized || !action) continue;
		g_autoptr(GIcon) icon = g_icon_deserialize(serialized);

		g_autoptr(GtkWidget) button = GTK_WIDGET(g_object_ref_sink(gtk_button_new()));
		gtk_widget_add_css_class(button, "flat");
		auto *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
		gtk_button_set_child(GTK_BUTTON(button), box);
		auto *image = gtk_image_new_from_gicon(icon);
		gtk_image_set_pixel_size(GTK_IMAGE(image), 16);
		gtk_box_append(GTK_BOX(box), image);
		auto *text = gtk_label_new_with_mnemonic(label);
		gtk_label_set_xalign(GTK_LABEL(text), 0.0);
		gtk_widget_set_hexpand(text, TRUE);
		gtk_box_append(GTK_BOX(box), text);
		gtk_actionable_set_action_name(GTK_ACTIONABLE(button), action);
		gtk_actionable_set_action_target_value(GTK_ACTIONABLE(button), target);
		auto *shortcut = gtk_shortcut_label_new("");
		g_autofree gchar *accel = nullptr;
		g_menu_model_get_item_attribute(model, i, "accel", "s", &accel);
		g_object_set_data_full(G_OBJECT(shortcut), "menu-icon-accel", g_steal_pointer(&accel), g_free);
		gtk_widget_add_css_class(shortcut, "dim-label");
		gtk_box_append(GTK_BOX(box), shortcut);
		menu_icon_row_update_accel(button, shortcut);
		g_signal_connect(button, "map", G_CALLBACK(menu_icon_row_update_accel), shortcut);
		g_signal_connect_after(button, "clicked", G_CALLBACK(menu_icon_row_clicked), nullptr);
		const bool added = menu_icon_row_add(menu, button, id);
		if (added) *rows = g_list_prepend(*rows, g_object_ref(button));
		}
}

void menu_icon_rows_refresh(GtkWidget *menu, GMenuModel *model)
{
	auto *previous = static_cast<GList *>(g_object_get_data(G_OBJECT(menu), "menu-icon-rows"));
	for (GList *work = previous; work; work = work->next)
		{
		/* Model changes may already have removed the custom row's slot. */
		if (!gtk_widget_get_parent(GTK_WIDGET(work->data))) continue;
		auto *owner = gtk_widget_get_ancestor(GTK_WIDGET(work->data), GTK_TYPE_POPOVER_MENU);
		if (owner) gtk_popover_menu_remove_child(GTK_POPOVER_MENU(owner), GTK_WIDGET(work->data));
		}
	g_object_set_data(G_OBJECT(menu), "menu-icon-rows", nullptr);
	GList *rows = nullptr;
	menu_icon_rows_add(menu, model, &rows);
	g_object_set_data_full(G_OBJECT(menu), "menu-icon-rows", rows, [](gpointer data) { g_list_free_full(static_cast<GList *>(data), g_object_unref); });
}

void plugins_menu_populate(GMenu *plugins_menu, const char *action, GList *fd_list, bool show_icons)
{
	EditorsList editors_list = editor_list_get();

	for (EditorDescription *ed : editors_list)
		{
		if (fd_list && editor_errors(editor_command_parse(ed, fd_list, FALSE, nullptr)))
			{
			continue;
			}

		const char *label = (ed->name && *ed->name) ? ed->name : ed->key;
		const char *icon_name = (ed->icon && *ed->icon) ? ed->icon : GQ_ICON_MISSING_IMAGE;

		g_autoptr(GMenuItem) item = g_menu_item_new(label, nullptr);

		g_menu_item_set_action_and_target_value(item, action, g_variant_new_string(ed->key));

		/* Context-menu actions use the main-menu plugin shortcut for display. */
		auto *app = GTK_APPLICATION(g_application_get_default());
		if (app && g_strcmp0(action, "win.main-win-plugin-run") != 0)
			{
			g_autofree gchar *detailed_action = g_strdup_printf("win.main-win-plugin-run::%s", ed->key);
			g_auto(GStrv) accels = gtk_application_get_accels_for_action(app, detailed_action);
			if (accels && accels[0])
				{
				g_menu_item_set_attribute(item, "accel", "s", accels[0]);
				}
			}

		g_autoptr(GIcon) icon = ui_icon_new(icon_name);
		g_menu_item_set_icon(item, icon);

		if (show_icons)
			{
			g_autofree gchar *id = g_strconcat("plugin:", ed->key, nullptr);
			g_menu_item_set_attribute(item, "custom", "s", id);
			}
		g_menu_append_item(plugins_menu, item);
		}
}

void color_profiles_menu_populate(LayoutWindow *lw, const gchar *action)
{
	const struct
		{
		gint index;
		const gchar *label;
		}
	builtin_profiles[] =
		{
			{ 0, _("Input 0: sRGB") },
			{ 1, _("Input 1: AdobeRGB compatible") },
		};

	GMenu *color_profiles_menu = G_MENU(gtk_builder_get_object(lw->builder, "color-profiles-menu"));
	g_menu_remove_all(color_profiles_menu);

	for (const auto &profile : builtin_profiles)
		{
		g_autoptr(GMenuItem) item = g_menu_item_new(profile.label, nullptr);

		g_menu_item_set_action_and_target_value(
		    item,
		    action,
		    g_variant_new_int32(profile.index));

		g_menu_append_item(color_profiles_menu, item);
		}

	for (gint i = 0; i < 4; i++)
		{
		if (!options->color_profile.input_file[i] || options->color_profile.input_file[i][0] == '\0')
			{
			continue;
			}

		g_autofree gchar *label = nullptr;

		if (!options->color_profile.input_name[i] || options->color_profile.input_name[i][0] == '\0')
			{
			label = g_strdup_printf(_("Input %d: %s"), i + 2, options->color_profile.input_file[i]);
			}
		else
			{
			label = g_strdup_printf(_("Input %d: %s"), i + 2, options->color_profile.input_name[i]);
			}

		g_autoptr(GMenuItem) item = g_menu_item_new(label, nullptr);

		g_menu_item_set_action_and_target_value(item, action, g_variant_new_int32(i + 2));

		g_menu_append_item(color_profiles_menu, item);
		}
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
