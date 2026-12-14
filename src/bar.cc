/*
 * Copyright (C) 2004 John Ellis
 * Copyright (C) 2008 - 2016 The Geeqie Team
 *
 * Author: Vladimir Nadvornik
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

#include "bar.h"

#include <algorithm>
#include <string>

#include <glib-object.h>
#include <pango/pango.h>

#include "exif.h"
#include "filedata.h"
#include "intl.h"
#include "layout.h"
#include "main-defines.h"
#include "main.h"
#include "menu.h"
#include "metadata.h"
#include "rcfile.h"
#include "ui-menu.h"
#include "ui-misc.h"
#include "ui-utildlg.h"
#include "window.h"


namespace
{

constexpr gint SIDEBAR_DEFAULT_WIDTH = 250;

gboolean bar_pane_text_escape_cb(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state, gpointer data)
{
	if (keyval != GDK_KEY_Escape || (state & gtk_accelerator_get_default_mod_mask())) return FALSE;
	return layout_focus_files(static_cast<PaneData *>(data)->lw);
}

} // namespace

void bar_pane_text_escape_to_files(GtkWidget *widget, PaneData *pane)
{
	GtkEventController *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_BUBBLE);
	g_signal_connect(controller, "key-pressed", G_CALLBACK(bar_pane_text_escape_cb), pane);
	gtk_widget_add_controller(widget, controller);
}

struct KnownPanes
{
	PaneType type;
	const gchar *id;
	const gchar *title;
	const gchar *config;
};

static const gchar default_config_histogram[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_histogram id = 'histogram' expanded = 'true' histogram_channel = '4' histogram_mode = '0' />"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_title[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_comment id = 'title' expanded = 'true' key = 'Xmp.dc.title' height = '40' />"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_headline[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_comment id = 'headline' expanded = 'true' key = 'Xmp.photoshop.Headline'  height = '40' />"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_keywords[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_keywords id = 'keywords' expanded = 'true' key = '" KEYWORD_KEY "' />"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_comment[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_comment id = 'comment' expanded = 'true' key = '" COMMENT_KEY "' height = '150' />"
"        </bar>"
"    </layout>"
"</gq>";
static const gchar default_config_rating[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_rating id = 'rating' expanded = 'true' />"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_exif[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_exif id = 'exif' expanded = 'true' >"
"                <entry key = 'formatted.Camera' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.DateTime' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.localtime' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.ShutterSpeed' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.Aperture' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.ExposureBias' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.ISOSpeedRating' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.FocalLength' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.FocalLength35mmFilm' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.DigitalZoomRatio' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.Flash' if_set = 'true' editable = 'false' />"
"                <entry key = 'Exif.Photo.ExposureProgram' if_set = 'true' editable = 'false' />"
"                <entry key = 'Exif.Photo.MeteringMode' if_set = 'true' editable = 'false' />"
"                <entry key = 'Exif.Photo.LightSource' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.ColorProfile' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.SubjectDistance' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.Resolution' if_set = 'true' editable = 'false' />"
"                <entry key = '" ORIENTATION_KEY "' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.star_rating' if_set = 'true' editable = 'false' />"
"            </pane_exif>"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_file_info[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_exif id = 'file_info' expanded = 'true' >"
"                <entry key = 'file.mode' if_set = 'false' editable = 'false' />"
"                <entry key = 'file.date' if_set = 'false' editable = 'false' />"
"                <entry key = 'file.size' if_set = 'false' editable = 'false' />"
"                <entry key = 'file.owner' if_set = 'false' editable = 'false' />"
"                <entry key = 'file.group' if_set = 'false' editable = 'false' />"
"                <entry key = 'file.class' if_set = 'false' editable = 'false' />"
"                <entry key = 'file.link' if_set = 'false' editable = 'false' />"
"            </pane_exif>"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_location[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_exif id = 'location' expanded = 'true' >"
"                <entry key = 'formatted.GPSPosition' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.GPSAltitude' if_set = 'true' editable = 'false' />"
"                <entry key = 'formatted.timezone' if_set = 'true' editable = 'false' />"
"                <entry key = 'Xmp.photoshop.Country' if_set = 'false' editable = 'true' />"
"                <entry key = 'Xmp.iptc.CountryCode' if_set = 'false' editable = 'true' />"
"                <entry key = 'Xmp.photoshop.State' if_set = 'false' editable = 'true' />"
"                <entry key = 'Xmp.photoshop.City' if_set = 'false' editable = 'true' />"
"                <entry key = 'Xmp.iptc.Location' if_set = 'false' editable = 'true' />"
"            </pane_exif>"
"        </bar>"
"    </layout>"
"</gq>";

static const gchar default_config_copyright[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_exif id = 'copyright' expanded = 'true' >"
"                <entry key = 'Xmp.dc.creator' if_set = 'true' editable = 'false' />"
"                <entry key = 'Xmp.dc.contributor' if_set = 'true' editable = 'false' />"
"                <entry key = 'Xmp.dc.rights' if_set = 'false' editable = 'false' />"
"            </pane_exif>"
"        </bar>"
"    </layout>"
"</gq>";

#if HAVE_LIBSHUMATE
static const gchar default_config_gps[] =
"<gq>"
"    <layout id = '_current_'>"
"        <bar>"
"            <pane_gps id = 'gps' expanded = 'true'"
"                      map-id = 'osm-mapnik'"
"                      zoom-level = '8'"
"                      latitude = '50116666'"
"                      longitude = '8683333' />"
"        </bar>"
"    </layout>"
"</gq>";
#endif

static const KnownPanes known_panes[] = {
/* default sidebar */
	{PANE_HISTOGRAM,	"histogram",	N_("Histogram"),	default_config_histogram},
	{PANE_COMMENT,		"title",	N_("Title"),		default_config_title},
	{PANE_KEYWORDS,		"keywords",	N_("Keywords"),		default_config_keywords},
	{PANE_COMMENT,		"comment",	N_("Description"),		default_config_comment},
	{PANE_RATING,		"rating",	N_("Star Rating"),	default_config_rating},
	{PANE_COMMENT,		"headline",	N_("Headline"),		default_config_headline},
	{PANE_EXIF,		"exif",		N_("Exif"),		default_config_exif},
/* other pre-configured panes */
#if HAVE_LUA
	{PANE_EXIF,		"darktable",	N_("Darktable"),	nullptr},
	{PANE_EXIF,		"art",	N_("ART"),	nullptr},
	{PANE_EXIF,		"rawtherapee",	N_("RawTherapee"),	nullptr},
#endif
	{PANE_EXIF,		"file_info",	N_("File info"),	default_config_file_info},
	{PANE_EXIF,		"location",	N_("Location and GPS"),	default_config_location},
	{PANE_EXIF,		"copyright",	N_("Copyright"),	default_config_copyright},
#if HAVE_LIBSHUMATE
	{PANE_GPS,		"gps",	N_("GPS Map"),	default_config_gps},
#endif
};

struct BarData
{
	GtkWidget *widget;
	GtkWidget *vbox;
	FileData *fd;
	GtkWidget *label_file_name;

	LayoutWindow *lw;
	gint width; /**< Legacy divider position. */
	gint sidebar_width; /**< End allocation, including the separator. */
	guint restore_id;
	gboolean restore_applied;
};

template<gboolean expanded>
static void bar_panes_set_expanded_cb(GtkWidget *, gpointer data)
{
	auto *bd = static_cast<BarData *>(data);

	for (GtkWidget *expander = gtk_widget_get_first_child(bd->vbox);
	     expander;
	     expander = gtk_widget_get_next_sibling(expander))
		{
		gtk_expander_set_expanded(GTK_EXPANDER(expander), expanded);
		}
}

static void bar_file_name_menu_cb(GtkGestureClick *gesture, gint, gdouble x, gdouble y, gpointer data)
{
	auto *bd = static_cast<BarData *>(data);
	gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	GtkWidget *menu = popover_box_new(widget, x, y);
	popover_item_add(menu, _("Expand all panes"), G_CALLBACK(bar_panes_set_expanded_cb<TRUE>), bd);
	popover_item_add(menu, _("Collapse all panes"), G_CALLBACK(bar_panes_set_expanded_cb<FALSE>), bd);
	popover_box_popup(menu);
}

static const gchar *bar_pane_get_default_config(const gchar *id)
{
	const auto pane = std::find_if(std::cbegin(known_panes), std::cend(known_panes),
	                               [id](const KnownPanes &pane){ return strcmp(pane.id, id) == 0; });
	return (pane != std::cend(known_panes)) ? pane->config : nullptr;
}

static void bar_expander_add_action_cb(GSimpleAction *, GVariant *parameter, gpointer)
{
	if (!parameter) return;

	const gchar *id = g_variant_get_string(parameter, nullptr);
#if HAVE_LUA
	if (g_str_equal(id, "darktable") || g_str_equal(id, "rawtherapee") || g_str_equal(id, "art"))
		{
		g_autofree gchar *name = g_strconcat(id, "-sidebar.xml", nullptr);
		g_autofree gchar *path = g_build_filename(gq_bindir, name, nullptr);
		load_config_from_file(path, FALSE);
		return;
		}
#endif
	if (g_str_equal(id, "metadata_key"))
		{
		struct MetadataPaneDialog
		{
			GenericDialog *gd;
			GtkWidget *key_entry;
			GtkWidget *title_entry;
			GtkWidget *ok_button;
		};

		auto *mpd = g_new0(MetadataPaneDialog, 1);
		mpd->gd = generic_dialog_new(_("Add metadata pane"), "add_metadata_pane", nullptr, FALSE,
		                             +[](GenericDialog *gd, gpointer) { generic_dialog_close(gd); }, mpd);
		g_signal_connect(mpd->gd->dialog, "destroy", G_CALLBACK(+[](GtkWidget *, gpointer data)
			{
			g_free(data);
			}), mpd);

		generic_dialog_add_message(mpd->gd, nullptr, _("Add metadata pane"),
		                           _("Enter any XMP, EXIF, or IPTC metadata key."), FALSE);
		mpd->ok_button = generic_dialog_add_button(mpd->gd, GQ_ICON_OK, "OK", +[](GenericDialog *, gpointer data)
			{
			auto *mpd = static_cast<MetadataPaneDialog *>(data);
			const gchar *key = gtk_editable_get_text(GTK_EDITABLE(mpd->key_entry));
			const gchar *title_text = gtk_editable_get_text(GTK_EDITABLE(mpd->title_entry));
			if (!key || (!g_str_has_prefix(key, "Xmp.") && !g_str_has_prefix(key, "Exif.") && !g_str_has_prefix(key, "Iptc."))) return; // NOTRANSLATE: Metadata key defined by the file format.

			g_autofree gchar *description = exif_get_description_by_key(key);
			const gchar *title = (title_text && *title_text) ? title_text : ((description && *description) ? description : key);
			static guint pane_number = 0;
			g_autofree gchar *id = g_strdup_printf("metadata_%08x_%u", g_str_hash(key), ++pane_number);
			g_autofree gchar *config = g_markup_printf_escaped(
				"<gq><layout id='_current_'><bar><pane_exif id='%s' title='%s' expanded='true'>"
				"<entry key='%s' if_set='false' editable='%s' /></pane_exif></bar></layout></gq>",
				id, title, key, g_str_has_prefix(key, "Xmp.") ? "true" : "false"); // NOTRANSLATE: Metadata key defined by the file format.
			load_config_from_buf(config, strlen(config), FALSE);
			generic_dialog_close(mpd->gd);
			}, TRUE);
		generic_dialog_add_button(mpd->gd, GQ_ICON_HELP, _("Help"), +[](GenericDialog *, gpointer)
			{
			help_window_show("GuideSidebarsInfo.html#AddingMetadataKeyPane"); // NOTRANSLATE: Documentation filename.
			}, FALSE);

		GtkWidget *table = pref_table_new(mpd->gd->vbox, 2, 2, FALSE, TRUE);
		pref_table_label(table, 0, 0, _("Key:"), GTK_ALIGN_END);
		mpd->key_entry = gtk_entry_new();
		gtk_entry_set_placeholder_text(GTK_ENTRY(mpd->key_entry), "Xmp.dc.title"); // NOTRANSLATE: Metadata key defined by the file format.
		gtk_widget_set_sensitive(mpd->ok_button, FALSE);
		g_signal_connect(mpd->key_entry, "changed", G_CALLBACK(+[](GtkEditable *editable, gpointer data)
			{
			auto *mpd = static_cast<MetadataPaneDialog *>(data);
			const gchar *key = gtk_editable_get_text(editable);
			gtk_widget_set_sensitive(mpd->ok_button, g_str_has_prefix(key, "Xmp.") || // NOTRANSLATE: Metadata key defined by the file format.
			                                             g_str_has_prefix(key, "Exif.") || // NOTRANSLATE: Metadata key defined by the file format.
			                                             g_str_has_prefix(key, "Iptc.")); // NOTRANSLATE: Metadata key defined by the file format.
			}), mpd);
		gtk_widget_set_size_request(mpd->key_entry, 320, -1);
		gtk_grid_attach(GTK_GRID(table), mpd->key_entry, 1, 0, 1, 1);
		generic_dialog_attach_default(mpd->gd, mpd->key_entry);

		pref_table_label(table, 0, 1, _("Pane title:"), GTK_ALIGN_END);
		mpd->title_entry = gtk_entry_new();
		gtk_entry_set_placeholder_text(GTK_ENTRY(mpd->title_entry), _("Automatic"));
		gtk_grid_attach(GTK_GRID(table), mpd->title_entry, 1, 1, 1, 1);
		gtk_window_present(GTK_WINDOW(mpd->gd->dialog));
		return;
		}
	const gchar *config = bar_pane_get_default_config(id);

	if (config) load_config_from_buf(config, strlen(config), FALSE);
}


static void bar_menu_popup(GtkWidget *widget)
{
	GtkWidget *expander = nullptr;

	if (!g_object_get_data(G_OBJECT(widget), "bar_data"))
		{
		GtkWidget *bar = widget;
		do
			{
			bar = gtk_widget_get_parent(bar);
			}
		while (bar && !g_object_get_data(G_OBJECT(bar), "bar_data"));
		if (!bar) return;

		expander = widget;
		}

	bool display_height_option = false;
	if (expander)
		{
		GtkWidget *pane = gtk_expander_get_child(GTK_EXPANDER(expander));
		auto *pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));

		display_height_option = pd && pd->pane_set_height;
		}

	popup_menu_bar(expander, display_height_option);
}


static gboolean bar_menu_expander_common(GtkWidget *widget, guint button)
{
	if (button == GDK_BUTTON_SECONDARY)
		{
		bar_menu_popup(widget);
		return TRUE;
		}
	return FALSE;
}

static void bar_menu_expander_gesture_cb(GtkGestureClick *gesture, gint, gdouble, gdouble, gpointer)
{
	GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
	bar_menu_expander_common(widget, gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(gesture)));
}

static void bar_expander_cb(GObject *object, GParamSpec *, gpointer)
{
	GtkExpander *expander;

	expander = GTK_EXPANDER(object);
	GtkWidget *child = gtk_expander_get_child(expander);

	if (gtk_expander_get_expanded(expander))
		{
		gtk_widget_set_vexpand_set(GTK_WIDGET(expander), FALSE);
		gtk_widget_set_visible(child, TRUE);
		}
	else
		{
		gtk_widget_set_vexpand(GTK_WIDGET(expander), FALSE);
		gtk_widget_set_visible(child, FALSE);
		}
}

static GtkWidget *bar_menu_add_button_new(GtkWidget *toolbar)
{
	GtkWidget *button = gtk_menu_button_new();
	GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
	GtkWidget *image = ui_image_new_from_icon_name(GQ_ICON_ADD);
	GtkWidget *label = gtk_label_new(_("Add"));
	g_autoptr(GMenu) menu_model = g_menu_new();

	for (const KnownPanes &pane : known_panes)
		{
#if HAVE_LUA
		if (g_str_equal(pane.id, "darktable") || g_str_equal(pane.id, "rawtherapee") || g_str_equal(pane.id, "art"))
			{
			if (g_str_equal(pane.id, "art"))
				{
				g_autofree gchar *decoder = g_build_filename(gq_bindir, "rawtherapee-info.py", nullptr); // NOTRANSLATE: Installed shared profile decoder filename.
				if (!g_file_test(decoder, G_FILE_TEST_IS_REGULAR)) continue;
				}
			g_autofree gchar *python = g_find_program_in_path("python3");
			g_autofree gchar *config_name = g_strconcat(pane.id, "-sidebar.xml", nullptr);
			g_autofree gchar *script_name = g_strconcat(pane.id, "-status.lua", nullptr);
			g_autofree gchar *helper_name = g_strconcat(pane.id, "-info.py", nullptr);
			g_autofree gchar *config = g_build_filename(gq_bindir, config_name, nullptr);
			g_autofree gchar *script = g_build_filename(gq_bindir, script_name, nullptr);
			g_autofree gchar *helper = g_build_filename(gq_bindir, helper_name, nullptr);
			if (!python || !g_file_test(config, G_FILE_TEST_IS_REGULAR) ||
			    !g_file_test(script, G_FILE_TEST_IS_REGULAR) || !g_file_test(helper, G_FILE_TEST_IS_REGULAR)) continue;
			}
#endif
		g_autoptr(GMenuItem) item = g_menu_item_new(_(pane.title), nullptr);
		g_menu_item_set_action_and_target_value(item, "bar.add-pane", g_variant_new_string(pane.id));
		g_menu_append_item(menu_model, item);
		}

	g_autoptr(GMenuItem) metadata_item = g_menu_item_new(_("Metadata key…"), nullptr);
	g_menu_item_set_action_and_target_value(metadata_item, "bar.add-pane", g_variant_new_string("metadata_key"));
	g_menu_append_item(menu_model, metadata_item);

	GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu_model));

	GSimpleActionGroup *action_group = g_simple_action_group_new();
	GSimpleAction *action = g_simple_action_new("add-pane", G_VARIANT_TYPE_STRING);
	g_signal_connect(action, "activate", G_CALLBACK(bar_expander_add_action_cb), nullptr);
	g_action_map_add_action(G_ACTION_MAP(action_group), G_ACTION(action));
	g_object_unref(action);

	gtk_box_append(GTK_BOX(content), image);
	gtk_box_append(GTK_BOX(content), label);
	gtk_menu_button_set_child(GTK_MENU_BUTTON(button), content);
	gtk_widget_set_tooltip_text(button, _("Add Pane"));
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);
	gtk_widget_insert_action_group(button, "bar", G_ACTION_GROUP(action_group));
	g_object_set_data_full(G_OBJECT(button), "bar-action-group", action_group, g_object_unref);

	gtk_box_append(GTK_BOX(toolbar), button);

	return button;
}


static void bar_pane_set_fd(PaneData *pd, FileData *fd)
{
	if (!pd) return;

	file_data_unref(pd->fd);
	pd->fd = file_data_ref(fd);

	if (pd->pane_update) pd->pane_update(pd->widget);
}

void bar_set_fd(GtkWidget *bar, FileData *fd)
{
	auto *bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd) return;

	file_data_unref(bd->fd);
	bd->fd = file_data_ref(fd);

	for (GtkWidget *expander = gtk_widget_get_first_child(bd->vbox);
	     expander;
	     expander = gtk_widget_get_next_sibling(expander))
		{
		GtkWidget *widget = gtk_expander_get_child(GTK_EXPANDER(expander));

		auto *pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(widget), "pane_data"));
		bar_pane_set_fd(pd, fd);
		}

	gtk_label_set_text(GTK_LABEL(bd->label_file_name), bd->fd ? bd->fd->name : "");
}

void bar_notify_selection(GtkWidget *bar, gint count)
{
	auto *bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd) return;

	for (GtkWidget *expander = gtk_widget_get_first_child(bd->vbox);
	     expander;
	     expander = gtk_widget_get_next_sibling(expander))
		{
		GtkWidget *widget = gtk_expander_get_child(GTK_EXPANDER(expander));

		auto *pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(widget), "pane_data"));
		if (pd && pd->pane_notify_selection)
			{
			pd->pane_notify_selection(widget, count);
			}
		}
}

gboolean bar_event(GtkWidget *bar, GdkEvent *event)
{
	auto *bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd) return FALSE;

	for (GtkWidget *child = gtk_widget_get_first_child(bd->vbox);
	    child;
	    child = gtk_widget_get_next_sibling(child))
		{
		GtkWidget *widget = gtk_expander_get_child(GTK_EXPANDER(child));

		auto *pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(widget), "pane_data"));
		if (pd && pd->pane_event && pd->pane_event(widget, event))
			{
			return TRUE;
			}
		}

	return FALSE;
}

GtkWidget *bar_find_pane_by_id(GtkWidget *bar, PaneType type, const gchar *id)
{
	if (!id || !id[0]) return nullptr;

	if (!bar)
		{
		return nullptr;
		}

	auto *bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd) return nullptr;

	for (GtkWidget *child = gtk_widget_get_first_child(bd->vbox);
	    child;
	    child = gtk_widget_get_next_sibling(child))
		{
		GtkWidget *widget = gtk_expander_get_child(GTK_EXPANDER(child));

		auto *pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(widget), "pane_data"));
		if (pd && type == pd->type && strcmp(id, pd->id) == 0)
			{
			return widget;
			}
		}

	return nullptr;
}

void bar_clear(GtkWidget *bar)
{
	BarData *bd;

	bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd) return;

	while (GtkWidget *child = gtk_widget_get_first_child(bd->vbox))
		{
		gtk_box_remove(GTK_BOX(bd->vbox), child);
		}
}

void bar_write_config(GtkWidget *bar, RcString &rc)
{
	if (!bar) return;

	auto *bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd) return;

	WRITE_NL(); WRITE_STRING("<bar ");
	WRITE_BOOL_FULL("enabled", gtk_widget_get_visible(bar));
	WRITE_INT(*bd, width);
	WRITE_INT(*bd, sidebar_width);
	WRITE_STRING(">");

	rc.indent++;
	WRITE_NL(); WRITE_STRING("<clear/>");

	for (GtkWidget *expander = gtk_widget_get_first_child(bd->vbox);
	    expander;
	    expander = gtk_widget_get_next_sibling(expander))
		{
		GtkWidget *widget = gtk_expander_get_child(GTK_EXPANDER(expander));

		auto *pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(widget), "pane_data"));
		if (!pd) continue;

		pd->expanded = gtk_expander_get_expanded(GTK_EXPANDER(expander));

		if (pd->pane_set_height)
			pd->pane_set_height(widget);

		if (pd->pane_write_config)
			pd->pane_write_config(widget, rc);
		}

	rc.indent--;
	WRITE_NL(); WRITE_STRING("</bar>");
}

static gboolean bar_expander_tooltip_cb(GtkWidget *expander, gint, gint y, gboolean keyboard_mode, GtkTooltip *tooltip, gpointer)
{
	GtkWidget *title = gtk_expander_get_label_widget(GTK_EXPANDER(expander));
	graphene_rect_t bounds;
	if (keyboard_mode || !title || !gtk_widget_compute_bounds(title, expander, &bounds)) return FALSE;
	if (y < bounds.origin.y || y >= (bounds.origin.y + bounds.size.height)) return FALSE;

	GdkRectangle area = {0, static_cast<gint>(bounds.origin.y), gtk_widget_get_width(expander), static_cast<gint>(bounds.size.height)};
	gtk_tooltip_set_tip_area(tooltip, &area);
	gtk_tooltip_set_text(tooltip, _("Expand or collapse pane"));
	return TRUE;
}

void bar_add(GtkWidget *bar, GtkWidget *pane)
{
	auto bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	auto pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));

	if (!bd) return;
	if (!pd) return;

	pd->lw = bd->lw;

	GtkWidget *expander = gtk_expander_new(nullptr);
	DEBUG_NAME(expander);
	gtk_widget_set_has_tooltip(expander, TRUE);
	g_signal_connect(expander, "query-tooltip", G_CALLBACK(bar_expander_tooltip_cb), nullptr);
	if (pd && pd->title)
		{
		gtk_widget_set_hexpand(pd->title, TRUE);
		gtk_widget_set_halign(pd->title, GTK_ALIGN_FILL);
		gtk_expander_set_label_widget(GTK_EXPANDER(expander), pd->title);
		}

	gtk_box_append(GTK_BOX(bd->vbox), expander);

	GtkGesture *gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_SECONDARY);
	g_signal_connect(gesture, "released", G_CALLBACK(bar_menu_expander_gesture_cb), bd);
	gtk_widget_add_controller(expander, GTK_EVENT_CONTROLLER(gesture));
	g_signal_connect(expander, "notify::expanded", G_CALLBACK(bar_expander_cb), pd);

	gtk_expander_set_child(GTK_EXPANDER(expander), pane);

	gtk_expander_set_expanded(GTK_EXPANDER(expander), pd->expanded);
	bar_expander_cb(G_OBJECT(expander), nullptr, pd);

	if (bd->fd) bar_pane_set_fd(pd, bd->fd);
}

void bar_populate_default(GtkWidget *)
{
	const gchar *populate_id[] = {"histogram", "title", "keywords", "comment", "rating", "exif"};

	for (const gchar *id : populate_id)
		{
		const gchar *config = bar_pane_get_default_config(id);
		if (config) load_config_from_buf(config, strlen(config), FALSE);
		}
}

static void bar_capture_width(BarData *bd)
{
	auto *paned = GTK_PANED(bd->lw->utility_paned);
	bd->width = gtk_paned_get_position(paned);
	bd->sidebar_width = gtk_widget_get_width(GTK_WIDGET(paned)) - bd->width;
}

static void bar_paned_position_changed_cb(GObject *, GParamSpec *, gpointer data)
{
	auto *bar = static_cast<GtkWidget *>(data);
	auto *bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd || bd->restore_id || !gtk_widget_get_mapped(bar)) return;
	bar_capture_width(bd);
}

static void bar_restore_width_cb(GtkWidget *bar, gpointer data)
{
	auto *bd = static_cast<BarData *>(data);
	if (bd->restore_id) return;
	bd->restore_applied = FALSE;
	bd->restore_id = gtk_widget_add_tick_callback(bar,
		[](GtkWidget *, GdkFrameClock *, gpointer data) -> gboolean
			{
			auto *bd = static_cast<BarData *>(data);
			auto *lw = bd->lw;
			const int width = gtk_widget_get_width(lw->utility_paned);
			if (width <= 0 || lw->sort_manager_restore_id) return G_SOURCE_CONTINUE;
			// The Sort Manager is installed after plugin discovery at startup.
			// Wait for its final allocation before interpreting the saved geometry.
			if (lw->bar_sort_enabled && !lw->bar_sort) return G_SOURCE_CONTINUE;
			if (lw->bar_sort && gtk_widget_get_visible(lw->bar_sort) &&
			    width != gtk_paned_get_position(GTK_PANED(lw->sort_manager_paned))) return G_SOURCE_CONTINUE;
			if (!bd->restore_applied)
				{
				const int position = bd->sidebar_width > 0 ? std::max(0, width - bd->sidebar_width) : bd->width;
				gtk_paned_set_position(GTK_PANED(lw->utility_paned), position);
				bd->restore_applied = TRUE;
				return G_SOURCE_CONTINUE;
				}
			bar_capture_width(bd);
			bd->restore_id = 0;
			return G_SOURCE_REMOVE;
			}, bd, nullptr);
}

void bar_close(GtkWidget *bar)
{
	BarData *bd;

	bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
	if (!bd) return;

	widget_remove_from_parent(bd->widget);
}

static void bar_destroy(gpointer data)
{
	auto bd = static_cast<BarData *>(data);

	file_data_unref(bd->fd);
	g_free(bd);
}

GtkWidget *bar_new(LayoutWindow *lw)
{
	BarData *bd;
	GtkWidget *box;
	GtkWidget *tbar;
	GtkWidget *add_box;

	bd = g_new0(BarData, 1);

	bd->lw = lw;

	bd->widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	DEBUG_NAME(bd->widget);
	g_object_set_data_full(G_OBJECT(bd->widget), "bar_data", bd, bar_destroy);

	g_signal_connect_object(G_OBJECT(lw->utility_paned), "notify::position",
	                        G_CALLBACK(bar_paned_position_changed_cb), bd->widget, GConnectFlags(0));

	bd->width = SIDEBAR_DEFAULT_WIDTH;
	bd->sidebar_width = SIDEBAR_DEFAULT_WIDTH;
	g_signal_connect(bd->widget, "map", G_CALLBACK(bar_restore_width_cb), bd);

	box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	DEBUG_NAME(box);

	bd->label_file_name = gtk_label_new("");
	gtk_label_set_ellipsize(GTK_LABEL(bd->label_file_name), PANGO_ELLIPSIZE_END);
	gtk_label_set_selectable(GTK_LABEL(bd->label_file_name), TRUE);
	gtk_label_set_xalign(GTK_LABEL(bd->label_file_name), 0.5);
	gtk_label_set_yalign(GTK_LABEL(bd->label_file_name), 0.5);

	gtk_widget_set_hexpand(bd->label_file_name, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(bd->label_file_name, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(box))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(box), bd->label_file_name);

	GtkGesture *gesture = gtk_gesture_click_new();
	gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture), GDK_BUTTON_SECONDARY);
	gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
	g_signal_connect(gesture, "pressed", G_CALLBACK(bar_file_name_menu_cb), bd);
	gtk_widget_add_controller(box, GTK_EVENT_CONTROLLER(gesture));

	gtk_box_append(GTK_BOX(bd->widget), box);

	GtkWidget *scrolled = gtk_scrolled_window_new();
	DEBUG_NAME(scrolled);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
		GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(bd->widget))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(bd->widget))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(bd->widget), scrolled);


	bd->vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), bd->vbox);
	gtk_widget_remove_css_class(gtk_widget_get_first_child(scrolled), "frame");

	add_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	DEBUG_NAME(add_box);
	gtk_widget_set_valign(add_box, GTK_ALIGN_START);
	gtk_box_append(GTK_BOX(bd->widget), add_box);
	tbar = pref_toolbar_new(add_box);
	bar_menu_add_button_new(tbar);

	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
	return bd->widget;
}


GtkWidget *bar_update_from_config(GtkWidget *bar, const gchar **attribute_names, const gchar **attribute_values, LayoutWindow *, gboolean startup)
{
	gboolean enabled = TRUE;
	gint width = SIDEBAR_DEFAULT_WIDTH;
	gint sidebar_width = -1;

	while (*attribute_names)
		{
		const gchar *option = *attribute_names++;
		const gchar *value = *attribute_values++;

		if (READ_BOOL_FULL("enabled", enabled)) continue;
		if (READ_INT_FULL("width", width)) continue;
		if (READ_INT_FULL("sidebar_width", sidebar_width)) continue;

		config_file_error((std::string("Unknown attribute: ") + option + " = " + value).c_str()); // NOTRANSLATE: Diagnostic message.
		}

	if (startup)
		{
		auto *bd = static_cast<BarData *>(g_object_get_data(G_OBJECT(bar), "bar_data"));
		bd->width = std::max(0, width);
		bd->sidebar_width = sidebar_width;
		if (gtk_widget_get_mapped(bar)) bar_restore_width_cb(bar, bd);
		}

	gtk_widget_set_visible(bar, enabled);

	return bar;
}

static bool bar_pane_common_event(GtkWidget *, GdkEvent *)
{
	return false;
}

void bar_pane_common_init(PaneData &pane, const gchar *id, const gchar *title, gboolean expanded, PaneType type)
{
	pane.pane_event = bar_pane_common_event;

	pane.title = gtk_label_new(nullptr);
	pref_label_bold(pane.title, TRUE, FALSE);
	gtk_label_set_ellipsize(GTK_LABEL(pane.title), PANGO_ELLIPSIZE_END);

	pane.expanded = expanded;
	pane.id = g_strdup(id);
	pane.type = type;

	bar_pane_set_title(pane, title);
}

void bar_pane_common_free(PaneData &pane)
{
	g_free(pane.id);
	file_data_unref(pane.fd);
}

void bar_pane_common_write_config(const PaneData &pane, RcString &rc)
{
	WRITE_CHAR(pane, id);
	WRITE_CHAR_FULL("title", gtk_label_get_text(GTK_LABEL(pane.title)));
	WRITE_BOOL(pane, expanded);
}

bool bar_pane_common_update_from_config(PaneData &pd, const gchar *option, const gchar *value, gchar **title)
{
	return bar_pane_common_read_from_config(option, value, &pd.id, title, pd.expanded);
}

bool bar_pane_common_read_from_config(const gchar *option, const gchar *value, gchar **id, gchar **title, gboolean &expanded)
{
	return READ_CHAR_FULL("id", *id)
	    || READ_CHAR_FULL("title", *title)
	    || READ_BOOL_FULL("expanded", expanded);
}

void bar_pane_update_from_config(GtkWidget *pane, const gchar **attribute_names, const gchar **attribute_values)
{
	auto *pd = static_cast<PaneData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	if (!pd || !pd->pane_update_from_config) return;

	pd->pane_update_from_config(pane, attribute_names, attribute_values);

	GtkWidget *expander_box = gtk_widget_get_parent(pd->widget);
	GtkWidget *expander = gtk_widget_get_parent(expander_box);
	gtk_expander_set_expanded(GTK_EXPANDER(expander), pd->expanded);

	pd->pane_update(pane);
}

const gchar *bar_pane_translate_title(PaneType type, const gchar *id, const gchar *title)
{
	const auto pane = std::find_if(std::cbegin(known_panes), std::cend(known_panes),
	                               [type, id](const KnownPanes &pane){ return pane.type == type && strcmp(pane.id, id) == 0; });
	if (pane == std::cend(known_panes)) return title;

	// Saved default titles from before the Description label was introduced.
	const bool legacy_description_title = type == PANE_COMMENT && strcmp(id, "comment") == 0 &&
	                                      (g_strcmp0(title, "Comment") == 0 || g_strcmp0(title, _("Comment")) == 0); // NOTRANSLATE: Legacy configuration value.
	if (title && *title && strcmp(pane->title, title) != 0 && !legacy_description_title) return title;

	return _(pane->title);
}

void bar_pane_set_title(PaneData &pd, const gchar *title)
{
	const gchar *tr_title = bar_pane_translate_title(pd.type, pd.id, title);

	gtk_label_set_text(GTK_LABEL(pd.title), tr_title);
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
