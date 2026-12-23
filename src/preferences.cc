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

#include "preferences.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <config.h>

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gdk/gdk.h>
#ifdef GDK_WINDOWING_X11
#include <gdk/x11/gdkx.h>
#endif
#include <gio/gio.h>
#include <glib-object.h>

#if HAVE_LCMS
#  include <lcms2.h>
#endif

#include <pango/pango.h>

#if HAVE_LUA
#include "glua.h"
#endif

#include "accelerators.h"
#include "actions.h"
#include "archives.h"
#include "bar-keywords.h"
#include "cache.h"
#include "color-label.h"
#include "color-man.h"
#include "date-time.h"
#include "editors.h"
#include "filedata.h"
#include "filefilter.h"
#include "fullscreen.h"
#include "geometry.h"
#include "image.h"
#include "img-view.h"
#include "intl.h"
#include "keyword-tree-file.h"
#include "layout-util.h"
#include "layout.h"
#include "main-defines.h"
#include "main.h"
#include "metadata.h"
#include "misc.h"
#include "options.h"
#include "osd.h"
#include "pixbuf-renderer.h"
#include "pixbuf-util.h"
#include "rcfile.h"
#include "search.h"
#include "slideshow.h"
#if HAVE_SPELL
#  include "spell.h"
#endif
#include "third-party/zonedetect.h"
#include "toolbar.h"
#include "trash.h"
#include "ui-fileops.h"
#include "ui-misc.h"
#include "ui-tabcomp.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "video-player.h"
#include "window-fullscreen.h"
#include "window-position.h"
#include "window.h"

namespace
{

#define GQ_ICC_LOCAL "/usr/local/share/color/icc/"
#define GQ_ICC_SYSTEM "/usr/share/color/icc/"

constexpr gint SLIDESHOW_DELAY = SLIDESHOW_MIN_SECONDS * SLIDESHOW_SUBSECOND_PRECISION;

constexpr gint PRE_FORMATTED_COLUMNS = 5;
constexpr gint KEYWORD_DIALOG_WIDTH = 400;

constexpr GqSize thumb_size_list[] =
{
	{ 24, 24 },
	{ 32, 32 },
	{ 48, 48 },
	{ 64, 64 },
	{ 96, 72 },
	{ 96, 96 },
	{ 128, 96 },
	{ 128, 128 },
	{ 160, 120 },
	{ 160, 160 },
	{ 192, 144 },
	{ 192, 192 },
	{ 256, 192 },
	{ 256, 256 },
};

struct TZData
{
	GenericDialog *gd;
	GCancellable *cancellable;

	GtkWidget *progress;
	GFile *tmp_g_file;
	GFile *timezone_database_gq;
	gchar *timezone_database_user;
};

void tz_data_free(TZData *tz)
{
	if (!tz) return;

	g_free(tz->timezone_database_user);
	g_free(tz);
}

struct ActionItem
{
	ActionItem(const gchar *name, const gchar *label)
	    : name(name)
	    , label(label)
	{}

	bool has_name(const gchar *name) const
	{
		return g_strcmp0(this->name.c_str(), name) == 0;
	}

	bool has_label(const gchar *label) const
	{
		return g_strcmp0(this->label.c_str(), label) == 0;
	}

	std::string name; /* GAction terminology */
	std::string label;
};

const gchar *get_action_label(const gchar *action_name)
{
	const gchar *label = get_description_for_action_name(action_name);
	if (label) return label;

	if (!strchr(action_name, '.'))
		{
		g_autofree gchar *window_action_name = g_strdup_printf("win.%s", action_name);
		label = get_description_for_action_name(window_action_name);
		if (label) return label;

		g_autofree gchar *app_action_name = g_strdup_printf("app.%s", action_name);
		label = get_description_for_action_name(app_action_name);
		if (label) return label;
		}

	return action_name;
}

/**
 * @brief Get a list of menu actions
 * @returns std::vector<ActionItem>
 *
 * The list generated is used in programmable mouse buttons 8 and 9.
 */
std::vector<ActionItem> get_action_items()
{
	LayoutWindow *lw = get_current_layout();
	if (!lw) return {};

	std::vector<ActionItem> list_duplicates;
	const auto action_to_list_duplicates = [&list_duplicates](GAction *action)
	{
		const gchar *action_name = g_action_get_name(action);
		const gchar *label = get_action_label(action_name);

		list_duplicates.emplace_back(action_name, label);
	};
	layout_actions_foreach(lw, action_to_list_duplicates);

	/* Use the shortest name i.e. ignore -Alt versions. Sort makes the shortest first in the list */
	static const auto action_item_compare_names = [](const ActionItem &a, const ActionItem &b)
	{
		return a.name < b.name;
	};
	std::sort(list_duplicates.begin(), list_duplicates.end(), action_item_compare_names);

	/* Ignore duplicate entries */
	std::vector<ActionItem> list_unique;
	for (const ActionItem &action_item : list_duplicates)
		{
		const auto action_item_has_label = [&label = action_item.label](const ActionItem &action_item)
		{
			return action_item.label == label;
		};
		if (std::none_of(list_unique.cbegin(), list_unique.cend(), action_item_has_label))
			{
			list_unique.push_back(action_item);
			}
		}

	return list_unique;
}


GtkWidget *keyword_text;
GtkWidget *keyword_tree_file_entry;

enum {
	FE_ENABLE,
	FE_EXTENSION,
	FE_DESCRIPTION,
	FE_CLASS,
	FE_WRITABLE,
	FE_ALLOW_SIDECAR
};

enum {
	AE_ACTION,
	AE_KEY,
	AE_DESCRIPTION,
	AE_ACCEL,
	AE_ICON
};

/* config memory values */
ConfOptions *c_options = nullptr;


#ifdef DEBUG
gint debug_c;
#endif

GtkWidget *configwindow = nullptr;
GtkWidget *accel_conflicts_window = nullptr;
GtkTextBuffer *accel_conflicts_buffer = nullptr;
GListStore *filter_store = nullptr;


struct FilterRow
{
	GObject parent;
	FilterEntry *entry;
};

struct FilterRowClass
{
	GObjectClass parent_class;
};

G_DEFINE_TYPE(FilterRow, filter_row, G_TYPE_OBJECT)

void filter_row_class_init(FilterRowClass *)
{
}

void filter_row_init(FilterRow *)
{
}

FilterRow *filter_row_new(FilterEntry *entry)
{
	auto *row = static_cast<FilterRow *>(g_object_new(filter_row_get_type(), nullptr));
	row->entry = entry;
	return row;
}

struct AccelRow
{
	GObject parent;
	gchar *action;
	gchar *key;
	gchar *description;
	gchar *icon;
};

struct AccelRowClass
{
	GObjectClass parent_class;
};

G_DEFINE_TYPE(AccelRow, accel_row, G_TYPE_OBJECT)

void accel_row_finalize(GObject *object)
{
	auto *row = reinterpret_cast<AccelRow *>(object);
	g_free(row->action);
	g_free(row->key);
	g_free(row->description);
	g_free(row->icon);
	G_OBJECT_CLASS(accel_row_parent_class)->finalize(object);
}

void accel_row_class_init(AccelRowClass *klass)
{
	G_OBJECT_CLASS(klass)->finalize = accel_row_finalize;
}

void accel_row_init(AccelRow *)
{
}

AccelRow *accel_row_new(const gchar *action, const gchar *key, const gchar *description, const gchar *icon)
{
	auto *row = static_cast<AccelRow *>(g_object_new(accel_row_get_type(), nullptr));
	row->action = g_strdup(action);
	row->key = g_strdup(key);
	row->description = g_strdup(description);
	row->icon = g_strdup(icon);
	return row;
}

GListStore *accel_store = nullptr;
guint accel_reload_idle_id = 0;
bool accel_reloading = false;

GtkWidget *date_time_format_entry;
GtkWidget *safe_delete_path_entry;
GtkWidget *thumbnail_cache_path_entry;
GtkWidget *thumbnail_cache_default_button;
GtkWidget *thumbnail_cache_custom_button;

GtkWidget *color_profile_input_file_entry[COLOR_PROFILE_INPUTS];
GtkWidget *color_profile_input_name_entry[COLOR_PROFILE_INPUTS];
GtkWidget *color_profile_screen_file_entry;
GtkWidget *external_preview_select_entry;
GtkWidget *external_preview_extract_entry;

GtkWidget *sidecar_ext_entry;
GtkWidget *color_label_entries[COLOR_LABEL_COUNT];
GtkWidget *help_search_engine_entry;

#ifdef DEBUG
GtkWidget *log_window_command_entry;
#endif

enum {
	CONFIG_WINDOW_DEF_WIDTH =		700,
	CONFIG_WINDOW_DEF_HEIGHT =	600
};

} // namespace

static void config_tab_keywords_save();

/*
 *-----------------------------------------------------------------------------
 * option widget callbacks (private)
 *-----------------------------------------------------------------------------
 */

static void zoom_increment_cb(GtkSpinButton *spin, gpointer data)
{
	auto *option = static_cast<gint *>(data);

	*option = static_cast<gint>((gtk_spin_button_get_value(spin) * 100.0) + 0.01);
}

static void slideshow_delay_hours_cb(GtkSpinButton *spin, gpointer data)
{
	auto *option = static_cast<gint *>(data);

	const gint mins_secs_tenths = *option %
	        (3600 * SLIDESHOW_SUBSECOND_PRECISION);

	const gint delay = (gtk_spin_button_get_value(spin) *
	                    (3600 * SLIDESHOW_SUBSECOND_PRECISION)) +
	        mins_secs_tenths;

	*option = delay > 0 ? delay : SLIDESHOW_DELAY;
}

static void slideshow_delay_minutes_cb(GtkSpinButton *spin, gpointer data)
{
	auto *option = static_cast<gint *>(data);

	const gint hours = *option / (3600 * SLIDESHOW_SUBSECOND_PRECISION);
	const gint secs_tenths = *option % (60 * SLIDESHOW_SUBSECOND_PRECISION);

	const gint delay = (hours * (3600 * SLIDESHOW_SUBSECOND_PRECISION)) +
	        (gtk_spin_button_get_value(spin) *
	         (60 * SLIDESHOW_SUBSECOND_PRECISION) + secs_tenths);

	*option = delay > 0 ? delay : SLIDESHOW_DELAY;
}

static void slideshow_delay_seconds_cb(GtkSpinButton *spin, gpointer data)
{
	auto *option = static_cast<gint *>(data);

	const gint hours_mins = *option / (60 * SLIDESHOW_SUBSECOND_PRECISION);

	const gint delay = (hours_mins * (60 * SLIDESHOW_SUBSECOND_PRECISION)) +
	        static_cast<gint>((gtk_spin_button_get_value(spin) *
	                           static_cast<gdouble>(SLIDESHOW_SUBSECOND_PRECISION)) + 0.01);

	*option = delay > 0 ? delay : SLIDESHOW_DELAY;
}

/*
 *-----------------------------------------------------------------------------
 * sync program to config window routine (private)
 *-----------------------------------------------------------------------------
 */

/**
 * @brief Reusable helper functions
 */
void config_entry_to_option(GtkWidget *entry, gchar **option, gchar *(*func)(const gchar *))
{
	g_free(*option);
	*option = nullptr;

	const char *buf = gtk_editable_get_text(GTK_EDITABLE(entry));
	if (buf && buf[0] != '\0')
		{
		if (func)
			*option = func(buf);
		else
			*option = g_strdup(buf);
		}
}

static gchar *thumbnail_cache_parent_normalize(const gchar *text)
{
	g_autofree gchar *expanded = expand_tilde(text);
	return g_canonicalize_filename(expanded, nullptr);
}

static void config_window_apply(const ConfOptions *c_options)
{
	gboolean refresh = FALSE;
	const bool date_format_changed = g_strcmp0(options->date_time_format, gtk_editable_get_text(GTK_EDITABLE(date_time_format_entry))) != 0;
	if (date_format_changed)
		{
		config_entry_to_option(date_time_format_entry, &options->date_time_format, nullptr);
		refresh = TRUE;
		}

	config_entry_to_option(safe_delete_path_entry, &options->file_ops.safe_delete_path, remove_trailing_slash);

	if (options->file_filter.show_hidden_files != c_options->file_filter.show_hidden_files) refresh = TRUE;
	if (options->file_filter.dot_prefix_hidden_files != c_options->file_filter.dot_prefix_hidden_files) refresh = TRUE;
	if (options->file_filter.show_parent_directory != c_options->file_filter.show_parent_directory) refresh = TRUE;
	if (options->file_filter.show_dot_directory != c_options->file_filter.show_dot_directory) refresh = TRUE;
	if (options->file_filter.disable_file_extension_checks != c_options->file_filter.disable_file_extension_checks) refresh = TRUE;
	if (options->file_filter.disable != c_options->file_filter.disable) refresh = TRUE;
	if (options->file_sort.case_sensitive != c_options->file_sort.case_sensitive) refresh = TRUE;

	options->file_ops.confirm_delete = c_options->file_ops.confirm_delete;
	options->file_ops.enable_delete_key = c_options->file_ops.enable_delete_key;
	options->file_ops.confirm_move_to_trash = c_options->file_ops.confirm_move_to_trash;
	options->file_ops.confirm_delete_dir = c_options->file_ops.confirm_delete_dir;
	options->file_ops.confirm_move_dir_to_trash = c_options->file_ops.confirm_move_dir_to_trash;
	options->file_ops.use_system_trash = c_options->file_ops.use_system_trash;
	options->file_ops.no_trash = c_options->file_ops.no_trash;
	options->file_ops.safe_delete_folder_maxsize = c_options->file_ops.safe_delete_folder_maxsize;
	const bool sidebar_location_changed = options->sidebars_with_tools != c_options->sidebars_with_tools;
	options->sidebars_with_tools = c_options->sidebars_with_tools;
	options->save_window_positions = c_options->save_window_positions;
	options->save_window_workspace = c_options->save_window_workspace;
	options->save_window_monitor = c_options->save_window_monitor;
	options->save_window_fullscreen = c_options->save_window_fullscreen;
	options->save_dialog_window_positions = c_options->save_dialog_window_positions;
	options->hide_window_decorations = c_options->hide_window_decorations;
	options->show_window_ids = c_options->show_window_ids;
	options->image.scroll_reset_method = c_options->image.scroll_reset_method;
	options->image.zoom_2pass = c_options->image.zoom_2pass;
	options->image.fit_window_to_image = c_options->image.fit_window_to_image;
	options->image.limit_window_size = c_options->image.limit_window_size;
	options->image.zoom_to_fit_allow_expand = c_options->image.zoom_to_fit_allow_expand;
	options->image.allow_overscroll = c_options->image.allow_overscroll;
	options->image.nearest_above_200 = c_options->image.nearest_above_200;
	options->image.max_window_size = c_options->image.max_window_size;
	options->image.limit_autofit_size = c_options->image.limit_autofit_size;
	options->image.max_autofit_size = c_options->image.max_autofit_size;
	options->image.max_enlargement_size = c_options->image.max_enlargement_size;
	options->image.tile_size = c_options->image.tile_size;
	options->progressive_key_scrolling = c_options->progressive_key_scrolling;
	options->keyboard_scroll_step = c_options->keyboard_scroll_step;

	if (options->thumbnails.size != c_options->thumbnails.size
	    || options->thumbnails.quality != c_options->thumbnails.quality)
		{
		thumb_format_changed = TRUE;
		refresh = TRUE;
		}
	gchar *cache_dir = options->thumbnails.cache_dir;
	if (options->thumbnails.memory_cache_size != c_options->thumbnails.memory_cache_size ||
	    options->thumbnails.background_generation != c_options->thumbnails.background_generation ||
	    options->thumbnails.enable_caching != c_options->thumbnails.enable_caching) refresh = TRUE;
	options->thumbnails = c_options->thumbnails;
	options->thumbnails.cache_dir = cache_dir;
	if (gtk_check_button_get_active(GTK_CHECK_BUTTON(thumbnail_cache_default_button)))
		{
		g_clear_pointer(&options->thumbnails.cache_dir, g_free);
		}
	else
		{
		config_entry_to_option(thumbnail_cache_path_entry, &options->thumbnails.cache_dir, thumbnail_cache_parent_normalize);
		}

	options->file_filter = c_options->file_filter;

	options->file_sort = c_options->file_sort;

	gchar **label_names[] = {&options->color_labels.red, &options->color_labels.yellow, &options->color_labels.green,
	                        &options->color_labels.blue, &options->color_labels.purple};
	bool labels_changed = options->color_labels.enabled != c_options->color_labels.enabled;
	options->color_labels.enabled = c_options->color_labels.enabled;
	for (int i = 0; i < COLOR_LABEL_COUNT; ++i)
		{
		labels_changed |= g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(color_label_entries[i])), color_label_name(i + 1)) != 0;
		config_entry_to_option(color_label_entries[i], label_names[i], nullptr);
		}
	refresh |= labels_changed;
	config_entry_to_option(sidecar_ext_entry, &options->sidecar.ext, nullptr);
	sidecar_ext_parse(options->sidecar.ext);

	options->slideshow = c_options->slideshow;

	options->mousewheel_scrolls = c_options->mousewheel_scrolls;
	options->show_birdseye = c_options->show_birdseye;
	g_free(options->image_click_command);
	options->image_click_command = g_strdup(c_options->image_click_command);
	g_free(options->image_click_command_standalone);
	options->image_click_command_standalone = g_strdup(c_options->image_click_command_standalone);
	g_autofree gchar *video_player = g_strdup(c_options->image_l_click_video_editor);
	g_free(options->image_l_click_video_editor);
	options->image_l_click_video_editor = g_steal_pointer(&video_player);

	options->file_ops.enable_in_place_rename = c_options->file_ops.enable_in_place_rename;

	options->image.tile_cache_max = c_options->image.tile_cache_max;
	options->image.image_cache_max = c_options->image.image_cache_max;
	options->image.jpeg_decode_memory_limit = c_options->image.jpeg_decode_memory_limit;

	options->image.zoom_quality = c_options->image.zoom_quality;

	options->image.zoom_increment = c_options->image.zoom_increment;

	options->image.zoom_style = c_options->image.zoom_style;

	options->image.enable_read_ahead = c_options->image.enable_read_ahead;
	options->image.read_ahead_images = c_options->image.read_ahead_images;
	options->image.read_ahead_until_full = c_options->image.read_ahead_until_full;

	if (options->image.use_custom_border_color != c_options->image.use_custom_border_color
	    || options->image.use_custom_border_color_in_fullscreen != c_options->image.use_custom_border_color_in_fullscreen
	    || !gdk_rgba_equal(&options->image.border_color, &c_options->image.border_color))
		{
		options->image.use_custom_border_color_in_fullscreen = c_options->image.use_custom_border_color_in_fullscreen;
		options->image.use_custom_border_color = c_options->image.use_custom_border_color;
		options->image.border_color = c_options->image.border_color;
		layout_colors_update();
		view_window_colors_update();
		}

	options->image.alpha_color_1 = c_options->image.alpha_color_1;
	options->image.alpha_color_2 = c_options->image.alpha_color_2;

	options->fullscreen = c_options->fullscreen;
	fullscreen_saver_update();

	for (gint i = 0; i < OVERLAY_SCREEN_DISPLAY_PROFILE_COUNT ; i++)
		{
		if (c_options->image_overlay_n[i].template_string)
			{
			g_free(options->image_overlay_n[i].template_string);
			options->image_overlay_n[i].template_string = g_strdup(c_options->image_overlay_n[i].template_string);
			}
		options->image_overlay_n[i].x = c_options->image_overlay_n[i].x;
		options->image_overlay_n[i].y = c_options->image_overlay_n[i].y;
		options->image_overlay_n[i].text_color = c_options->image_overlay_n[i].text_color;
		options->image_overlay_n[i].background = c_options->image_overlay_n[i].background;
		if (c_options->image_overlay_n[i].font)
			{
			g_free(options->image_overlay_n[i].font);
			options->image_overlay_n[i].font = g_strdup(c_options->image_overlay_n[i].font);
			}
		}

	options->update_on_time_change = c_options->update_on_time_change;

	options->duplicates_similarity_threshold = c_options->duplicates_similarity_threshold;
	options->rot_invariant_sim = c_options->rot_invariant_sim;

	if (options->tree_descend_subdirs != c_options->tree_descend_subdirs) refresh = TRUE;
	options->tree_descend_subdirs = c_options->tree_descend_subdirs;

	options->view_dir_list_single_click_enter = c_options->view_dir_list_single_click_enter;
	options->circular_selection_lists = c_options->circular_selection_lists;
	options->auto_next_folder = c_options->auto_next_folder;

	options->open_recent_list_maxsize = c_options->open_recent_list_maxsize;
	options->recent_collections_list_maxsize = c_options->recent_collections_list_maxsize;
	options->recent_folder_image_list_maxsize = c_options->recent_folder_image_list_maxsize;
	options->dnd_icon_size = c_options->dnd_icon_size;
	options->clipboard_selection = c_options->clipboard_selection;
	options->dnd_default_action = c_options->dnd_default_action;

	options->metadata = c_options->metadata;

	static const auto get_stereo_mode = [](gint mode, const ConfOptions::Stereo::ModeOptions &mode_options)
	{
		return (mode & (PR_STEREO_HORIZ | PR_STEREO_VERT | PR_STEREO_FIXED | PR_STEREO_ANAGLYPH | PR_STEREO_HALF)) |
		       (mode_options.mirror_right ? PR_STEREO_MIRROR_RIGHT : 0) |
		       (mode_options.flip_right   ? PR_STEREO_FLIP_RIGHT : 0) |
		       (mode_options.mirror_left  ? PR_STEREO_MIRROR_LEFT : 0) |
		       (mode_options.flip_left    ? PR_STEREO_FLIP_LEFT : 0) |
		       (mode_options.swap         ? PR_STEREO_SWAP : 0) |
		       (mode_options.temp_disable ? PR_STEREO_TEMP_DISABLE : 0);
	};
	options->stereo.mode = get_stereo_mode(c_options->stereo.mode, c_options->stereo.tmp);
	options->stereo.fsmode = get_stereo_mode(c_options->stereo.fsmode, c_options->stereo.fstmp);
	options->stereo.enable_fsmode = c_options->stereo.enable_fsmode;
	options->stereo.fixed_size = c_options->stereo.fixed_size;
	options->stereo.fixed_left = c_options->stereo.fixed_left;
	options->stereo.fixed_right = c_options->stereo.fixed_right;

	options->show_predefined_keyword_tree = c_options->show_predefined_keyword_tree;
	options->expand_menu_toolbar = c_options->expand_menu_toolbar;
	options->hamburger_menu = c_options->hamburger_menu;
	options->color_scheme = c_options->color_scheme;

	options->selectable_bars = c_options->selectable_bars;

	options->marks_save = c_options->marks_save;
	options->with_rename = c_options->with_rename;
	options->collections_duplicates = c_options->collections_duplicates;
	options->hide_window_in_fullscreen = c_options->hide_window_in_fullscreen;
	options->hide_osd_in_fullscreen = c_options->hide_osd_in_fullscreen;
	config_entry_to_option(help_search_engine_entry, &options->help_search_engine, nullptr);

	options->external_preview.enable = c_options->external_preview.enable;
	config_entry_to_option(external_preview_select_entry, &options->external_preview.select, nullptr);
	config_entry_to_option(external_preview_extract_entry, &options->external_preview.extract, nullptr);

	options->read_metadata_in_idle = c_options->read_metadata_in_idle;

	options->star_rating = c_options->star_rating;

	options->threads.duplicates = c_options->threads.duplicates > 0 ? c_options->threads.duplicates : -1;


#ifdef DEBUG
	set_debug_level(debug_c);
	config_entry_to_option(log_window_command_entry, &options->log_window.action, nullptr);
	options->log_window.timer_data = c_options->log_window.timer_data;
	set_debug_timing(options->log_window.timer_data);
	options->log_window_lines = c_options->log_window_lines;
#endif

#if HAVE_LCMS
	for (int i = 0; i < COLOR_PROFILE_INPUTS; i++)
		{
		config_entry_to_option(color_profile_input_name_entry[i], &options->color_profile.input_name[i], nullptr);
		config_entry_to_option(color_profile_input_file_entry[i], &options->color_profile.input_file[i], nullptr);
		}
	config_entry_to_option(color_profile_screen_file_entry, &options->color_profile.screen_file, nullptr);
	options->color_profile.use_x11_screen_profile = c_options->color_profile.use_x11_screen_profile;
	if (options->color_profile.render_intent != c_options->color_profile.render_intent)
		{
		options->color_profile.render_intent = c_options->color_profile.render_intent;
		color_man_update();
		}
#endif

	options->mouse_button_8 = c_options->mouse_button_8;
	options->mouse_button_9 = c_options->mouse_button_9;

	config_tab_keywords_save();

	image_options_sync();
	if (sidebar_location_changed) layout_window_foreach([](LayoutWindow *lw) { layout_style_set(lw, -1, nullptr); });

	if (refresh)
		{
		filter_rebuild();
		if (labels_changed || date_format_changed) layout_window_foreach([](LayoutWindow *lw) { layout_refresh(lw); });
		else layout_refresh(nullptr);
		}

	toolbar_apply(TOOLBAR_MAIN);
	toolbar_apply(TOOLBAR_STATUS);
	color_scheme_apply();
}

static void accel_conflicts_window_update();

/*
 *-----------------------------------------------------------------------------
 * config window main button callbacks (private)
 *-----------------------------------------------------------------------------
 */

static void config_window_close_cb(GtkWidget *, gpointer)
{
	g_clear_handle_id(&accel_reload_idle_id, g_source_remove);
	if (accel_conflicts_window)
		{
		gtk_window_destroy(GTK_WINDOW(accel_conflicts_window));
		accel_conflicts_window = nullptr;
		accel_conflicts_buffer = nullptr;
		}
	gtk_window_destroy(GTK_WINDOW(configwindow));
	configwindow = nullptr;
	g_clear_object(&filter_store);
	g_clear_object(&accel_store);
}

static void config_window_help_cb(GtkWidget *, gpointer data)
{
	auto notebook = static_cast<GtkWidget *>(data);
	gint i;

	static const gchar *html_section[] =
	{
	"GuideOptionsGeneral.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsImage.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsOSD.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsWindow.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsKeyboard.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsFiltering.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsMetadata.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsKeywords.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsColor.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsStereo.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsBehavior.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsToolbar.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsToolbar.html", // NOTRANSLATE: Documentation filename.
	"GuideOptionsAdvanced.html" // NOTRANSLATE: Documentation filename.
	};

	i = gtk_notebook_get_current_page(GTK_NOTEBOOK(notebook));
	help_window_show(html_section[i]);
}

static gboolean config_window_delete(GtkWidget *, gpointer)
{
	config_window_close_cb(nullptr, nullptr);
	return TRUE;
}

static void config_window_ok_cb(GtkWidget *widget, gpointer data)
{
	auto notebook = static_cast<GtkNotebook *>(data);

	LayoutWindow *lw = layout_window_first();

	lw->options.preferences_window.rect = widget_get_root_origin_geometry(widget);
	lw->options.preferences_window.page_number = gtk_notebook_get_current_page(notebook);

	if (!date_time_format_is_valid(gtk_editable_get_text(GTK_EDITABLE(date_time_format_entry))))
		{
		warning_dialog(_("Invalid date and time format"),
		               _("Use supported strftime conversions, or leave the format empty to use the locale default."),
		               GQ_ICON_DIALOG_WARNING, configwindow);
		return;
		}

	const gchar *cache_parent = gtk_editable_get_text(GTK_EDITABLE(thumbnail_cache_path_entry));
	if (gtk_check_button_get_active(GTK_CHECK_BUTTON(thumbnail_cache_custom_button)) && !*cache_parent)
		{
		warning_dialog(_("Choose a cache parent folder"), _("Please select a parent folder for the custom Geeqie cache."),
		               GQ_ICON_DIALOG_WARNING, configwindow);
		return;
		}
	if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(thumbnail_cache_default_button)) && *cache_parent)
		{
		g_autofree gchar *parent = thumbnail_cache_parent_normalize(cache_parent);
		g_autofree gchar *root = g_build_filename(parent, "geeqie-cache", nullptr);
		if (!cache_prepare_thumbnail_directory(root, true))
			{
			warning_dialog(_("Unable to use cache folder"),
			               _("Geeqie could not create its cache folder, or an existing geeqie-cache folder is not identified as a Geeqie cache. Choose another parent folder."),
			               GQ_ICON_DIALOG_WARNING, configwindow);
			return;
			}
		}

	const gchar *keyword_path = gtk_editable_get_text(GTK_EDITABLE(keyword_tree_file_entry));
	if (g_strcmp0(keyword_path, options->keyword_tree_file ? options->keyword_tree_file : "") != 0)
		{
		g_autoptr(GError) error = nullptr;
		if (!keyword_tree_file_select(keyword_path, &error))
			{
			warning_dialog(_("Unable to select keyword-tree file"), error->message, GQ_ICON_DIALOG_WARNING, configwindow);
			return;
			}
		}

	config_window_apply(c_options);
	layout_util_sync(lw);
	save_options(options);
	config_window_close_cb(nullptr, nullptr);
}

/*
 *-----------------------------------------------------------------------------
 * config window setup (private)
 *-----------------------------------------------------------------------------
 */

static void quality_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto *option = static_cast<GdkInterpType *>(data);

	switch (gtk_drop_down_get_selected(drop_down))
		{
		case 0:
		default:
			*option = GDK_INTERP_NEAREST;
			break;
		case 1:
			*option = GDK_INTERP_TILES;
			break;
		case 2:
			*option = GDK_INTERP_BILINEAR;
			break;
		}
}

static void dnd_default_action_selection_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto option = static_cast<gint *>(data);

	switch (gtk_drop_down_get_selected(drop_down))
		{
		case 0:
		default:
			*option = DND_ACTION_ASK;
			break;
		case 1:
			*option = DND_ACTION_COPY;
			break;
		case 2:
			*option = DND_ACTION_MOVE;
			break;
		}
}
static void clipboard_selection_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto *option = static_cast<ClipboardSelection *>(data);

	switch (gtk_drop_down_get_selected(drop_down))
		{
		case 0:
			*option = CLIPBOARD_PRIMARY;
			break;
		case 1:
			*option = CLIPBOARD_CLIPBOARD;
			break;
		case 2:
			*option = CLIPBOARD_BOTH;
			break;
		default:
			*option = CLIPBOARD_BOTH;
		}
}

static void add_quality_menu(GtkWidget *table, gint column, gint row, const gchar *text,
                             GdkInterpType option, GdkInterpType *option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);

	static const char *strings[] = {
	    _("Nearest (worst, but fastest)"),
	    _("Tiles"),
	    _("Bilinear (best, but slowest)"),
	    nullptr
	};

	guint current = 0;
	if (option == GDK_INTERP_NEAREST) current = 0;
	else if (option == GDK_INTERP_TILES) current = 1;
	else if (option == GDK_INTERP_BILINEAR) current = 2;

	GtkWidget *drop_down = gtk_drop_down_new_from_strings(strings);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(quality_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, column + 1, row, 1, 1);
}

static void add_dnd_default_action_selection_menu(GtkWidget *table, gint column, gint row, const gchar *text, DnDAction option, DnDAction *option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);

	static const char *strings[] = { _("Ask"), _("Copy"), _("Move"), nullptr };

	guint current = 0;
	if (option == DND_ACTION_ASK) current = 0;
	else if (option == DND_ACTION_COPY) current = 1;
	else if (option == DND_ACTION_MOVE) current = 2;

	GtkWidget *drop_down = gtk_drop_down_new_from_strings(strings);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(dnd_default_action_selection_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, column + 1, row, 1, 1);
}

static void add_clipboard_selection_menu(GtkWidget *table, gint column, gint row, const gchar *text,
                                         ClipboardSelection option, ClipboardSelection *option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);

	static const char *strings[] = { _("Primary"), _("Clipboard"), _("Both"), nullptr };

	guint current = 0;
	if (option == CLIPBOARD_PRIMARY) current = 0;
	else if (option == CLIPBOARD_CLIPBOARD) current = 1;
	else if (option == CLIPBOARD_BOTH) current = 2;

	GtkWidget *drop_down = gtk_drop_down_new_from_strings(strings);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(clipboard_selection_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, column + 1, row, 1, 1);
}

static void zoom_style_selection_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto option = static_cast<gint *>(data);

	switch (gtk_drop_down_get_selected(drop_down))
		{
		case 0:
			*option = ZOOM_GEOMETRIC;
			break;
		case 1:
			*option = ZOOM_ARITHMETIC;
			break;
		default:
			*option = ZOOM_GEOMETRIC;
		}
}

static void add_zoom_style_selection_menu(GtkWidget *table, gint column, gint row, const gchar *text, ZoomStyle option, ZoomStyle *option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);

	static const char *strings[] = { _("Geometric"), _("Arithmetic"), nullptr };

	guint current = 0;
	if (option == ZOOM_GEOMETRIC) current = 0;
	else if (option == ZOOM_ARITHMETIC) current = 1;

	GtkWidget *drop_down = gtk_drop_down_new_from_strings(strings);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(zoom_style_selection_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, column + 1, row, 1, 1);
}

static void mouse_buttons_selection_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto option = static_cast<gchar **>(data);

	GObject *item = G_OBJECT(gtk_drop_down_get_selected_item(drop_down));
	const char *label = gtk_string_object_get_string(GTK_STRING_OBJECT(item));

	std::vector<ActionItem> list = get_action_items();
	const auto action_item_has_label = [label](const ActionItem &action_item)
	{
		return action_item.has_label(label);
	};
	const auto work = std::find_if(list.cbegin(), list.cend(), action_item_has_label);
	if (work != list.cend())
		{
		g_free(*option);
		*option = g_strdup(work->name.c_str());
		}
}

static void add_mouse_selection_menu(GtkWidget *table, gint column, gint row, const gchar *text, gchar *option, gchar **option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);

	GtkStringList *string_list = gtk_string_list_new(nullptr);
	std::vector<ActionItem> list = get_action_items();
	guint current = 0;
	guint i = 0;
	for (const ActionItem &action_item : list)
		{
		gtk_string_list_append(string_list, action_item.label.c_str());

		if (action_item.has_name(option))
			{
			current = i;
			}
		i++;
		}

	GtkWidget *drop_down = gtk_drop_down_new(G_LIST_MODEL(string_list), nullptr);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(mouse_buttons_selection_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, column + 1, row, 1, 1);
}

static void thumb_size_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	const guint n = gtk_drop_down_get_selected(drop_down);
	if (n == GTK_INVALID_LIST_POSITION) return;

	auto *option = static_cast<GqSize *>(data);

	if (n < std::size(thumb_size_list))
		{
		*option = thumb_size_list[n];
		}
	else
		{
		*option = options->thumbnails.size;
		}
}

static void add_thumb_size_menu(GtkWidget *table, gint column, gint row, const gchar *text, GqSize option, GqSize *option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);

	GtkStringList *string_list = gtk_string_list_new(nullptr);
	guint current = GTK_INVALID_LIST_POSITION;
	for (size_t i = 0; i < std::size(thumb_size_list); i++)
		{
		g_autofree gchar *buf = g_strdup_printf("%d x %d", thumb_size_list[i].width, thumb_size_list[i].height);
		gtk_string_list_append(string_list, buf);

		if (thumb_size_list[i] == option) current = i;
		}

	if (current == GTK_INVALID_LIST_POSITION)
		{
		g_autofree gchar *buf = g_strdup_printf("%s %d x %d", _("Custom"), option.width, option.height);
		gtk_string_list_append(string_list, buf);

		current = std::size(thumb_size_list);
		}

	GtkWidget *drop_down = gtk_drop_down_new(G_LIST_MODEL(string_list), nullptr);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(thumb_size_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, column + 1, row, 1, 1);
}

static void stereo_mode_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto option = static_cast<gint *>(data);

	switch (gtk_drop_down_get_selected(drop_down))
		{
		case 0:
		default:
			*option = PR_STEREO_NONE;
			break;
		case 1:
			*option = PR_STEREO_ANAGLYPH_RC;
			break;
		case 2:
			*option = PR_STEREO_ANAGLYPH_GM;
			break;
		case 3:
			*option = PR_STEREO_ANAGLYPH_YB;
			break;
		case 4:
			*option = PR_STEREO_ANAGLYPH_GRAY_RC;
			break;
		case 5:
			*option = PR_STEREO_ANAGLYPH_GRAY_GM;
			break;
		case 6:
			*option = PR_STEREO_ANAGLYPH_GRAY_YB;
			break;
		case 7:
			*option = PR_STEREO_ANAGLYPH_DB_RC;
			break;
		case 8:
			*option = PR_STEREO_ANAGLYPH_DB_GM;
			break;
		case 9:
			*option = PR_STEREO_ANAGLYPH_DB_YB;
			break;
		case 10:
			*option = PR_STEREO_HORIZ;
			break;
		case 11:
			*option = PR_STEREO_HORIZ | PR_STEREO_HALF;
			break;
		case 12:
			*option = PR_STEREO_VERT;
			break;
		case 13:
			*option = PR_STEREO_VERT | PR_STEREO_HALF;
			break;
		case 14:
			*option = PR_STEREO_FIXED;
			break;
		}
}

static void add_stereo_mode_menu(GtkWidget *parent_box, const gchar *text,
                                 gint option, gint *option_c, bool add_fixed)
{
	GtkWidget *table = pref_table_new(parent_box, 2, 1, FALSE, FALSE);

	pref_table_label(table, 0, 0, text, GTK_ALIGN_START);

	static const char *strings[] = {
	    _("Single image"),
	    _("Anaglyph Red-Cyan"),
	    _("Anaglyph Green-Magenta"),
	    _("Anaglyph Yellow-Blue"),
	    _("Anaglyph Gray Red-Cyan"),
	    _("Anaglyph Gray Green-Magenta"),
	    _("Anaglyph Gray Yellow-Blue"),
	    _("Anaglyph Dubois Red-Cyan"),
	    _("Anaglyph Dubois Green-Magenta"),
	    _("Anaglyph Dubois Yellow-Blue"),
	    _("Side by Side"),
	    _("Side by Side Half size"),
	    _("Top - Bottom"),
	    _("Top - Bottom Half size"),
	    nullptr
	};
	GtkStringList *string_list = gtk_string_list_new(strings);

	guint current = 0;
	if (option & PR_STEREO_ANAGLYPH_RC) current = 1;
	if (option & PR_STEREO_ANAGLYPH_GM) current = 2;
	if (option & PR_STEREO_ANAGLYPH_YB) current = 3;
	if (option & PR_STEREO_ANAGLYPH_GRAY_RC) current = 4;
	if (option & PR_STEREO_ANAGLYPH_GRAY_GM) current = 5;
	if (option & PR_STEREO_ANAGLYPH_GRAY_YB) current = 6;
	if (option & PR_STEREO_ANAGLYPH_DB_RC) current = 7;
	if (option & PR_STEREO_ANAGLYPH_DB_GM) current = 8;
	if (option & PR_STEREO_ANAGLYPH_DB_YB) current = 9;

	if (option & PR_STEREO_HORIZ)
		{
		current = 10;
		if (option & PR_STEREO_HALF) current = 11;
		}

	if (option & PR_STEREO_VERT)
		{
		current = 12;
		if (option & PR_STEREO_HALF) current = 13;
		}

	if (add_fixed)
		{
		gtk_string_list_append(string_list, _("Fixed position"));
		if (option & PR_STEREO_FIXED) current = 14;
		}

	GtkWidget *drop_down = gtk_drop_down_new(G_LIST_MODEL(string_list), nullptr);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(stereo_mode_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, 1, 0, 1, 1);
}

static void add_stereo_mode_options(GtkWidget *parent_box, gint mode,
                                    ConfOptions::Stereo::ModeOptions &mode_options)
{
	GtkWidget *table = pref_table_new(parent_box, 2, 2, TRUE, FALSE);
	GtkWidget *box;

	box = pref_table_box(table, 0, 0, GTK_ORIENTATION_HORIZONTAL, nullptr);
	pref_checkbox_new_int(box, _("Mirror left image"),
	                      mode & PR_STEREO_MIRROR_LEFT, &mode_options.mirror_left);
	box = pref_table_box(table, 1, 0, GTK_ORIENTATION_HORIZONTAL, nullptr);
	pref_checkbox_new_int(box, _("Flip left image"),
	                      mode & PR_STEREO_FLIP_LEFT, &mode_options.flip_left);
	box = pref_table_box(table, 0, 1, GTK_ORIENTATION_HORIZONTAL, nullptr);
	pref_checkbox_new_int(box, _("Mirror right image"),
	                      mode & PR_STEREO_MIRROR_RIGHT, &mode_options.mirror_right);
	box = pref_table_box(table, 1, 1, GTK_ORIENTATION_HORIZONTAL, nullptr);
	pref_checkbox_new_int(box, _("Flip right image"),
	                      mode & PR_STEREO_FLIP_RIGHT, &mode_options.flip_right);
	pref_checkbox_new_int(parent_box, _("Swap left and right images"),
	                      mode & PR_STEREO_SWAP, &mode_options.swap);
	pref_checkbox_new_int(parent_box, _("Disable stereo mode on single image source"),
	                      mode & PR_STEREO_TEMP_DISABLE, &mode_options.temp_disable);
}

static void add_image_click_action_menu(GtkWidget *table, gint row, const gchar *label,
                                        const ActionDef *actions, const gchar *current, gchar **pending)
{
	pref_table_label(table, 0, row, label, GTK_ALIGN_START);
	g_free(*pending);
	*pending = g_strdup(current);
	std::vector<const ActionDef *> choices;
	for (const ActionDef *action = actions; action->action_name; ++action)
		{
		if (action->parameter_type || !action->description) continue;
		const auto same_action = [action](const ActionDef *other)
			{ return g_strcmp0(action->action_name, other->action_name) == 0; };
		if (std::none_of(choices.begin(), choices.end(), same_action)) choices.push_back(action);
		}
	const auto priority = [](const ActionDef *action)
		{
		if (g_str_has_suffix(action->action_name, "-focus-image")) return 0;
		if (g_strcmp0(action->action_name, "win.main-win-next-image") == 0 ||
		    g_strcmp0(action->action_name, "win.image-win-step-next") == 0) return 1;
		return 2;
		};
	std::sort(choices.begin(), choices.end(), [priority](const ActionDef *first, const ActionDef *second)
		{
		if (priority(first) != priority(second)) return priority(first) < priority(second);
		const gint order = g_utf8_collate(_(first->description), _(second->description));
		return order ? order < 0 : g_strcmp0(first->action_name, second->action_name) < 0;
		});
	auto *items = gtk_string_list_new(nullptr);
	gtk_string_list_append(items, _("None"));
	guint selected = 0;
	for (const auto *action : choices)
		{
		const guint index = g_list_model_get_n_items(G_LIST_MODEL(items));
		gtk_string_list_append(items, _(action->description));
		g_autoptr(GtkStringObject) item = GTK_STRING_OBJECT(g_list_model_get_item(G_LIST_MODEL(items), index));
		g_object_set_data_full(G_OBJECT(item), "image-click-command", g_strdup(action->action_name), g_free);
		if (g_strcmp0(current, action->action_name) == 0) selected = index;
		}
	auto *menu = gtk_drop_down_new(G_LIST_MODEL(items), nullptr);
	gtk_drop_down_set_enable_search(GTK_DROP_DOWN(menu), TRUE);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(menu), selected);
	g_signal_connect(menu, "notify::selected", G_CALLBACK(+[](GtkDropDown *menu, GParamSpec *, gpointer data)
		{
		auto **pending = static_cast<gchar **>(data);
		auto *item = gtk_drop_down_get_selected_item(menu);
		const auto *name = item ? static_cast<const gchar *>(g_object_get_data(G_OBJECT(item), "image-click-command")) : nullptr;
		g_free(*pending);
		*pending = g_strdup(name ? name : "");
		}), pending);
	gtk_grid_attach(GTK_GRID(table), menu, 1, row, 1, 1);
}

static void add_image_click_menu(GtkWidget *table)
{
	add_image_click_action_menu(table, 0, _("Main window click action:"), get_main_actions(),
	                            options->image_click_command, &c_options->image_click_command);
	add_image_click_action_menu(table, 1, _("Image window click action:"), get_image_actions(),
	                            options->image_click_command_standalone, &c_options->image_click_command_standalone);
	gtk_widget_set_tooltip_text(table, _("Focus image allows double-click fullscreen.\n"
	                                   "Next image advances immediately, including rapid clicks, and middle click goes back.\n"
	                                   "Other actions run once per double-click interval. Dragging still pans the image."));
}

static void add_video_menu(GtkWidget *table, gint column, gint row, const gchar *text,
                           const gchar *option, gchar **option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);
	auto *button = video_player_button_new(option, option_c);
	gtk_widget_set_halign(button, GTK_ALIGN_START);
	gtk_grid_attach(GTK_GRID(table), button, column + 1, row, 1, 1);
}

static void filter_store_populate()
{
	if (!filter_store) return;
	g_list_store_remove_all(filter_store);
	for (GList *work = filter_get_list(); work; work = work->next)
		{
		auto *row = filter_row_new(static_cast<FilterEntry *>(work->data));
		g_list_store_append(filter_store, row);
		g_object_unref(row);
		}
}

static void filter_text_editing_changed(GtkEditableLabel *label, GParamSpec *, gpointer data)
{
	if (gtk_editable_label_get_editing(label)) return;
	auto *row = static_cast<FilterRow *>(g_object_get_data(G_OBJECT(label), "filter-row"));
	if (!row) return;
	const gchar *text = gtk_editable_get_text(GTK_EDITABLE(label));
	if (!text || text[0] == '\0') return;
	auto *fe = row->entry;
	if (GPOINTER_TO_INT(data) == FE_EXTENSION)
		{
		if (g_strcmp0(fe->extensions, text) == 0) return;
		g_free(fe->extensions);
		fe->extensions = g_strdup(text);
		filter_rebuild();
		}
	else
		{
		if (g_strcmp0(fe->description, text) == 0) return;
		g_free(fe->description);
		fe->description = g_strdup(text);
		}
}

static void filter_add_cb(GtkWidget *, gpointer data)
{
	filter_add_unique("description", ".new", FORMAT_CLASS_IMAGE, TRUE, FALSE, TRUE);
	filter_store_populate();
	auto *selection = GTK_SINGLE_SELECTION(data);
	for (guint position = 0; position < g_list_model_get_n_items(G_LIST_MODEL(selection)); position++)
		{
		auto *row = static_cast<FilterRow *>(g_list_model_get_item(G_LIST_MODEL(selection), position));
		const gboolean is_new = g_strcmp0(row->entry->extensions, ".new") == 0;
		g_object_unref(row);
		if (is_new)
			{
			gtk_single_selection_set_selected(selection, position);
			break;
			}
		}
}

static void filter_remove_cb(GtkWidget *, gpointer data)
{
	if (!filter_store) return;
	auto *selection = GTK_SINGLE_SELECTION(data);
	auto *row = static_cast<FilterRow *>(gtk_single_selection_get_selected_item(selection));
	if (!row) return;

	filter_remove_entry(row->entry);
	filter_rebuild();
	filter_store_populate();
}

static void filter_default_ok_cb(GenericDialog *gd, gpointer)
{
	filter_reset();
	filter_add_defaults();
	filter_rebuild();
	filter_store_populate();
	gtk_single_selection_set_selected(GTK_SINGLE_SELECTION(gd->data), 0);
}

static void filter_default_cb(GtkWidget *widget, gpointer data)
{
	GenericDialog *gd = generic_dialog_new(_("Reset filters"), "reset_filter",
	                                       widget, TRUE,
	                                       generic_dialog_dummy_cb, data);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_QUESTION, _("Reset filters"),
				   _("This will reset the file filters to the defaults.\nContinue?"), TRUE);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK", filter_default_ok_cb, TRUE);
	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void filter_disable_cb(GtkWidget *widget, gpointer data)
{
	auto frame = static_cast<GtkWidget *>(data);

	gtk_widget_set_sensitive(frame,
				 !gtk_check_button_get_active(GTK_CHECK_BUTTON(widget)));
}

static void safe_delete_view_cb(GtkWidget *, gpointer)
{
	const gchar *trash_path = gtk_editable_get_text(GTK_EDITABLE(safe_delete_path_entry));
	g_autofree gchar *files_path = g_build_filename(trash_path, "files", nullptr);
	layout_set_path(nullptr, isdir(files_path) ? files_path : trash_path);
}

static void safe_delete_clear_ok_cb(GenericDialog *, gpointer)
{
	file_util_trash_clear_async(nullptr);
}

static void safe_delete_clear_cb(GtkWidget *widget, gpointer)
{
	GenericDialog *gd = generic_dialog_new(_("Clear trash"), "clear_trash",
	                                       widget, TRUE,
	                                       generic_dialog_dummy_cb, nullptr);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_QUESTION, _("Clear trash"),
				    _("This will remove the trash contents."), FALSE);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK", safe_delete_clear_ok_cb, TRUE);

	GtkWidget *entry = gtk_entry_new();
	gtk_widget_set_can_focus(entry, FALSE);
	gtk_editable_set_editable(GTK_EDITABLE(entry), FALSE);
	if (options->file_ops.safe_delete_path) entry_set_text(GTK_ENTRY(entry), options->file_ops.safe_delete_path);
	gtk_box_append(GTK_BOX(gd->vbox), entry);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void image_overlay_template_view_changed_cb(GtkTextBuffer *buffer, gpointer data)
{
	auto **option = static_cast<gchar **>(data);

	g_free(*option);
	*option = text_buffer_get_text(buffer, TRUE);
}

static void image_overlay_default_template_ok_cb(GenericDialog *, gpointer data)
{
	auto text_view = static_cast<GtkTextView *>(data);
	GtkTextBuffer *buffer;

	set_default_image_overlay_template_string(options);
	if (!configwindow) return;

	buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
	gtk_text_buffer_set_text(buffer, options->image_overlay.template_string, -1);
}

static void image_overlay_default_template_cb(GtkWidget *widget, gpointer data)
{
	GenericDialog *gd = generic_dialog_new(_("Reset image overlay template string"),
	                                       "reset_image_overlay_template_string", widget, TRUE,
	                                       generic_dialog_dummy_cb, data);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_QUESTION, _("Reset image overlay template string"),
				   _("This will reset the image overlay template string to the default.\nContinue?"), TRUE);
	generic_dialog_add_button(gd, GQ_ICON_OK, "OK", image_overlay_default_template_ok_cb, TRUE);
	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void image_overlay_help_cb(GtkWidget *, gpointer)
{
	help_window_show("GuideOptionsOSD.html"); // NOTRANSLATE: Documentation filename.
}

static void font_dialog_done(GObject *source, GAsyncResult *result, gpointer user_data)
{
	const gint i = GPOINTER_TO_INT(user_data);
	g_free(c_options->image_overlay_n[i].font);

	g_autoptr(PangoFontDescription) desc = gtk_font_dialog_choose_font_finish(GTK_FONT_DIALOG(source), result, nullptr);
	if (desc)
		{
		c_options->image_overlay_n[i].font = pango_font_description_to_string(desc);
		}
	else
		{
		c_options->image_overlay_n[i].font = g_strdup(options->image_overlay_n[i].font);
		}
}

static void image_overlay_set_font_cb(GtkWidget *widget, gpointer data)
{
	g_autoptr(GtkFontDialog) dialog = gtk_font_dialog_new();
	gtk_font_dialog_set_title(dialog, _("Image Overlay Font"));
	gtk_font_dialog_set_modal(dialog, TRUE);

	const gint i = GPOINTER_TO_INT(data);
	g_autoptr(PangoFontDescription) desc = pango_font_description_from_string(options->image_overlay_n[i].font);

	gtk_font_dialog_choose_font(dialog, GTK_WINDOW(widget_get_toplevel(widget)),
	                            desc, nullptr, font_dialog_done, data);
}

static void show_color_dialog(const char *title, GtkWidget *widget, GdkRGBA color,
                              GAsyncReadyCallback callback, gpointer user_data)
{
	g_autoptr(GtkColorDialog) dialog = gtk_color_dialog_new();
	gtk_color_dialog_set_title(dialog, title);
	gtk_color_dialog_set_modal(dialog, TRUE);
	gtk_color_dialog_set_with_alpha(dialog, TRUE);

	gtk_color_dialog_choose_rgba(dialog, GTK_WINDOW(widget_get_toplevel(widget)),
	                             &color, nullptr, callback, user_data);
}

static void color_dialog_done(GObject *source, GAsyncResult *result, GqColor init_color, GqColor &result_color)
{
	g_autoptr(GdkRGBA) color = gtk_color_dialog_choose_rgba_finish(GTK_COLOR_DIALOG(source), result, nullptr);
	if (color)
		{
		result_color.from_gdk_rgba(*color);
		}
	else
		{
		result_color = init_color;
		}
}

static void text_color_dialog_done(GObject *source, GAsyncResult *result, gpointer user_data)
{
	const gint i = GPOINTER_TO_INT(user_data);

	color_dialog_done(source, result, options->image_overlay_n[i].text_color,
	                  c_options->image_overlay_n[i].text_color);
}

static void image_overlay_set_text_color_cb(GtkWidget *widget, gpointer data)
{
	const gint i = GPOINTER_TO_INT(data);

	show_color_dialog(_("Image Overlay Text Color"), widget,
	                  options->image_overlay_n[i].text_color.to_gdk_rgba(),
	                  text_color_dialog_done, data);
}

static void bg_color_dialog_done(GObject *source, GAsyncResult *result, gpointer user_data)
{
	const gint i = GPOINTER_TO_INT(user_data);

	color_dialog_done(source, result, options->image_overlay_n[i].background,
	                  c_options->image_overlay_n[i].background);
}

static void image_overlay_set_background_color_cb(GtkWidget *widget, gpointer data)
{
	const gint i = GPOINTER_TO_INT(data);

	show_color_dialog(_("Image Overlay Background Color"), widget,
	                  options->image_overlay_n[i].background.to_gdk_rgba(),
	                  bg_color_dialog_done, data);
}

static void accel_store_populate()
{
	if (!accel_store)
		{
		return;
		}

	GKeyFile *kf = get_keyfile_merged();

	if (!kf)
		{
		return;
		}

#if HAVE_LUA
	const auto lua_actions = lua_actions_list();
#endif

	gsize n_groups = 0;
	g_auto(GStrv) groups = g_key_file_get_groups(kf, &n_groups);
	g_autoptr(GHashTable) listed_actions = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, nullptr);

	for (gsize i = 0; i < n_groups; i++)
		{
		g_autofree gchar *accels = g_key_file_get_string(kf, groups[i], "accels", nullptr);

		const char *description = get_description_for_action_name(groups[i]);
		const char *icon_name = get_icon_for_action_name(groups[i]);
		constexpr auto plugin_action_prefix = "win.main-win-plugin-run::";
		if (g_str_has_prefix(groups[i], plugin_action_prefix))
			{
			const EditorDescription *editor = get_editor_by_command(groups[i] + strlen(plugin_action_prefix));
			if (editor)
				{
				description = editor->comment && *editor->comment ? editor->comment : editor->name;
				icon_name = editor->icon && *editor->icon ? editor->icon : GQ_ICON_MISSING_IMAGE;
				}
			}

#if HAVE_LUA
		std::string lua_description;
		for (const auto &script : lua_actions)
			{
			if (std::string("win.") + script.id == groups[i])
				{
				lua_description = script.name;
				description = lua_description.c_str();
				break;
				}
			}
#endif
		if (!description)
			{
			description = "UNKNOWN";
			}

		auto *row = accel_row_new(groups[i], accels ? accels : "", description, icon_name);
		g_list_store_append(accel_store, row);
		g_object_unref(row);
		g_hash_table_add(listed_actions, g_strdup(groups[i]));
		}

	for (const EditorDescription *editor : editor_list_get())
		{
		g_autofree gchar *action = g_strdup_printf("win.main-win-plugin-run::%s", editor->key);
		if (g_hash_table_contains(listed_actions, action)) continue;

		const gchar *description = editor->comment && *editor->comment ? editor->comment : editor->name;
		const gchar *icon_name = editor->icon && *editor->icon ? editor->icon : GQ_ICON_MISSING_IMAGE;
		auto *row = accel_row_new(action, editor->hotkey ? editor->hotkey : "", description, icon_name);
		g_list_store_append(accel_store, row);
		g_object_unref(row);
		}
#if HAVE_LUA
	for (const auto &script : lua_actions)
		{
		const std::string action = "win." + script.id;
		if (g_hash_table_contains(listed_actions, action.c_str())) continue;
		auto *row = accel_row_new(action.c_str(), "", script.name.c_str(), GQ_ICON_RUN);
		g_list_store_append(accel_store, row);
		g_object_unref(row);
		}
#endif

}

static gboolean accel_reload_and_apply_cb(gpointer)
{
	accel_reload_idle_id = 0;
	accel_reloading = true;
	accel_map_load_merged();
	reload_registered_accels(GTK_APPLICATION(g_application_get_default()), get_keyfile_merged());
	editor_plugin_accels_reload();
	// GTK may restore window focus after the dialog closes. Release the focused
	// row while it is still parented, before removing the list items.
	GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(configwindow));
	if (focus && gtk_widget_get_ancestor(focus, GTK_TYPE_COLUMN_VIEW))
		{
		gtk_window_set_focus(GTK_WINDOW(configwindow), nullptr);
		}
	g_list_store_remove_all(accel_store);
	accel_store_populate();
	accel_conflicts_window_update();
	accel_reloading = false;
	return G_SOURCE_REMOVE;
}

static void accel_reload_and_apply()
{
	// Rebuilding the list must wait until editing and dialog event handling finish.
	if (!accel_reload_idle_id)
		{
		accel_reload_idle_id = g_idle_add(accel_reload_and_apply_cb, nullptr);
		}
}

static gchar *accel_normalize(const gchar *accelerator)
{
	guint key = 0;
	GdkModifierType modifiers = GDK_NO_MODIFIER_MASK;
	gtk_accelerator_parse(accelerator, &key, &modifiers);
	return key ? gtk_accelerator_name(key, modifiers) : nullptr;
}

static GHashTable *accel_normalized_set(const gchar *accelerators)
{
	auto *set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, nullptr);
	g_auto(GStrv) accelerator_list = g_strsplit(accelerators ? accelerators : "", ";", -1);
	for (gchar **accelerator = accelerator_list; *accelerator; accelerator++)
		{
		g_strstrip(*accelerator);
		g_autofree gchar *normalized = accel_normalize(*accelerator);
		if (normalized) g_hash_table_add(set, g_steal_pointer(&normalized));
		}
	return set;
}

static gchar *accel_remove_conflicts(const gchar *accelerators, GHashTable *conflicts)
{
	g_autoptr(GString) result = g_string_new(nullptr);
	g_auto(GStrv) accelerator_list = g_strsplit(accelerators ? accelerators : "", ";", -1);
	for (gchar **accelerator = accelerator_list; *accelerator; accelerator++)
		{
		g_strstrip(*accelerator);
		g_autofree gchar *normalized = accel_normalize(*accelerator);
		if (!normalized || g_hash_table_contains(conflicts, normalized)) continue;
		if (result->len > 0) g_string_append_c(result, ';');
		g_string_append(result, *accelerator);
		}
	return g_string_free(g_steal_pointer(&result), FALSE);
}

static gchar *accel_action_window(const gchar *action)
{
	if (g_str_has_prefix(action, "bookmark.")) return g_strdup("bookmark.");
	if (!g_str_has_prefix(action, "win.")) return nullptr;
	const gchar *window_end = g_strstr_len(action, -1, "-win-");
	return window_end ? g_strndup(action, window_end + strlen("-win-") - action) : nullptr;
}

static bool accel_actions_share_window(const gchar *action1, const gchar *action2)
{
	// View-specific shortcuts take precedence only while their view has focus.
	if (action_uses_context_shortcut(action1) != action_uses_context_shortcut(action2)) return false;
	/* Application actions are active in every Geeqie window. */
	if (g_str_has_prefix(action1, "app.") || g_str_has_prefix(action2, "app.")) return true;

	g_autofree gchar *window1 = accel_action_window(action1);
	g_autofree gchar *window2 = accel_action_window(action2);
	if (!window1 || !window2) return g_strcmp0(action1, action2) == 0;
	return g_strcmp0(window1, window2) == 0;
}

static std::vector<AccelRow *> accel_conflicting_rows(const AccelRow *edited_row, const gchar *accelerators)
{
	std::vector<AccelRow *> rows;
	g_autoptr(GHashTable) requested = accel_normalized_set(accelerators);
	for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(accel_store)); i++)
		{
		auto *row = static_cast<AccelRow *>(g_list_model_get_item(G_LIST_MODEL(accel_store), i));
		if (row != edited_row && accel_actions_share_window(edited_row->action, row->action))
			{
			g_autoptr(GHashTable) assigned = accel_normalized_set(row->key);
			GHashTableIter iter;
			gpointer accelerator;
			g_hash_table_iter_init(&iter, requested);
			while (g_hash_table_iter_next(&iter, &accelerator, nullptr))
				{
				if (g_hash_table_contains(assigned, accelerator))
					{
					rows.push_back(row);
					break;
					}
				}
			}
		g_object_unref(row);
		}
	return rows;
}

static gchar *accel_existing_conflicts_message()
{
	g_autoptr(GString) conflicts = g_string_new(nullptr);
	const guint n_rows = g_list_model_get_n_items(G_LIST_MODEL(accel_store));
	for (guint i = 0; i < n_rows; i++)
		{
		auto *row1 = static_cast<AccelRow *>(g_list_model_get_item(G_LIST_MODEL(accel_store), i));
		g_autoptr(GHashTable) assigned1 = accel_normalized_set(row1->key);
		for (guint j = i + 1; j < n_rows; j++)
			{
			auto *row2 = static_cast<AccelRow *>(g_list_model_get_item(G_LIST_MODEL(accel_store), j));
			if (accel_actions_share_window(row1->action, row2->action))
				{
				g_autoptr(GHashTable) assigned2 = accel_normalized_set(row2->key);
				GHashTableIter iter;
				gpointer accelerator;
				g_hash_table_iter_init(&iter, assigned1);
				while (g_hash_table_iter_next(&iter, &accelerator, nullptr))
					{
					if (g_hash_table_contains(assigned2, accelerator))
						{
						g_string_append_printf(conflicts, "%s: %s / %s\n", static_cast<gchar *>(accelerator), row1->action, row2->action);
						}
					}
				}
			g_object_unref(row2);
			}
		g_object_unref(row1);
		}
	return conflicts->len > 0 ? g_string_free(g_steal_pointer(&conflicts), FALSE) : nullptr;
}

static gboolean accel_conflicts_window_close_cb(GtkWindow *window, gpointer)
{
	gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
	return TRUE;
}

static void accel_conflicts_window_close_button_cb(GtkWidget *, gpointer)
{
	if (accel_conflicts_window) gtk_widget_set_visible(accel_conflicts_window, FALSE);
}

static void accel_conflicts_window_update()
{
	if (!accel_conflicts_buffer) return;

	g_autofree gchar *conflicts = accel_existing_conflicts_message();
	gtk_text_buffer_set_text(accel_conflicts_buffer,
	                         conflicts ? conflicts : _("No conflicting shortcuts."), -1);
}

static void accel_conflicts_window_show(GtkWidget *parent)
{
	if (!accel_conflicts_window)
		{
		accel_conflicts_window = window_new("shortcut_conflicts", GQ_ICON_DIALOG_WARNING,
		                                    _("Shortcut conflicts"));
		DEBUG_NAME(accel_conflicts_window);
		gtk_window_set_default_size(GTK_WINDOW(accel_conflicts_window), 700, 300);
		gtk_window_set_resizable(GTK_WINDOW(accel_conflicts_window), TRUE);
		gtk_window_set_modal(GTK_WINDOW(accel_conflicts_window), FALSE);
		if (GTK_IS_WINDOW(parent))
			{
			gtk_window_set_transient_for(GTK_WINDOW(accel_conflicts_window), GTK_WINDOW(parent));
			}
		g_signal_connect(accel_conflicts_window, "close-request",
		                 G_CALLBACK(accel_conflicts_window_close_cb), nullptr);
		window_close_on_escape(accel_conflicts_window);

		GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
		gtk_widget_set_margin_top(vbox, PREF_PAD_BORDER);
		gtk_widget_set_margin_bottom(vbox, PREF_PAD_BORDER);
		gtk_widget_set_margin_start(vbox, PREF_PAD_BORDER);
		gtk_widget_set_margin_end(vbox, PREF_PAD_BORDER);
		gtk_window_set_child(GTK_WINDOW(accel_conflicts_window), vbox);

		GtkWidget *label = gtk_label_new(_("The following keyboard shortcuts have conflicting assignments:"));
		gtk_label_set_xalign(GTK_LABEL(label), 0.0);
		gtk_box_append(GTK_BOX(vbox), label);

		GtkWidget *scrolled = gtk_scrolled_window_new();
		gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), TRUE);
		gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
		                               GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
		gtk_widget_set_hexpand(scrolled, TRUE);
		gtk_widget_set_vexpand(scrolled, TRUE);
		gtk_box_append(GTK_BOX(vbox), scrolled);

		GtkWidget *text_view = gtk_text_view_new();
		gtk_text_view_set_editable(GTK_TEXT_VIEW(text_view), FALSE);
		gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(text_view), FALSE);
		gtk_text_view_set_monospace(GTK_TEXT_VIEW(text_view), TRUE);
		gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text_view), GTK_WRAP_WORD_CHAR);
		accel_conflicts_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(text_view));
		gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), text_view);

		GtkWidget *button_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
		gtk_widget_set_halign(button_box, GTK_ALIGN_END);
		gtk_box_append(GTK_BOX(vbox), button_box);
		GtkWidget *close_button = pref_button_new(button_box, GQ_ICON_CLOSE, _("Close"),
		                                          G_CALLBACK(accel_conflicts_window_close_button_cb), nullptr);
		gtk_window_set_default_widget(GTK_WINDOW(accel_conflicts_window), close_button);
		}

	accel_conflicts_window_update();
	gtk_window_present(GTK_WINDOW(accel_conflicts_window));
}

static gboolean accel_show_existing_conflicts_cb(gpointer data)
{
	auto *keyboard_page = static_cast<GtkWidget *>(data);
	if (!gtk_widget_get_mapped(keyboard_page))
		{
		g_object_set_data(G_OBJECT(keyboard_page), "conflicts-warned", nullptr);
		return G_SOURCE_REMOVE;
		}

	g_object_set_data(G_OBJECT(keyboard_page), "conflicts-warned", GINT_TO_POINTER(TRUE));

	g_autofree gchar *conflicts = accel_existing_conflicts_message();
	if (!conflicts) return G_SOURCE_REMOVE;
	GtkWidget *parent = GTK_IS_WINDOW(configwindow) ? configwindow : widget_get_toplevel(keyboard_page);
	accel_conflicts_window_show(parent);

	return G_SOURCE_REMOVE;
}

static void accel_keyboard_page_map_cb(GtkWidget *keyboard_page, gpointer)
{
	if (g_object_get_data(G_OBJECT(keyboard_page), "conflicts-warned")) return;
	g_object_set_data(G_OBJECT(keyboard_page), "conflicts-warned", GINT_TO_POINTER(TRUE));

	/* Let the Preferences window receive its compositor placement before
	 * creating the transient warning window. */
	g_timeout_add_full(G_PRIORITY_DEFAULT, 250, accel_show_existing_conflicts_cb,
	                   g_object_ref(keyboard_page), g_object_unref);
}

struct AccelReplaceData
{
	GtkEditable *label;
	std::string action;
	std::string old_accelerators;
	std::string new_accelerators;
	std::vector<std::pair<std::string, std::string>> conflicts;
};

static void accel_replace_data_free(AccelReplaceData *data)
{
	g_object_unref(data->label);
	delete data;
}

static void accel_replace_cancel_cb(GenericDialog *, gpointer data)
{
	auto *replace_data = static_cast<AccelReplaceData *>(data);
	gtk_editable_set_text(replace_data->label, replace_data->old_accelerators.c_str());
	accel_replace_data_free(replace_data);
}

static void accel_replace_ok_cb(GenericDialog *, gpointer data)
{
	auto *replace_data = static_cast<AccelReplaceData *>(data);
	g_autoptr(GHashTable) replacements = accel_normalized_set(replace_data->new_accelerators.c_str());
	bool success = true;
	for (const auto &[action, accelerators] : replace_data->conflicts)
		{
		g_autofree gchar *remaining = accel_remove_conflicts(accelerators.c_str(), replacements);
		success = update_modified_shortcut(action.c_str(), remaining) && success;
		}
	if (success) success = update_modified_shortcut(replace_data->action.c_str(), replace_data->new_accelerators.c_str());
	if (success) accel_reload_and_apply();
	accel_replace_data_free(replace_data);
}

static void accel_key_editing_changed(GtkEditableLabel *label, GParamSpec *, gpointer)
{
	if (accel_reloading) return;
	if (gtk_editable_label_get_editing(label)) return;
	auto *row = static_cast<AccelRow *>(g_object_get_data(G_OBJECT(label), "accel-row"));
	if (!row) return;
	const gchar *new_text = gtk_editable_get_text(GTK_EDITABLE(label));
	if (g_strcmp0(row->key, new_text) == 0) return;

	if (!accelerator_string_is_valid(new_text))
		{
		warning_dialog(_("Invalid shortcut"), _("The shortcut must use GTK accelerator syntax. Separate multiple shortcuts with semicolons."),
		               GQ_ICON_DIALOG_WARNING, configwindow);
		return;
		}

	const auto conflicts = accel_conflicting_rows(row, new_text);
	if (conflicts.empty())
		{
		if (update_modified_shortcut(row->action, new_text)) accel_reload_and_apply();
		return;
		}

	auto *replace_data = new AccelReplaceData{GTK_EDITABLE(g_object_ref(label)), row->action, row->key, new_text, {}};
	g_autoptr(GString) conflicting_commands = g_string_new(nullptr);
	for (const AccelRow *conflict : conflicts)
		{
		replace_data->conflicts.emplace_back(conflict->action, conflict->key);
		if (conflicting_commands->len > 0) g_string_append_c(conflicting_commands, '\n');
		g_string_append(conflicting_commands, conflict->action);
		}

	g_autofree gchar *message = g_strdup_printf(_("The shortcut is already assigned to:\n%s\n\nReplace the existing assignment?"), conflicting_commands->str);
	GtkWidget *parent = GTK_IS_WINDOW(configwindow) ? configwindow : widget_get_toplevel(GTK_WIDGET(label));
	GenericDialog *gd = generic_dialog_new(_("Shortcut conflict"), "shortcut_conflict", parent, TRUE,
	                                       accel_replace_cancel_cb, replace_data);
	gtk_window_set_modal(GTK_WINDOW(gd->dialog), TRUE);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_WARNING, _("Shortcut conflict"), message, TRUE);
	generic_dialog_add_button(gd, GQ_ICON_OK, _("Replace"), accel_replace_ok_cb, TRUE);
	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void accel_default_cb(GtkWidget *, gpointer)
{
	if (clear_modified_shortcuts()) accel_reload_and_apply();
}

static void accel_v2_ok_cb(GenericDialog *, gpointer)
{
	g_autofree gchar *path = accels_ini_filename();
	g_autoptr(GError) error = nullptr;
	if (restore_v2_shortcuts(path, &error))
		{
		accel_reload_and_apply();
		}
	else
		{
		warning_dialog(_("Unable to replace keyboard shortcuts"), error->message, GQ_ICON_DIALOG_ERROR, configwindow);
		}
}

static void accel_v2_cb(GtkWidget *widget, gpointer)
{
	GenericDialog *gd = generic_dialog_new(_("Replace keyboard shortcuts?"), "replace_v2_shortcuts", widget, TRUE, generic_dialog_dummy_cb, nullptr);
	generic_dialog_add_message(gd, GQ_ICON_DIALOG_WARNING, _("Replace keyboard shortcuts?"),
	                          _("Restore the keyboard shortcuts from Geeqie v2.9, including your saved custom shortcuts if the old accels file is available? Commands introduced later will have no shortcut. Plugin shortcuts will use saved v2.x customizations when available, or their installed defaults.\n\nThe current shortcut file will be backed up as accels.ini~. This takes effect immediately, even if you cancel Preferences."), TRUE);
	generic_dialog_add_button(gd, GQ_ICON_OK, _("Replace"), accel_v2_ok_cb, TRUE);
	gtk_window_present(GTK_WINDOW(gd->dialog));
}

static void accel_reset_cb(GtkWidget *, gpointer data)
{
	auto *selection = GTK_SINGLE_SELECTION(data);
	auto *row = static_cast<AccelRow *>(gtk_single_selection_get_selected_item(selection));
	if (row)
		{
		if (remove_modified_shortcut(row->action)) accel_reload_and_apply();
		}
}

static GtkWidget *scrolled_notebook_page(GtkWidget *notebook, const gchar *title)
{
	GtkWidget *label;
	GtkWidget *vbox;

	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_widget_set_margin_top(scrolled, PREF_PAD_BORDER);
	gtk_widget_set_margin_bottom(scrolled, PREF_PAD_BORDER);
	gtk_widget_set_margin_start(scrolled, PREF_PAD_BORDER);
	gtk_widget_set_margin_end(scrolled, PREF_PAD_BORDER);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled),
				       GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
	label = gtk_label_new(title);
	gtk_notebook_append_page(GTK_NOTEBOOK(notebook), scrolled, label);

	GtkWidget *viewport = gtk_viewport_new(nullptr, nullptr);
	gtk_widget_remove_css_class(viewport, "frame");
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), viewport);

	vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_viewport_set_child(GTK_VIEWPORT(viewport), vbox);

	return vbox;
}

static void cache_standard_cb(GtkWidget *widget, gpointer data)
{
	if (gtk_check_button_get_active(GTK_CHECK_BUTTON(widget)))
		{
		auto *option = static_cast<ConfOptions *>(data);
		option->thumbnails.spec_standard = TRUE;
		option->thumbnails.cache_into_dirs = FALSE;
		}
}

static void cache_geeqie_cb(GtkWidget *widget, gpointer data)
{
	if (gtk_check_button_get_active(GTK_CHECK_BUTTON(widget)))
		{
		auto *option = static_cast<ConfOptions *>(data);
		option->thumbnails.spec_standard = FALSE;
		option->thumbnails.cache_into_dirs = FALSE;
		}
}

static void cache_local_cb(GtkWidget *widget, gpointer data)
{
	if (gtk_check_button_get_active(GTK_CHECK_BUTTON(widget)))
		{
		auto *option = static_cast<ConfOptions *>(data);
		option->thumbnails.cache_into_dirs = TRUE;
		option->thumbnails.spec_standard = FALSE;
		}
}

static void help_search_engine_entry_icon_cb(GtkEntry *entry, GtkEntryIconPosition pos, GdkEvent *, gpointer)
{
	if (pos == GTK_ENTRY_ICON_PRIMARY)
		{
		entry_set_text(entry, HELP_SEARCH_ENGINE);
		}
	else
		{
		entry_set_text(entry, "");
		}
}

template<gunichar star_rating>
static void star_rating_icon_cb(GtkEntry *entry, GtkEntryIconPosition pos, GdkEvent *, gpointer)
{
	if (pos == GTK_ENTRY_ICON_PRIMARY)
		{
		g_autofree gchar *rating_symbol = g_strdup_printf("U+%X", star_rating);
		entry_set_text(entry, rating_symbol);
		}
	else
		{
		entry_set_text(entry, "U+");
		gtk_widget_grab_focus(GTK_WIDGET(entry));
		gtk_editable_select_region(GTK_EDITABLE(entry), 2, 2);
		}
}

static void star_rating_symbol_test_cb(GtkWidget *button, gpointer data)
{
	guint64 hex_value = 0;

	GtkWidget *hex_code_entry = gtk_widget_get_prev_sibling(button);
	const gchar *hex_code_full = gtk_editable_get_text(GTK_EDITABLE(hex_code_entry));

	g_auto(GStrv) hex_code = g_strsplit(hex_code_full, "+", 2);
	if (hex_code[0] && hex_code[1])
		{
		hex_value = strtoull(hex_code[1], nullptr, 16);
		}

	if (!hex_value || hex_value > 0x10FFFF)
		{
		hex_value = 0x003F; // Unicode 'Question Mark'
		}

	auto *option = static_cast<gunichar *>(data);
	*option = hex_value;

	g_autoptr(GString) str = g_string_new(nullptr);
	str = g_string_append_unichar(str, *option);

	GtkWidget *hex_code_label = gtk_widget_get_prev_sibling(hex_code_entry);
	gtk_label_set_text(GTK_LABEL(hex_code_label), str->str);
}

template<gunichar star_rating_default>
static void add_star_rating(GtkWidget *group, const gchar *label, gunichar star_rating, gpointer data)
{
	GtkWidget *hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(hbox, label);

	g_autoptr(GString) star_rating_str = g_string_new(nullptr);
	star_rating_str = g_string_append_unichar(star_rating_str, star_rating);
	pref_label_new(hbox, star_rating_str->str);

	GtkWidget *star_rating_entry = gtk_entry_new();
	g_autofree gchar *rating_symbol = g_strdup_printf("U+%X", star_rating);
	entry_set_text(GTK_ENTRY(star_rating_entry), rating_symbol);
	gtk_editable_set_width_chars(GTK_EDITABLE(star_rating_entry), 15);
	gtk_widget_set_tooltip_text(star_rating_entry, _("Hexadecimal representation of a Unicode character. A list of all Unicode characters may be found on the Internet."));
	ui_entry_set_icon_from_icon_name(GTK_ENTRY(star_rating_entry),
	                                  GTK_ENTRY_ICON_SECONDARY, GQ_ICON_CLEAR);
	gtk_entry_set_icon_tooltip_text(GTK_ENTRY(star_rating_entry),
	                                GTK_ENTRY_ICON_SECONDARY, _("Clear"));
	ui_entry_set_icon_from_icon_name(GTK_ENTRY(star_rating_entry),
	                                  GTK_ENTRY_ICON_PRIMARY, GQ_ICON_REVERT);
	gtk_entry_set_icon_tooltip_text(GTK_ENTRY(star_rating_entry),
	                                GTK_ENTRY_ICON_PRIMARY, _("Default"));
	g_signal_connect(GTK_ENTRY(star_rating_entry), "icon-press",
	                 G_CALLBACK(star_rating_icon_cb<star_rating_default>), nullptr);
	gtk_box_append(GTK_BOX(hbox), star_rating_entry);

	GtkWidget *button = pref_button_new(hbox, nullptr, _("Apply"),
	                                    G_CALLBACK(star_rating_symbol_test_cb), data);
	gtk_widget_set_tooltip_text(button, _("Display selected character"));
}

/* general options tab */
static void timezone_database_install_cb(GtkWidget *widget, gpointer data);

static void config_tab_general(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *vbox;
	GtkWidget *hbox;
	GtkWidget *group;
	GtkWidget *group_frame;
	GtkWidget *subgroup;
	GtkWidget *button;
	GtkWidget *ct_button;
	GtkWidget *display_cache;
	GtkWidget *table;
	GtkWidget *spin;
	gint hours;
	gint minutes;
	gint remainder;
	gdouble seconds;
	GNetworkMonitor *net_mon;
	GSocketConnectable *tz_org;
	gboolean internet_available = FALSE;

	vbox = scrolled_notebook_page(notebook, _("General"));

	group = pref_group_new(vbox, FALSE, _("Thumbnails"), GTK_ORIENTATION_VERTICAL);

	table = pref_table_new(group, 2, 2, FALSE, FALSE);
	add_thumb_size_menu(table, 0, 0, _("Size:"), options->thumbnails.size, &c_options->thumbnails.size);
	add_quality_menu(table, 0, 1, _("Quality:"), options->thumbnails.quality, &c_options->thumbnails.quality);
	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_spin_new_int(hbox, _("Thumbnail memory (MiB):"), nullptr, 1, 4096, 1,
	                  options->thumbnails.memory_cache_size, &c_options->thumbnails.memory_cache_size);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(hbox, _("Custom size: "));
	pref_spin_new_int(hbox, _("Width:"), nullptr, 1, 512, 1, options->thumbnails.size.width, &c_options->thumbnails.size.width);
	pref_spin_new_int(hbox, _("Height:"), nullptr, 1, 512, 1, options->thumbnails.size.height, &c_options->thumbnails.size.height);

	ct_button = pref_checkbox_new_int(group, _("Cache thumbnails and sim. files"),
					  options->thumbnails.enable_caching, &c_options->thumbnails.enable_caching);

	subgroup = pref_box_new(group, FALSE, GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	pref_checkbox_link_sensitivity(ct_button, subgroup);

	button = pref_checkbox_new_int(subgroup, _("Generate remaining folder thumbnails in the background"),
	                               options->thumbnails.background_generation, &c_options->thumbnails.background_generation);
	gtk_widget_set_tooltip_text(button, _("Prepare thumbnails in the disk cache after visible and nearby files.\nThe thumbnail memory limit still applies."));

	c_options->thumbnails.spec_standard = options->thumbnails.spec_standard;
	c_options->thumbnails.cache_into_dirs = options->thumbnails.cache_into_dirs;
	group_frame = pref_frame_new(subgroup, TRUE, _("Use Geeqie thumbnail style and cache"),
	                             GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	const gboolean custom_cache = options->thumbnails.cache_dir && *options->thumbnails.cache_dir;
	button = pref_radiobutton_new(group_frame, nullptr, get_default_thumbnails_cache_dir(),
	                              !options->thumbnails.spec_standard && !options->thumbnails.cache_into_dirs && !custom_cache,
	                              G_CALLBACK(cache_geeqie_cb), c_options);
	thumbnail_cache_default_button = button;

	group_frame = pref_frame_new(subgroup, TRUE,
							_("Store thumbnails local to image folder (non-standard)"),
							GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	pref_radiobutton_new(group_frame, button, "*/.thumbnails",
	                     !options->thumbnails.spec_standard && options->thumbnails.cache_into_dirs,
	                     G_CALLBACK(cache_local_cb), c_options);

	group_frame = pref_frame_new(subgroup, TRUE,
							_("Use standard thumbnail style and cache, shared with other applications"),
							GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	pref_radiobutton_new(group_frame, button, get_thumbnails_standard_cache_dir(),
	                     options->thumbnails.spec_standard && !options->thumbnails.cache_into_dirs,
	                     G_CALLBACK(cache_standard_cb), c_options);

	group_frame = pref_frame_new(subgroup, TRUE, _("Use Geeqie thumbnail style and custom folder"),
										GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);
	hbox = pref_box_new(group_frame, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	thumbnail_cache_custom_button = pref_radiobutton_new(hbox, button, nullptr,
	                              !options->thumbnails.spec_standard && !options->thumbnails.cache_into_dirs && custom_cache,
	                              G_CALLBACK(cache_geeqie_cb), c_options);
	gtk_accessible_update_property(GTK_ACCESSIBLE(thumbnail_cache_custom_button), GTK_ACCESSIBLE_PROPERTY_LABEL,
	                               _("Use Geeqie thumbnail style and custom folder"), -1);
	thumbnail_cache_path_entry = tab_completion_new(hbox, options->thumbnails.cache_dir);
	gtk_entry_set_placeholder_text(GTK_ENTRY(thumbnail_cache_path_entry), _("Parent folder"));
	gtk_widget_set_tooltip_text(thumbnail_cache_path_entry, _("Choose a parent folder. Geeqie creates a dedicated geeqie-cache subfolder for thumbnails and similarity data. Shared thumbnails keep their standard location. Existing cache files are not moved."));
	tab_completion_add_select_button(thumbnail_cache_path_entry, nullptr, TRUE, nullptr, nullptr, nullptr);

	pref_checkbox_new_int(group, _("Use EXIF thumbnails when available (EXIF thumbnails may be outdated)"),
			      options->thumbnails.use_exif, &c_options->thumbnails.use_exif);

	pref_checkbox_new_int(group, _("Thumbnail color management"),
				options->thumbnails.use_color_management, &c_options->thumbnails.use_color_management);

#if HAVE_FFMPEGTHUMBNAILER_METADATA
	pref_checkbox_new_int(group, _("Use embedded metadata in video files as thumbnails when available"),
			      options->thumbnails.use_ft_metadata, &c_options->thumbnails.use_ft_metadata);
#endif

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Color labels"), GTK_ORIENTATION_VERTICAL);
	pref_checkbox_new_int(group, _("Show color labels"), options->color_labels.enabled, &c_options->color_labels.enabled);
	GtkWidget *color_label_description = pref_label_new(group, _("Stored label text for each color:"));
	gtk_label_set_xalign(GTK_LABEL(color_label_description), 0.0);
	for (int i = 0; i < COLOR_LABEL_COUNT; ++i)
		{
		hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
		pref_label_new(hbox, color_label_title(i + 1));
		color_label_entries[i] = gtk_entry_new();
		gtk_accessible_update_property(GTK_ACCESSIBLE(color_label_entries[i]), GTK_ACCESSIBLE_PROPERTY_LABEL, color_label_title(i + 1), -1);
		gtk_editable_set_text(GTK_EDITABLE(color_label_entries[i]), color_label_name(i + 1));
		gtk_box_append(GTK_BOX(hbox), color_label_entries[i]);
		}

	group = pref_group_new(vbox, FALSE, _("Star Rating"), GTK_ORIENTATION_VERTICAL);

	c_options->star_rating = options->star_rating;

	add_star_rating<STAR_RATING_STAR>(group, _("Star character: "), options->star_rating.star,
	                                  &c_options->star_rating.star);
	add_star_rating<STAR_RATING_REJECTED>(group, _("Rejected character: "), options->star_rating.rejected,
	                                      &c_options->star_rating.rejected);

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Slide show"), GTK_ORIENTATION_VERTICAL);

	c_options->slideshow.delay = options->slideshow.delay;
	hours = options->slideshow.delay / (3600 * SLIDESHOW_SUBSECOND_PRECISION);
	remainder = options->slideshow.delay % (3600 * SLIDESHOW_SUBSECOND_PRECISION);
	minutes = remainder / (60 * SLIDESHOW_SUBSECOND_PRECISION);
	seconds = static_cast<gdouble>(remainder % (60 * SLIDESHOW_SUBSECOND_PRECISION)) /
											SLIDESHOW_SUBSECOND_PRECISION;

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);

	spin = pref_spin_new(hbox, _("Delay between image change hrs:mins:secs.dec"), nullptr,
	                     0, 23, 1.0, 0,
	                     options->slideshow.delay ? hours : 0.0,
	                     G_CALLBACK(slideshow_delay_hours_cb), &c_options->slideshow.delay);
	gtk_spin_button_set_update_policy(GTK_SPIN_BUTTON(spin), GTK_UPDATE_ALWAYS);
	spin = pref_spin_new(hbox, ":" , nullptr,
	                     0, 59, 1.0, 0,
	                     options->slideshow.delay ? minutes: 0.0,
	                     G_CALLBACK(slideshow_delay_minutes_cb), &c_options->slideshow.delay);
	gtk_spin_button_set_update_policy(GTK_SPIN_BUTTON(spin), GTK_UPDATE_ALWAYS);
	spin = pref_spin_new(hbox, ":", nullptr,
	                     SLIDESHOW_MIN_SECONDS, 59, 1.0, 1,
	                     options->slideshow.delay ? seconds : 10.0,
	                     G_CALLBACK(slideshow_delay_seconds_cb), &c_options->slideshow.delay);
	gtk_spin_button_set_update_policy(GTK_SPIN_BUTTON(spin), GTK_UPDATE_ALWAYS);

	c_options->slideshow.delay_step = options->slideshow.delay_step;
	spin = pref_spin_new(group, _("Faster/Slower step (seconds):"), nullptr,
	                     SLIDESHOW_MIN_SECONDS, SLIDESHOW_MAX_SECONDS, 0.1, 1,
	                     static_cast<gdouble>(options->slideshow.delay_step) / SLIDESHOW_SUBSECOND_PRECISION,
	                     G_CALLBACK(+[](GtkSpinButton *spin_button, gpointer data)
		                     {
		                     auto *step = static_cast<gint *>(data);
		                     *step = static_cast<gint>((gtk_spin_button_get_value(spin_button) * SLIDESHOW_SUBSECOND_PRECISION) + 0.5);
		                     }), &c_options->slideshow.delay_step);
	gtk_widget_set_tooltip_text(spin, _("Amount added to or subtracted from the slide show delay by the Slower and Faster actions. Default: 0.5 seconds."));

	pref_checkbox_new_int(group, _("Random"), options->slideshow.random, &c_options->slideshow.random);
	pref_checkbox_new_int(group, _("Repeat"), options->slideshow.repeat, &c_options->slideshow.repeat);
	pref_checkbox_new_int(group, _("Blurred image background"), options->slideshow.blurred_background, &c_options->slideshow.blurred_background);
	const gchar *transitions[] = {
		_("None"), _("Cross-fade"), _("Slide right"), _("Slide left"), _("Slide up"), _("Slide down"),
		_("Slide left/right"), _("Slide up/down"),
		_("Over up"), _("Over down"), _("Over left"), _("Over right"),
		_("Under up"), _("Under down"), _("Under left"), _("Under right"),
		_("Over up/down"), _("Over down/up"), _("Over left/right"), _("Over right/left"),
		_("Rotate left"), _("Rotate right"), _("Rotate left/right"), nullptr
	};
	static_assert(G_N_ELEMENTS(transitions) == GTK_STACK_TRANSITION_TYPE_ROTATE_LEFT_RIGHT + 2);
	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(hbox, _("Transition:"));
	auto *transition = gtk_drop_down_new_from_strings(transitions);
	c_options->slideshow.transition = options->slideshow.transition;
	gtk_drop_down_set_selected(GTK_DROP_DOWN(transition), options->slideshow.transition);
	gtk_box_append(GTK_BOX(hbox), transition);
	auto *duration = pref_spin_new_int(group, _("Transition duration (milliseconds):"), nullptr,
	                                   50, 5000, 50, options->slideshow.transition_duration,
	                                   &c_options->slideshow.transition_duration);
	gtk_widget_set_sensitive(duration, options->slideshow.transition != GTK_STACK_TRANSITION_TYPE_NONE);
	g_object_set_data(G_OBJECT(transition), "duration-widget", duration);
	g_signal_connect(transition, "notify::selected", G_CALLBACK(+[](GObject *object, GParamSpec *, gpointer data)
		{
		auto *value = static_cast<gint *>(data);
		*value = gtk_drop_down_get_selected(GTK_DROP_DOWN(object));
		auto *duration_widget = GTK_WIDGET(g_object_get_data(object, "duration-widget"));
		gtk_widget_set_sensitive(duration_widget, *value != GTK_STACK_TRANSITION_TYPE_NONE);
		}), &c_options->slideshow.transition);
	gtk_widget_set_tooltip_text(transition,
	                            _("Animate automatic slide changes after the next image is ready. Paired directions alternate between slides. Manual navigation cancels the transition."));

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Image loading and caching"), GTK_ORIENTATION_VERTICAL);

	pref_spin_new_int(group, _("Decoded image cache size (MiB):"), nullptr,
			  0, 99999, 1, options->image.image_cache_max, &c_options->image.image_cache_max);
	display_cache = pref_spin_new_int(group, _("Display tile cache per image (MiB):"), nullptr,
	                                  0, 1024, 1, options->image.tile_cache_max, &c_options->image.tile_cache_max);
	gtk_widget_set_tooltip_text(display_cache,
	                            _("Maximum memory used to cache rendered image tiles for each image view. Larger values may improve panning and repaint performance, particularly on high-resolution displays. A value of 64 MiB is recommended."));
	auto *jpeg_memory_limit = pref_spin_new_int(group, _("JPEG decode memory limit (MiB):"), nullptr,
	                                           1, 65536, 1, options->image.jpeg_decode_memory_limit, &c_options->image.jpeg_decode_memory_limit);
	gtk_widget_set_tooltip_text(jpeg_memory_limit,
	                            _("Maximum estimated memory for decoding one JPEG image. Increase this to open very large images. Additional memory is needed for rendering, caches, and other images. The default is 1024 MiB."));
	pref_checkbox_new_int(group, _("Preload nearby images"),
			      options->image.enable_read_ahead, &c_options->image.enable_read_ahead);

	auto *until_full = pref_checkbox_new_int(group, _("Preload until cache is full"),
	                                        options->image.read_ahead_until_full, &c_options->image.read_ahead_until_full);
	gtk_widget_set_tooltip_text(until_full,
	                            _("Preload images in the navigation direction until the decoded image cache budget is reached or no more images remain. The entire folder may not fit. This does not increase the cache size."));
	auto *preload_count = pref_spin_new_int(group, _("Images to preload:"), nullptr, 1, 32, 1,
	                                       options->image.read_ahead_images, &c_options->image.read_ahead_images);
	g_object_bind_property(until_full, "active", preload_count, "sensitive",
	                       static_cast<GBindingFlags>(G_BINDING_SYNC_CREATE | G_BINDING_INVERT_BOOLEAN));

	pref_checkbox_new_int(group, _("Refresh on file change"),
			      options->update_on_time_change, &c_options->update_on_time_change);


	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Color scheme"), GTK_ORIENTATION_VERTICAL);
	const char *schemes[] = {_("Follow desktop"), _("Light"), _("Dark"), nullptr};
	c_options->color_scheme = options->color_scheme;
	auto *scheme = gtk_drop_down_new_from_strings(schemes);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(scheme), c_options->color_scheme);
	gtk_widget_set_halign(scheme, GTK_ALIGN_START);
	gtk_widget_set_tooltip_text(scheme, _("Choose the interface color scheme. A command-line override remains active until Geeqie exits. Custom themes may not provide both variants."));
	gtk_box_append(GTK_BOX(group), scheme);
	g_signal_connect(scheme, "notify::selected", G_CALLBACK(+[](GObject *object, GParamSpec *, gpointer data)
		{
		auto *value = static_cast<ColorScheme *>(data);
		*value = static_cast<ColorScheme>(gtk_drop_down_get_selected(GTK_DROP_DOWN(object)));
		}), &c_options->color_scheme);

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Menu style"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("☰ style menu button (NOTE! Geeqie must be restarted for change to take effect)"),
				options->hamburger_menu, &c_options->hamburger_menu);
	gtk_widget_set_tooltip_text(group, _("Use a ☰ style menu button instead of the classic style across the top of the frame"));

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Expand toolbar"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Expand menu/toolbar (NOTE! Geeqie must be restarted for change to take effect)"),
				options->expand_menu_toolbar, &c_options->expand_menu_toolbar);
	gtk_widget_set_tooltip_text(group, _("Expand the menu/toolbar to the full width of the window"));

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Hide Selectable Bars"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Menu bar"),
				options->selectable_bars.menu_bar, &c_options->selectable_bars.menu_bar);

	pref_checkbox_new_int(group, _("Tool bar"),
				options->selectable_bars.tool_bar, &c_options->selectable_bars.tool_bar);

	pref_checkbox_new_int(group, _("Status bar"),
				options->selectable_bars.status_bar, &c_options->selectable_bars.status_bar);
	gtk_widget_set_tooltip_text(group, _("The Hide Selectable Bars menu item (default keystroke is control-backtick) will toggle the display of the bars selected here"));

	pref_spacer(group, PREF_PAD_GROUP);

	net_mon = g_network_monitor_get_default();
	tz_org = g_network_address_parse_uri(TIMEZONE_DATABASE_WEB, 80, nullptr);
	if (tz_org)
		{
		internet_available = g_network_monitor_can_reach(net_mon, tz_org, nullptr, nullptr);
		g_object_unref(tz_org);
		}

	group = pref_group_new(vbox, FALSE, _("Timezone database"), GTK_ORIENTATION_VERTICAL);
	gtk_widget_set_sensitive(group, internet_available);

	hbox = pref_box_new(group, TRUE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);

	auto *tz = g_new0(TZData, 1);
	tz->timezone_database_user = g_build_filename(get_rc_dir(), TIMEZONE_DATABASE_FILE, NULL);

	button = pref_button_new(hbox, nullptr, isfile(tz->timezone_database_user) ? _("Update") : _("Install"),
	                         G_CALLBACK(timezone_database_install_cb), tz);
	g_signal_connect_swapped(G_OBJECT(button), "destroy", G_CALLBACK(tz_data_free), tz);

	if (!internet_available)
		{
		gtk_widget_set_tooltip_text(button, _("No Internet connection!\nThe timezone database is used to display exif time and date\ncorrected for UTC offset and Daylight Saving Time"));
		}
	else
		{
		gtk_widget_set_tooltip_text(button, _("The timezone database is used to display exif time and date\ncorrected for UTC offset and Daylight Saving Time"));
		}

	g_autofree gchar *download_locn = g_strconcat(_("Download database from: "), TIMEZONE_DATABASE_WEB, NULL);
	pref_label_new(hbox, download_locn);

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("On-line help search engine"), GTK_ORIENTATION_VERTICAL);

	help_search_engine_entry = gtk_entry_new();
	entry_set_text(GTK_ENTRY(help_search_engine_entry), options->help_search_engine);
	gtk_box_append(GTK_BOX(group), help_search_engine_entry);

	gtk_widget_set_tooltip_text(help_search_engine_entry, _("The format varies between search engines, e.g the format may be:\nhttps://www.search_engine.com/search?q=site:geeqie.org/help\nhttps://www.search_engine.com/?q=site:geeqie.org/help"));

	ui_entry_set_icon_from_icon_name(GTK_ENTRY(help_search_engine_entry),
						GTK_ENTRY_ICON_SECONDARY, GQ_ICON_CLEAR);
	gtk_entry_set_icon_tooltip_text (GTK_ENTRY(help_search_engine_entry),
						GTK_ENTRY_ICON_SECONDARY, _("Clear"));
	ui_entry_set_icon_from_icon_name(GTK_ENTRY(help_search_engine_entry),
						GTK_ENTRY_ICON_PRIMARY, GQ_ICON_REVERT);
	gtk_entry_set_icon_tooltip_text (GTK_ENTRY(help_search_engine_entry),
						GTK_ENTRY_ICON_PRIMARY, _("Default"));
	g_signal_connect(GTK_ENTRY(help_search_engine_entry), "icon-press",
	                 G_CALLBACK(help_search_engine_entry_icon_cb), nullptr);
}

/* image tab */
static void config_tab_image(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *hbox;
	GtkWidget *vbox;
	GtkWidget *group;
	GtkWidget *ct_button;
	GtkWidget *enlargement_button;
	GtkWidget *table;
	GtkWidget *spin;

	vbox = scrolled_notebook_page(notebook, _("Image"));

	group = pref_group_new(vbox, FALSE, _("Zoom"), GTK_ORIENTATION_VERTICAL);

	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_quality_menu(table, 0, 0, _("Quality:"), options->image.zoom_quality, &c_options->image.zoom_quality);

	pref_checkbox_new_int(group, _("Two pass rendering (apply HQ zoom and color correction in second pass)"),
			      options->image.zoom_2pass, &c_options->image.zoom_2pass);

	c_options->image.zoom_increment = options->image.zoom_increment;
	spin = pref_spin_new(group, _("Zoom increment:"), nullptr, 0.01, 4.0, 0.01, 2,
	                     static_cast<gdouble>(options->image.zoom_increment) / 100.0,
	                     G_CALLBACK(zoom_increment_cb), &c_options->image.zoom_increment);
	gtk_spin_button_set_update_policy(GTK_SPIN_BUTTON(spin), GTK_UPDATE_ALWAYS);

	c_options->image.zoom_style = options->image.zoom_style;
	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_zoom_style_selection_menu(table, 0, 0, _("Zoom style:"), options->image.zoom_style, &c_options->image.zoom_style);

	/* xgettext: no-c-format */
	ct_button = pref_checkbox_new_int(group, _("Use nearest-neighbor sampling above 200% zoom"),
	                                 options->image.nearest_above_200, &c_options->image.nearest_above_200);
	gtk_widget_set_tooltip_text(ct_button,
	                            /* xgettext: no-c-format */
	                            _("A keyboard shortcut for this option can be assigned in Preferences → Keyboard using the action ‘Use nearest-neighbor sampling above 200% zoom’."));

	pref_checkbox_new_int(group, _("Allow panning beyond image edges"),
	                      options->image.allow_overscroll, &c_options->image.allow_overscroll);

	group = pref_group_new(vbox, FALSE, _("Fit image to window"), GTK_ORIENTATION_VERTICAL);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	enlargement_button = pref_checkbox_new_int(hbox, _("Allow enlargement of image (max. size in %)"),
			      options->image.zoom_to_fit_allow_expand, &c_options->image.zoom_to_fit_allow_expand);
	spin = pref_spin_new_int(hbox, nullptr, nullptr,
				 100, 999, 1,
				 options->image.max_enlargement_size, &c_options->image.max_enlargement_size);
	pref_checkbox_link_sensitivity(enlargement_button, spin);
	gtk_widget_set_tooltip_text(hbox,
	                            /* xgettext:no-c-format */
	                            _("Enable this to allow Geeqie to increase the image size for images that are smaller than the current view area when the zoom is set to 'Fit image to window'. This value sets the maximum expansion permitted in percent i.e. 100% is full-size."));

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	ct_button = pref_checkbox_new_int(hbox, _("Virtual window size (%% of actual window):"),
					  options->image.limit_autofit_size, &c_options->image.limit_autofit_size);
	spin = pref_spin_new_int(hbox, nullptr, nullptr,
				 10, 150, 1,
				 options->image.max_autofit_size, &c_options->image.max_autofit_size);
	pref_checkbox_link_sensitivity(ct_button, spin);
	gtk_widget_set_tooltip_text(hbox,
	                            _("This value will set the virtual size of the window when 'Fit image to window' is set. Instead of using the actual size of the window, the specified percentage of the window will be used. It allows one to keep a border around the image (values lower than 100%) or to auto zoom the image (values greater than 100%). It affects fullscreen mode too."));

	group = pref_group_new(vbox, FALSE, _("Tile size"), GTK_ORIENTATION_VERTICAL);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	spin = pref_spin_new_int(hbox, _("Pixels"), _("(Requires restart)"),
				 128, 4096, 128,
				 options->image.tile_size, &c_options->image.tile_size);
	gtk_widget_set_tooltip_text(hbox,
	                            _("This value changes the size of the tiles large images are split into. Increasing the size of the tiles will reduce the tiling effect seen on image changes, but will also slightly increase the delay before the first part of a large image is seen."));

	group = pref_group_new(vbox, FALSE, _("Appearance"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Use custom border color in window mode"),
			      options->image.use_custom_border_color, &c_options->image.use_custom_border_color);

	pref_checkbox_new_int(group, _("Use custom border color in fullscreen mode"),
			      options->image.use_custom_border_color_in_fullscreen, &c_options->image.use_custom_border_color_in_fullscreen);

	pref_color_button_new(group, _("Border color"), &options->image.border_color, &c_options->image.border_color);
	pref_color_button_new(group, _("Alpha channel color 1"), &options->image.alpha_color_1, &c_options->image.alpha_color_1);
	pref_color_button_new(group, _("Alpha channel color 2"), &options->image.alpha_color_2, &c_options->image.alpha_color_2);
}

/* windows tab */

static void save_default_window_layout_cb(GtkWidget *, gpointer)
{
	gchar *tmp_id;

	/* Get current lw */
	LayoutWindow *lw = get_current_layout();

	tmp_id = lw->options.id;
	lw->options.id = g_strdup("");

	g_autofree gchar *default_path = g_build_filename(get_rc_dir(), DEFAULT_WINDOW_LAYOUT, NULL);
	save_default_layout_options_to_file(default_path, lw);
	g_free(lw->options.id);
	lw->options.id = tmp_id;
}

static gboolean popover_cb(gpointer data)
{
	gtk_popover_popdown(GTK_POPOVER(data));

	return G_SOURCE_REMOVE;
}

static void default_layout_changed_cb(GtkMenuButton *button, GParamSpec *, gpointer)
{
	if (!gtk_menu_button_get_active(button)) return;

	save_default_window_layout_cb(GTK_WIDGET(button), nullptr);
	GtkPopover *popover = gtk_menu_button_get_popover(button);
	g_timeout_add(2000, popover_cb, popover);
}

static GtkWidget *create_popover(GtkWidget *child, GtkPositionType pos)
{
	GtkWidget *popover = gtk_popover_new();

	gtk_popover_set_position(GTK_POPOVER (popover), pos);
	gtk_popover_set_autohide(GTK_POPOVER(popover), FALSE);
	gtk_popover_set_child(GTK_POPOVER(popover), child);
	gtk_widget_set_margin_top(popover, 6);
	gtk_widget_set_margin_bottom(popover, 6);
	gtk_widget_set_margin_start(popover, 6);
	gtk_widget_set_margin_end(popover, 6);
	gtk_widget_set_visible(child, TRUE);

	return popover;
}

static void config_tab_windows(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *hbox;
	GtkWidget *vbox;
	GtkWidget *group;
	GtkWidget *subgroup;
	GtkWidget *button;
	GtkWidget *checkbox;
	GtkWidget *ct_button;
	GtkWidget *spin;
	GtkWidget *widget;

	vbox = scrolled_notebook_page(notebook, _("Windows"));

	group = pref_group_new(vbox, FALSE, _("State"), GTK_ORIENTATION_VERTICAL);

	ct_button = pref_checkbox_new_int(group, _("Restore previous windows and layout"),
					  options->save_window_positions, &c_options->save_window_positions);
	gtk_widget_set_tooltip_text(ct_button, _("Restore open windows, their normal sizes and maximized states, layouts, and floating or hidden tools at the next startup"));

	// Retain the setting on unsupported backends without presenting an ineffective control.
	c_options->save_window_workspace = options->save_window_workspace;
#ifdef GDK_WINDOWING_X11
	if (GDK_IS_X11_DISPLAY(gdk_display_get_default()))
		{
		checkbox = pref_checkbox_new_int(group, _("Remember window workspace"),
			                              options->save_window_workspace, &c_options->save_window_workspace);
		gtk_widget_set_tooltip_text(checkbox, _("Restore each window on its previous workspace (X11 only)"));
		pref_checkbox_link_sensitivity(ct_button, checkbox);
		}
#endif

	c_options->save_window_monitor = options->save_window_monitor;
	if (window_position_supported())
		{
		checkbox = pref_checkbox_new_int(group, _("Remember window monitor"),
		                                 options->save_window_monitor, &c_options->save_window_monitor);
		gtk_widget_set_tooltip_text(checkbox, _("Restore the main window on the monitor it was last used on, with the size and divider proportions it had there"));
		pref_checkbox_link_sensitivity(ct_button, checkbox);
		}

	checkbox = pref_checkbox_new_int(group, _("Restore main-window fullscreen state"),
	                                 options->save_window_fullscreen, &c_options->save_window_fullscreen);
	gtk_widget_set_tooltip_text(checkbox, _("Open the main window in fullscreen when it was fullscreen at the end of the last session"));
	pref_checkbox_link_sensitivity(ct_button, checkbox);

	pref_checkbox_new_int(group, _("Keep sidebars with floating tools"),
	                      options->sidebars_with_tools, &c_options->sidebars_with_tools);

	checkbox = pref_checkbox_new_int(group, _("Remember dialog sizes"),
			      options->save_dialog_window_positions, &c_options->save_dialog_window_positions);
	gtk_widget_set_tooltip_text(checkbox, _("Remember dialog sizes independently of window restoration; dialog placement is controlled by the window manager"));

	widget = pref_checkbox_new_int(group, _("Hide window decorations"),
			      options->hide_window_decorations, &c_options->hide_window_decorations);
	gtk_widget_set_tooltip_text(widget, _("Remove borders and title bar from windows. A restart of Geeqie is required for this feature to take effect on the main layout window"));

	pref_checkbox_new_int(group, _("Show window IDs"),
			      options->show_window_ids, &c_options->show_window_ids);

	subgroup = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(subgroup, _("Use current layout for default: "));
	button = gtk_menu_button_new();
	gtk_menu_button_set_child(GTK_MENU_BUTTON(button), gtk_label_new_with_mnemonic(_("Apply")));
	gtk_box_append(GTK_BOX(subgroup), button);

	GtkWidget *popover;

	popover = create_popover(gtk_label_new(_("Current window layout\nhas been set as default")), GTK_POS_TOP);
	gtk_menu_button_set_popover(GTK_MENU_BUTTON(button), popover);
	g_signal_connect(button, "notify::active", G_CALLBACK(default_layout_changed_cb), nullptr);

	group = pref_group_new(vbox, FALSE, _("Size"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Fit window to image when tools are hidden/floating"),
			      options->image.fit_window_to_image, &c_options->image.fit_window_to_image);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	ct_button = pref_checkbox_new_int(hbox, _("Limit size when auto-sizing window (%):"),
					  options->image.limit_window_size, &c_options->image.limit_window_size);
	spin = pref_spin_new_int(hbox, nullptr, nullptr,
				 10, 150, 1,
				 options->image.max_window_size, &c_options->image.max_window_size);
	pref_checkbox_link_sensitivity(ct_button, spin);

	group = pref_group_new(vbox, FALSE, _("Fullscreen image view"), GTK_ORIENTATION_VERTICAL);

	c_options->fullscreen.screen = options->fullscreen.screen;
	hbox = fullscreen_prefs_selection_new(_("Location:"), &c_options->fullscreen.screen);
	gtk_box_append(GTK_BOX(group), hbox);

	pref_checkbox_new_int(group, _("Smooth image flip"),
			      options->fullscreen.clean_flip, &c_options->fullscreen.clean_flip);
	pref_checkbox_new_int(group, _("Prevent screen blanking while fullscreen"),
			      options->fullscreen.disable_saver, &c_options->fullscreen.disable_saver);

	// Retain the setting on unsupported backends without presenting an ineffective control.
	c_options->fullscreen.cover_monitor = options->fullscreen.cover_monitor;
	if (window_fullscreen_cover_supported(vbox))
		{
		GtkWidget *checkbox = pref_checkbox_new_int(group, _("Show in the current space"),
		                                            options->fullscreen.cover_monitor, &c_options->fullscreen.cover_monitor);
		gtk_widget_set_tooltip_text(checkbox, _("Cover the monitor in the current space instead of opening a separate fullscreen space, which avoids the macOS space animations"));
		}
}

static GtkWidget *osd_profiles(gint i, ConfOptions *c_options)
{
	GtkWidget *group;
	GtkWidget *hbox;
	GtkWidget *page;
	GtkWidget *scrolled;
	GtkWidget *scrolled_pre_formatted;
	GtkWidget *subgroup;

	page = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

	GtkWidget *image_overlay_template_view = gtk_text_view_new();

	group = pref_group_new(page, FALSE, nullptr, GTK_ORIENTATION_VERTICAL);
	subgroup = pref_box_new(group, FALSE, GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

	scrolled_pre_formatted = osd_new(PRE_FORMATTED_COLUMNS, image_overlay_template_view);
	gtk_widget_set_size_request(scrolled_pre_formatted, 200, 150);
	gtk_box_append(GTK_BOX(subgroup), scrolled_pre_formatted);

	pref_line(group, PREF_PAD_GAP);

	pref_label_new(group, _("Image overlay template"));

	scrolled = gtk_scrolled_window_new();
	gtk_widget_set_size_request(scrolled, 200, 150);
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	if (gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_HORIZONTAL)
		{
		gtk_widget_set_margin_end(scrolled, 5);
		}
	else
		{
		gtk_widget_set_margin_bottom(scrolled, 5);
		}
	gtk_box_append(GTK_BOX(group), scrolled);

	gtk_widget_set_tooltip_markup(image_overlay_template_view, _("Extensive formatting options are shown in the Help file"));

	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), image_overlay_template_view);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);

	pref_button_new(hbox, GQ_ICON_SELECT_FONT, _("Font"), G_CALLBACK(image_overlay_set_font_cb), GINT_TO_POINTER(i));

	pref_button_new(hbox, GQ_ICON_SELECT_COLOR, _("Text"), G_CALLBACK(image_overlay_set_text_color_cb), GINT_TO_POINTER(i));
	c_options->image_overlay_n[i].text_color = options->image_overlay_n[i].text_color;

	pref_button_new(hbox, GQ_ICON_SELECT_COLOR, _("Background"), G_CALLBACK(image_overlay_set_background_color_cb), GINT_TO_POINTER(i));
	c_options->image_overlay_n[i].background = options->image_overlay_n[i].background;

	GtkWidget *end_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	gtk_widget_set_hexpand(end_box, TRUE);
	gtk_widget_set_halign(end_box, GTK_ALIGN_END);
	gtk_box_append(GTK_BOX(hbox), end_box);

	pref_button_new(end_box, GQ_ICON_HELP, _("Help"), G_CALLBACK(image_overlay_help_cb), nullptr);
	pref_button_new(end_box, nullptr, _("Defaults"), G_CALLBACK(image_overlay_default_template_cb), image_overlay_template_view);

	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(image_overlay_template_view));
	if (options->image_overlay_n[i].template_string) gtk_text_buffer_set_text(buffer, options->image_overlay_n[i].template_string, -1);

	g_signal_connect(G_OBJECT(buffer), "changed",
	                 G_CALLBACK(image_overlay_template_view_changed_cb), &c_options->image_overlay_n[i].template_string);

	return page;
}

static void config_tab_osd(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *hbox;
	GtkWidget *label;
	GtkWidget *page;

	GtkWidget *vbox = scrolled_notebook_page(notebook, _("OSD"));

	GtkWidget *group = pref_group_new(vbox, FALSE, _("Overlay Screen Display"), GTK_ORIENTATION_VERTICAL);

	GtkWidget *notebook_osd_profiles = gtk_notebook_new();
	gtk_notebook_set_tab_pos(GTK_NOTEBOOK(notebook_osd_profiles), GTK_POS_TOP);
	gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook_osd_profiles), TRUE);
	gtk_widget_set_hexpand(notebook_osd_profiles, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(notebook_osd_profiles, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(group), notebook_osd_profiles);

	for (gint i = 0; i < OVERLAY_SCREEN_DISPLAY_PROFILE_COUNT; i++)
		{
		page = osd_profiles(i, c_options);
		g_autofree gchar *profile_name = g_strdup_printf("OSD %i", i + 1);
		gtk_notebook_append_page(GTK_NOTEBOOK(notebook_osd_profiles), page, gtk_label_new(profile_name));
		}

	gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook_osd_profiles), options->overlay_screen_display_selected_profile);

	pref_line(group, PREF_PAD_GAP);

	group = pref_group_new(vbox, FALSE, _("Exif, XMP or IPTC tags"), GTK_ORIENTATION_VERTICAL);
	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(group), hbox);
	label = gtk_label_new(_("%Exif.Image.Orientation%"));
	gtk_box_append(GTK_BOX(hbox), label);
	pref_spacer(group,TRUE);

	group = pref_group_new(vbox, FALSE, _("Field separators"), GTK_ORIENTATION_VERTICAL);
	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(group), hbox);
	label = gtk_label_new(_("Separator shown only if both fields are non-null:\n%formatted.ShutterSpeed%|%formatted.ISOSpeedRating%"));
	gtk_box_append(GTK_BOX(hbox), label);
	pref_spacer(group,TRUE);

	group = pref_group_new(vbox, FALSE, _("Field maximum length"), GTK_ORIENTATION_VERTICAL);
	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(group), hbox);
	label = gtk_label_new(_("%path:39%"));
	gtk_box_append(GTK_BOX(hbox), label);
	pref_spacer(group,TRUE);

	group = pref_group_new(vbox, FALSE, _("Pre- and post- text"), GTK_ORIENTATION_VERTICAL);
	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(group), hbox);
	label = gtk_label_new(_("Text shown only if the field is non-null:\n%formatted.Aperture:F no. * setting%\n %formatted.Aperture:10:F no. * setting%"));
	gtk_box_append(GTK_BOX(hbox), label);
	pref_spacer(group,TRUE);

	group = pref_group_new(vbox, FALSE, _("Pango markup"), GTK_ORIENTATION_VERTICAL);
	hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_append(GTK_BOX(group), hbox);
	label = gtk_label_new(_("<b>bold</b>\n<u>underline</u>\n<i>italic</i>\n<s>strikethrough</s>"));
	gtk_box_append(GTK_BOX(hbox), label);
}

static void filter_toggle_cb(GtkCheckButton *button, gpointer data)
{
	if (g_object_get_data(G_OBJECT(button), "filter-binding")) return;
	auto *row = static_cast<FilterRow *>(g_object_get_data(G_OBJECT(button), "filter-row"));
	if (!row) return;
	auto *fe = row->entry;
	const gboolean active = gtk_check_button_get_active(button);
	switch (GPOINTER_TO_INT(data))
		{
		case FE_ENABLE: fe->enabled = active; break;
		case FE_WRITABLE:
			fe->writable = active;
			if (active) fe->allow_sidecar = FALSE;
			break;
		case FE_ALLOW_SIDECAR:
			fe->allow_sidecar = active;
			if (active) fe->writable = FALSE;
			break;
		default: g_assert_not_reached();
		}
	filter_rebuild();
	filter_store_populate();
}

static void filter_class_changed(GtkDropDown *drop_down, GParamSpec *, gpointer)
{
	if (g_object_get_data(G_OBJECT(drop_down), "filter-binding")) return;
	auto *row = static_cast<FilterRow *>(g_object_get_data(G_OBJECT(drop_down), "filter-row"));
	if (!row) return;
	row->entry->file_class = static_cast<FileFormatClass>(gtk_drop_down_get_selected(drop_down));
	filter_rebuild();
}

static void filter_factory_setup(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer)

{
	const gint column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(factory), "filter-column"));
	GtkWidget *widget;
	if (column == FE_ENABLE || column == FE_WRITABLE || column == FE_ALLOW_SIDECAR)
		{
		widget = gtk_check_button_new();
		if (column == FE_WRITABLE) gtk_widget_set_margin_start(widget, PREF_PAD_BUTTON_GAP);
		g_signal_connect(widget, "toggled", G_CALLBACK(filter_toggle_cb), GINT_TO_POINTER(column));
		}
	else if (column == FE_CLASS)
		{
		GtkStringList *classes = gtk_string_list_new(nullptr);
		for (gint i = 0; i < FILE_FORMAT_CLASSES; i++) gtk_string_list_append(classes, _(format_class_list[i]));
		widget = gtk_drop_down_new(G_LIST_MODEL(classes), nullptr);
		g_signal_connect(widget, "notify::selected", G_CALLBACK(filter_class_changed), nullptr);
		}
	else
		{
		widget = gtk_editable_label_new("");
		g_signal_connect(widget, "notify::editing", G_CALLBACK(filter_text_editing_changed), GINT_TO_POINTER(column));
		}
	gtk_list_item_set_child(list_item, widget);
}

static void filter_factory_bind(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer)
{
	auto *row = static_cast<FilterRow *>(gtk_list_item_get_item(list_item));
	GtkWidget *widget = gtk_list_item_get_child(list_item);
	const gint column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(factory), "filter-column"));
	g_object_set_data(G_OBJECT(widget), "filter-row", row);
	g_object_set_data(G_OBJECT(widget), "filter-binding", GINT_TO_POINTER(TRUE));
	switch (column)
		{
		case FE_ENABLE: gtk_check_button_set_active(GTK_CHECK_BUTTON(widget), row->entry->enabled); break;
		case FE_EXTENSION: gtk_editable_set_text(GTK_EDITABLE(widget), row->entry->extensions); break;
		case FE_DESCRIPTION: gtk_editable_set_text(GTK_EDITABLE(widget), row->entry->description); break;
		case FE_CLASS: gtk_drop_down_set_selected(GTK_DROP_DOWN(widget), row->entry->file_class); break;
		case FE_WRITABLE: gtk_check_button_set_active(GTK_CHECK_BUTTON(widget), row->entry->writable); break;
		case FE_ALLOW_SIDECAR: gtk_check_button_set_active(GTK_CHECK_BUTTON(widget), row->entry->allow_sidecar); break;
		default: g_assert_not_reached();
		}
	g_object_set_data(G_OBJECT(widget), "filter-binding", nullptr);
	}

static gint filter_sort_cb(gconstpointer item1, gconstpointer item2, gpointer data)
{
	auto *a = reinterpret_cast<const FilterRow *>(item1)->entry;
	auto *b = reinterpret_cast<const FilterRow *>(item2)->entry;
	switch (GPOINTER_TO_INT(data))
		{
		case FE_ENABLE: return a->enabled - b->enabled;
		case FE_EXTENSION: return g_utf8_collate(a->extensions, b->extensions);
		case FE_DESCRIPTION: return g_utf8_collate(a->description, b->description);
		case FE_CLASS: return g_strcmp0(format_class_list[a->file_class], format_class_list[b->file_class]);
		case FE_WRITABLE: return a->writable - b->writable;
		case FE_ALLOW_SIDECAR: return a->allow_sidecar - b->allow_sidecar;
		default: return 0;
		}
}

static GtkColumnViewColumn *filter_column_new(const gchar *title, gint column)
{
	auto *factory = gtk_signal_list_item_factory_new();
	g_object_set_data(G_OBJECT(factory), "filter-column", GINT_TO_POINTER(column));
	g_signal_connect(factory, "setup", G_CALLBACK(filter_factory_setup), nullptr);
	g_signal_connect(factory, "bind", G_CALLBACK(filter_factory_bind), nullptr);
	auto *view_column = gtk_column_view_column_new(title, GTK_LIST_ITEM_FACTORY(factory));
	gtk_column_view_column_set_resizable(view_column, TRUE);
	auto *sorter = gtk_custom_sorter_new(filter_sort_cb, GINT_TO_POINTER(column), nullptr);
	gtk_column_view_column_set_sorter(view_column, GTK_SORTER(sorter));
	g_object_unref(sorter);
	return view_column;
}

static gboolean filter_search_cb(gpointer item, gpointer data)
{
	auto *fe = static_cast<FilterRow *>(item)->entry;
	const gchar *query = gtk_editable_get_text(GTK_EDITABLE(data));
	if (!query || query[0] == '\0') return TRUE;
	g_autofree gchar *text = g_utf8_casefold(fe->extensions, -1);
	g_autofree gchar *query_folded = g_utf8_casefold(query, -1);
	return g_strstr_len(text, -1, query_folded) != nullptr;
}

static void filter_search_changed(GtkSearchEntry *, gpointer data)
{
	gtk_filter_changed(GTK_FILTER(data), GTK_FILTER_CHANGE_DIFFERENT);
}

static void config_tab_files(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *hbox;
	GtkWidget *frame;
	GtkWidget *vbox;
	GtkWidget *group;
	GtkWidget *ct_button;
	GtkWidget *scrolled;
	GtkWidget *filter_view;

	vbox = scrolled_notebook_page(notebook, _("File Filters"));

	group = pref_box_new(vbox, FALSE, GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

	pref_checkbox_new_int(group, _("Show hidden files or folders"),
			      options->file_filter.show_hidden_files, &c_options->file_filter.show_hidden_files);
	pref_checkbox_new_int(group, _("Use dot prefix as hidden file indicator"),
			      options->file_filter.dot_prefix_hidden_files, &c_options->file_filter.dot_prefix_hidden_files);
	pref_checkbox_new_int(group, _("Show current folder (.)"),
			      options->file_filter.show_dot_directory, &c_options->file_filter.show_dot_directory);
	pref_checkbox_new_int(group, _("Show parent folder (..)"),
			      options->file_filter.show_parent_directory, &c_options->file_filter.show_parent_directory);
	pref_checkbox_new_int(group, _("Case sensitive sort (Search and Collection windows, and tab completion)"), options->file_sort.case_sensitive, &c_options->file_sort.case_sensitive);
	pref_checkbox_new_int(group, _("Disable file extension checks"),
			      options->file_filter.disable_file_extension_checks, &c_options->file_filter.disable_file_extension_checks);

	ct_button = pref_checkbox_new_int(group, _("Disable File Filtering"),
					  options->file_filter.disable, &c_options->file_filter.disable);


	group = pref_group_new(vbox, FALSE, _("Grouping sidecar extensions"), GTK_ORIENTATION_VERTICAL);

	sidecar_ext_entry = gtk_entry_new();
	entry_set_text(GTK_ENTRY(sidecar_ext_entry), options->sidecar.ext);
	gtk_box_append(GTK_BOX(group), sidecar_ext_entry);

	group = pref_group_new(vbox, TRUE, _("File types"), GTK_ORIENTATION_VERTICAL);
	GtkWidget *search_entry = gtk_search_entry_new();
	gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search_entry), _("Search file extensions"));
	gtk_box_append(GTK_BOX(group), search_entry);

	frame = pref_group_parent(group);
	g_signal_connect(G_OBJECT(ct_button), "toggled",
			 G_CALLBACK(filter_disable_cb), frame);
	gtk_widget_set_sensitive(frame, !options->file_filter.disable);

	scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(group), scrolled);

	filter_store = g_list_store_new(filter_row_get_type());
	auto *filter = gtk_custom_filter_new(filter_search_cb, search_entry, nullptr);
	g_signal_connect(search_entry, "search-changed", G_CALLBACK(filter_search_changed), filter);
	auto *filter_model = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(filter_store)), GTK_FILTER(filter));
	auto *sort_model = gtk_sort_list_model_new(G_LIST_MODEL(filter_model), nullptr);
	auto *selection = gtk_single_selection_new(G_LIST_MODEL(sort_model));
	filter_view = gtk_column_view_new(GTK_SELECTION_MODEL(selection));
	gtk_sort_list_model_set_sorter(sort_model, gtk_column_view_get_sorter(GTK_COLUMN_VIEW(filter_view)));

	gtk_column_view_append_column(GTK_COLUMN_VIEW(filter_view), filter_column_new(_("Enabled"), FE_ENABLE));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(filter_view), filter_column_new(_("Filter"), FE_EXTENSION));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(filter_view), filter_column_new(_("Description"), FE_DESCRIPTION));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(filter_view), filter_column_new(_("Class"), FE_CLASS));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(filter_view), filter_column_new(_("Writable"), FE_WRITABLE));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(filter_view), filter_column_new(_("Sidecar is allowed"), FE_ALLOW_SIDECAR));

	filter_store_populate();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), filter_view);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);

	GtkWidget *end_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	gtk_widget_set_hexpand(end_box, TRUE);
	gtk_widget_set_halign(end_box, GTK_ALIGN_END);
	gtk_box_append(GTK_BOX(hbox), end_box);

	pref_button_new(end_box, GQ_ICON_ADD, _("Add"), G_CALLBACK(filter_add_cb), selection);
	pref_button_new(end_box, GQ_ICON_REMOVE, _("Remove"), G_CALLBACK(filter_remove_cb), selection);
	pref_button_new(end_box, nullptr, _("Defaults"), G_CALLBACK(filter_default_cb), selection);
}

static void pref_checkbox_add_markup(GtkWidget *checkbox, const char *format, ...)
{
	va_list ap;
	va_start(ap, format);
	g_autofree gchar *markup = g_markup_vprintf_escaped(format, ap);
	va_end(ap);

	GtkWidget *text_label = gtk_label_new(nullptr);
	gtk_label_set_markup(GTK_LABEL(text_label), markup);

	gtk_check_button_set_child(GTK_CHECK_BUTTON(checkbox), text_label);
}

/* metadata tab */
static void config_tab_metadata(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *vbox;
	GtkWidget *hbox;
	GtkWidget *group;
	GtkWidget *ct_button;
	GtkWidget *label;
	GtkWidget *tmp_widget;

	vbox = scrolled_notebook_page(notebook, _("Metadata"));

	group = pref_group_new(vbox, FALSE, _("Metadata writing sequence"), GTK_ORIENTATION_VERTICAL);
#if !HAVE_EXIV2
	label = pref_label_new(group, _("Warning: Geeqie is built without Exiv2. Some options are disabled."));
#endif
	label = pref_label_new(group, _("When writing metadata, Geeqie will follow these steps, if selected. This process will stop when the first successful write occurs."));
	gtk_label_set_wrap(GTK_LABEL(label), TRUE);
	gtk_label_set_xalign(GTK_LABEL(label), 0.0);
	gtk_label_set_yalign(GTK_LABEL(label), 0.5);

	gtk_widget_set_tooltip_text(label, _("A flowchart of the sequence is shown in the Help file"));

	ct_button = pref_checkbox_new_int(group, "", options->metadata.save_in_image_file, &c_options->metadata.save_in_image_file);
	pref_checkbox_add_markup(ct_button, "<span weight=\"bold\">%s</span>) %s",
	                         _("Step 1"), _("Save metadata in either the image file or the sidecar file, according to the XMP standard"));

	g_autofree gchar *tooltip_markup = g_markup_printf_escaped("%s<span style=\"italic\">%s</span>%s<span style=\"italic\">%s</span>%s",
	                                                           _("The destination is dependent on the settings in the "),
	                                                           _("Writable"), _(" and "), _("Sidecar Is Allowed"), _(" columns of the File Filters tab)"));
	gtk_widget_set_tooltip_markup(ct_button, tooltip_markup);

#if !HAVE_EXIV2
	gtk_widget_set_sensitive(ct_button, FALSE);
#endif

	tmp_widget = pref_checkbox_new_int(group, "", options->metadata.enable_metadata_dirs, &c_options->metadata.enable_metadata_dirs);
	pref_checkbox_add_markup(tmp_widget, "<span weight=\"bold\">%s</span>) %s <span style=\"italic\">%s</span> %s",
	                         _("Step 2"), _("Save metadata in the folder"), ".metadata,", _("local to the image folder (non-standard)"));

	label = pref_label_new(group, "");
	g_autofree gchar *step3_markup = g_markup_printf_escaped("<span weight=\"bold\">%s</span>%s<span style=\"italic\">%s</span>%s",
	                                                         _("Step 3"), _(") Save metadata in Geeqie private directory "), get_metadata_cache_dir(), "/");
	gtk_label_set_markup(GTK_LABEL(label), step3_markup);

	gtk_label_set_xalign(GTK_LABEL(label), 0.0);
	gtk_label_set_yalign(GTK_LABEL(label), 0.5);
	gtk_widget_set_margin_start(label, 22);
	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Step 1 Options:"), GTK_ORIENTATION_VERTICAL);
#if !HAVE_EXIV2
	gtk_widget_set_sensitive(group, FALSE);
#endif

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
	pref_checkbox_link_sensitivity(ct_button, hbox);

	tmp_widget=	pref_checkbox_new_int(hbox, _("Store metadata also in IPTC tags (converted according to the IPTC4XMP standard)"), options->metadata.save_legacy_IPTC, &c_options->metadata.save_legacy_IPTC);
	gtk_widget_set_tooltip_text(tmp_widget, _("A simplified conversion list is in the Help file"));

	pref_checkbox_new_int(hbox, _("Warn if the image or sidecar file is not writable"), options->metadata.warn_on_write_problems, &c_options->metadata.warn_on_write_problems);

	pref_checkbox_new_int(hbox, _("Ask before writing to image files"), options->metadata.confirm_write, &c_options->metadata.confirm_write);

	tmp_widget = pref_checkbox_new_int(hbox, "", options->metadata.sidecar_extended_name, &c_options->metadata.sidecar_extended_name);
	gtk_widget_set_tooltip_text(tmp_widget, _("This file naming convention is used by Darktable"));

	pref_checkbox_add_markup(tmp_widget, "%s <span style=\"italic\">%s</span> (%s <span style=\"italic\">%s</span>)",
	                         _("Create sidecar files named"), "image.ext.xmp", _("as opposed to the normal"), "image.xmp");

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Steps 2 and 3 Option:"), GTK_ORIENTATION_VERTICAL);
#if !HAVE_EXIV2
	gtk_widget_set_sensitive(group, FALSE);
#endif

	pref_checkbox_new_int(group, _("Use GQview legacy metadata format instead of XMP (supports only Keywords and Descriptions)"), options->metadata.save_legacy_format, &c_options->metadata.save_legacy_format);

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Miscellaneous"), GTK_ORIENTATION_VERTICAL);
	tmp_widget = pref_checkbox_new_int(group, _("Write the same description tags to all grouped sidecars"), options->metadata.sync_grouped_files, &c_options->metadata.sync_grouped_files);
	gtk_widget_set_tooltip_text(tmp_widget, _("See the Help file for a list of the tags used"));

	tmp_widget = pref_checkbox_new_int(group, _("Permit Keywords to be case-sensitive"), options->metadata.keywords_case_sensitive, &c_options->metadata.keywords_case_sensitive);
	gtk_widget_set_tooltip_text(tmp_widget, _("When selected, 'Place' and 'place' are two different keywords"));

	ct_button = pref_checkbox_new_int(group, _("Write altered image orientation to the metadata"), options->metadata.write_orientation, &c_options->metadata.write_orientation);
	gtk_widget_set_tooltip_text(ct_button, _("If checked, the results of orientation commands (Rotate, Mirror and Flip) issued on an image will be written to metadata\nNote: If this option is not checked, the results of orientation commands will be lost when Geeqie closes"));

#if !HAVE_EXIV2
	gtk_widget_set_sensitive(ct_button, FALSE);
#endif

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Auto-save options"), GTK_ORIENTATION_VERTICAL);

	ct_button = pref_checkbox_new_int(group, _("Write metadata after timeout"), options->metadata.confirm_after_timeout, &c_options->metadata.confirm_after_timeout);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_checkbox_link_sensitivity(ct_button, hbox);

	pref_spin_new_int(hbox, _("Timeout (seconds):"), nullptr, 0, 900, 1, options->metadata.confirm_timeout, &c_options->metadata.confirm_timeout);

	pref_checkbox_new_int(group, _("Write metadata on image change"), options->metadata.confirm_on_image_change, &c_options->metadata.confirm_on_image_change);

	pref_checkbox_new_int(group, _("Write metadata on directory change"), options->metadata.confirm_on_dir_change, &c_options->metadata.confirm_on_dir_change);

	pref_spacer(group, PREF_PAD_GROUP);

#if HAVE_SPELL
	group = pref_group_new(vbox, FALSE, _("Spelling checks"), GTK_ORIENTATION_VERTICAL);

	ct_button = pref_checkbox_new_int(group, _("Check spelling - Requires restart"), options->metadata.check_spelling, &c_options->metadata.check_spelling);
	gtk_widget_set_tooltip_text(ct_button, _("Spelling checks are performed on info sidebar panes Description, Headline and Title"));
#endif

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Pre-load metadata"), GTK_ORIENTATION_VERTICAL);

	ct_button = pref_checkbox_new_int(group, _("Read metadata in background"), options->read_metadata_in_idle, &c_options->read_metadata_in_idle);
	gtk_widget_set_tooltip_text(ct_button,_("On folder change, read DateTimeOriginal, DateTimeDigitized and Star Rating in the idle loop.\nIf this is not selected, initial loading of the folder will be faster but sorting on these items will be slower"));
}

/* keywords tab */

struct KeywordFindData
{
	GenericDialog *gd;

	GList *list;
	GList *list_dir;

	GtkWidget *button_close;
	GtkWidget *button_stop;
	GtkWidget *button_start;
	GtkWidget *progress;
	GtkWidget *spinner;

	GtkWidget *group;
	GtkWidget *entry;

	gboolean recurse;

	guint idle_id; /* event source id */
};

static void keywords_find_folder(KeywordFindData *kfd, FileData *dir_fd)
{
	GList *list_d = nullptr;
	GList *list_f = nullptr;

	if (kfd->recurse)
		{
		filelist_read(dir_fd, &list_f, &list_d);
		}
	else
		{
		filelist_read(dir_fd, &list_f, nullptr);
		}

	list_f = filelist_filter(list_f, FALSE);
	list_d = filelist_filter(list_d, TRUE);

	kfd->list = g_list_concat(list_f, kfd->list);
	kfd->list_dir = g_list_concat(list_d, kfd->list_dir);
}

static void keywords_find_reset(KeywordFindData *kfd)
{
	file_data_list_free(kfd->list);
	kfd->list = nullptr;

	file_data_list_free(kfd->list_dir);
	kfd->list_dir = nullptr;
}

static void keywords_find_close_cb(GenericDialog *, gpointer data)
{
	auto kfd = static_cast<KeywordFindData *>(data);

	if (!gtk_widget_get_sensitive(kfd->button_close)) return;

	keywords_find_reset(kfd);
	generic_dialog_close(kfd->gd);
	g_free(kfd);
}

static void keywords_find_finish(KeywordFindData *kfd)
{
	keywords_find_reset(kfd);

	entry_set_text(GTK_ENTRY(kfd->progress), _("done"));
	gtk_spinner_stop(GTK_SPINNER(kfd->spinner));

	gtk_widget_set_sensitive(kfd->group, TRUE);
	gtk_widget_set_sensitive(kfd->button_start, TRUE);
	gtk_widget_set_sensitive(kfd->button_stop, FALSE);
	gtk_widget_set_sensitive(kfd->button_close, TRUE);
}

static void keywords_find_stop_cb(GenericDialog *, gpointer data)
{
	auto kfd = static_cast<KeywordFindData *>(data);

	g_idle_remove_by_data(kfd);

	keywords_find_finish(kfd);
}

static gboolean keywords_find_file(gpointer data)
{
	auto kfd = static_cast<KeywordFindData *>(data);

	if (kfd->list)
		{
		FileData *fd;

		fd = static_cast<FileData *>(kfd->list->data);
		kfd->list = g_list_remove(kfd->list, fd);

		GList *keywords = metadata_read_list(fd, KEYWORD_KEY, METADATA_PLAIN);
		GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(keyword_text));
		GtkTextIter iter;

		for (GList *work = keywords; work; work = work->next)
			{
			gtk_text_buffer_get_end_iter(buffer, &iter);
			g_autofree gchar *tmp = g_strconcat(static_cast<gchar *>(work->data), "\n", NULL);
			gtk_text_buffer_insert(buffer, &iter, tmp, -1);
			}

		entry_set_text(GTK_ENTRY(kfd->progress), fd->path);
		file_data_unref(fd);
		g_list_free_full(keywords, g_free);

		return G_SOURCE_CONTINUE;
		}

	if (kfd->list_dir)
		{
		FileData *fd;

		fd = static_cast<FileData *>(kfd->list_dir->data);
		kfd->list_dir = g_list_remove(kfd->list_dir, fd);

		keywords_find_folder(kfd, fd);

		file_data_unref(fd);

		return G_SOURCE_CONTINUE;
		}

	keywords_find_finish(kfd);

	return G_SOURCE_REMOVE;
}

static void keywords_find_start_cb(GenericDialog *, gpointer data)
{
	auto kfd = static_cast<KeywordFindData *>(data);

	if (kfd->list || !gtk_widget_get_sensitive(kfd->button_start)) return;

	g_autofree gchar *path = remove_trailing_slash((gtk_editable_get_text(GTK_EDITABLE(kfd->entry))));
	parse_out_relatives(path);

	if (!isdir(path))
		{
		warning_dialog(_("Invalid folder"),
				_("The specified folder can not be found."),
				GQ_ICON_DIALOG_WARNING, kfd->gd->dialog);
		}
	else
		{
		FileData *dir_fd;

		gtk_widget_set_sensitive(kfd->group, FALSE);
		gtk_widget_set_sensitive(kfd->button_start, FALSE);
		gtk_widget_set_sensitive(kfd->button_stop, TRUE);
		gtk_widget_set_sensitive(kfd->button_close, FALSE);
		gtk_spinner_start(GTK_SPINNER(kfd->spinner));

		dir_fd = file_data_new_dir(path);
		keywords_find_folder(kfd, dir_fd);
		file_data_unref(dir_fd);
		kfd->idle_id = g_idle_add(keywords_find_file, kfd);
		}
}

static void keywords_find_dialog(GtkWidget *widget, const gchar *path)
{
	KeywordFindData *kfd;
	GtkWidget *hbox;

	kfd = g_new0(KeywordFindData, 1);

	kfd->gd = generic_dialog_new(_("Search for keywords"),
									"search_for_keywords",
									widget, FALSE,
									nullptr, kfd);
	gtk_window_set_default_size(GTK_WINDOW(kfd->gd->dialog), KEYWORD_DIALOG_WIDTH, -1);
	kfd->gd->cancel_cb = keywords_find_close_cb;
	kfd->button_close = generic_dialog_add_button(kfd->gd, GQ_ICON_CLOSE, _("Close"),
						     keywords_find_close_cb, FALSE);
	kfd->button_start = generic_dialog_add_button(kfd->gd, GQ_ICON_OK, _("S_tart"),
						     keywords_find_start_cb, FALSE);
	kfd->button_stop = generic_dialog_add_button(kfd->gd, GQ_ICON_STOP, _("Stop"),
						    keywords_find_stop_cb, FALSE);
	gtk_widget_set_sensitive(kfd->button_stop, FALSE);

	generic_dialog_add_message(kfd->gd, nullptr, _("Search for keywords"), nullptr, FALSE);

	hbox = pref_box_new(kfd->gd->vbox, FALSE, GTK_ORIENTATION_HORIZONTAL, 0);
	pref_spacer(hbox, PREF_PAD_INDENT);
	kfd->group = pref_box_new(hbox, TRUE, GTK_ORIENTATION_VERTICAL, PREF_PAD_GAP);

	hbox = pref_box_new(kfd->group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(hbox, _("Folder:"));

	kfd->entry = tab_completion_new(hbox, path);
	tab_completion_add_select_button(kfd->entry, _("Select folder"), TRUE, nullptr, nullptr, nullptr);

	pref_checkbox_new_int(kfd->group, _("Include subfolders"), FALSE, &kfd->recurse);

	pref_line(kfd->gd->vbox, PREF_PAD_SPACE);
	hbox = pref_box_new(kfd->gd->vbox, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);

	kfd->progress = gtk_entry_new();
	gtk_widget_set_can_focus(kfd->progress, FALSE);
	gtk_editable_set_editable(GTK_EDITABLE(kfd->progress), FALSE);
	entry_set_text(GTK_ENTRY(kfd->progress), _("click start to begin"));
	gtk_widget_set_hexpand(kfd->progress, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(kfd->progress, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(hbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(hbox), kfd->progress);

	kfd->spinner = gtk_spinner_new();
	gtk_box_append(GTK_BOX(hbox), kfd->spinner);

	kfd->list = nullptr;

	gtk_window_present(GTK_WINDOW(kfd->gd->dialog));
}

static void keywords_find_cb(GtkWidget *widget, gpointer)
{
	const gchar *path = layout_get_path(nullptr);

	if (!path || !*path) path = homedir();
	keywords_find_dialog(widget, path);
}

static void config_tab_keywords_save()
{
	KeywordList kw_list;

	g_autofree gchar *buffer_text = text_widget_text_pull(keyword_text);

	char *kw_split = strtok(buffer_text, "\n");
	while (kw_split != nullptr)
		{
		if (std::find(kw_list.cbegin(), kw_list.cend(), kw_split) == kw_list.cend())
			{
			kw_list.emplace_back(kw_split);
			}
		kw_split = strtok(nullptr, "\n");
		}

	keyword_list_set(std::move(kw_list));
}

static void config_tab_keywords(GtkWidget *notebook)
{
	GtkWidget *vbox = scrolled_notebook_page(notebook, _("Keywords"));
	GtkWidget *tree_group = pref_group_new(vbox, FALSE, _("External keyword tree (optional)"), GTK_ORIENTATION_VERTICAL);
	GtkWidget *description = pref_label_new(tree_group, _("Leave empty to use embedded storage. An existing file is loaded; a new file exports the current tree.\nA local recovery copy is kept in geeqierc.xml. Shared files contain keyword names and mark assignments."));
	gtk_label_set_wrap(GTK_LABEL(description), TRUE);
	keyword_tree_file_entry = tab_completion_new(tree_group, options->keyword_tree_file);
	tab_completion_add_select_button(keyword_tree_file_entry, nullptr, FALSE, nullptr, nullptr, nullptr);
	GtkWidget *group = pref_group_new(vbox, TRUE, _("Edit keywords autocompletion list"), GTK_ORIENTATION_VERTICAL);
	GtkWidget *hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);

	GtkWidget *button = pref_button_new(hbox, GQ_ICON_RUN, _("Search"),
	                                    G_CALLBACK(keywords_find_cb), nullptr);
	gtk_widget_set_tooltip_text(button, _("Search for existing keywords"));

	keyword_text = gtk_text_view_new();
	gtk_widget_set_size_request(keyword_text, 20, 20);
	gtk_text_view_set_editable(GTK_TEXT_VIEW(keyword_text), TRUE);
	gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(keyword_text), GTK_WRAP_WORD);

	GtkWidget *scrolled = gtk_scrolled_window_new();
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(group), scrolled);

#if HAVE_SPELL
	if (options->metadata.check_spelling)
		{
		spell_text_view_enable(GTK_TEXT_VIEW(keyword_text));
		}
#endif

	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), keyword_text);

	GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(keyword_text));
	gtk_text_buffer_create_tag(buffer, "monospace",
	                           "family", "monospace",
	                           NULL);

	GtkTextIter iter;
	gtk_text_buffer_get_start_iter(buffer, &iter);
	gtk_text_buffer_create_mark(buffer, "end", &iter, FALSE);

	GList *kwl = keyword_list_get();
	for (GList *work = kwl; work; work = work->next)
	{
		g_autofree gchar *tmp = g_strdup_printf("%s\n", static_cast<gchar *>(work->data));
		gtk_text_buffer_get_end_iter (buffer, &iter);
		gtk_text_buffer_insert(buffer, &iter, tmp, -1);
	}
	g_list_free_full(kwl, g_free);

	gtk_text_buffer_set_modified(buffer, FALSE);
}

/* metadata tab */
#if HAVE_LCMS
static void intent_menu_cb(GtkDropDown *drop_down, GParamSpec *, gpointer data)
{
	auto option = static_cast<gint *>(data);

	switch (gtk_drop_down_get_selected(drop_down))
		{
		case 0:
		default:
			*option = INTENT_PERCEPTUAL;
			break;
		case 1:
			*option = INTENT_RELATIVE_COLORIMETRIC;
			break;
		case 2:
			*option = INTENT_SATURATION;
			break;
		case 3:
			*option = INTENT_ABSOLUTE_COLORIMETRIC;
			break;
		}
}

static void add_intent_menu(GtkWidget *table, gint column, gint row, const gchar *text,
			     gint option, gint *option_c)
{
	pref_table_label(table, column, row, text, GTK_ALIGN_START);

	static const char *strings[] = {
	    _("Perceptual"),
	    _("Relative Colorimetric"),
	    _("Saturation"),
	    _("Absolute Colorimetric"),
	    nullptr
	};

	guint current = 0;
	if (option == INTENT_PERCEPTUAL) current = 0;
	else if (option == INTENT_RELATIVE_COLORIMETRIC) current = 1;
	else if (option == INTENT_SATURATION) current = 2;
	else if (option == INTENT_ABSOLUTE_COLORIMETRIC) current = 3;

	GtkWidget *drop_down = gtk_drop_down_new_from_strings(strings);
	gtk_drop_down_set_selected(GTK_DROP_DOWN(drop_down), current);
	gtk_widget_set_tooltip_text(drop_down, _("Refer to the lcms documentation for the defaults used when the selected Intent is not available"));

	*option_c = option;
	g_signal_connect(G_OBJECT(drop_down), "notify::selected",
	                 G_CALLBACK(intent_menu_cb), option_c);

	gtk_grid_attach(GTK_GRID(table), drop_down, column + 1, row, 1, 1);
}
#endif

static void config_tab_color(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *label;
	GtkWidget *vbox;
	GtkWidget *group;
	GtkWidget *table;

	vbox = scrolled_notebook_page(notebook, _("Color management"));

	group =  pref_group_new(vbox, FALSE, _("Input profiles"), GTK_ORIENTATION_VERTICAL);
#if !HAVE_LCMS
	gtk_widget_set_sensitive(pref_group_parent(group), FALSE);
#endif

	table = pref_table_new(group, 3, COLOR_PROFILE_INPUTS + 1, FALSE, FALSE);
	gtk_grid_set_column_spacing(GTK_GRID(table), PREF_PAD_GAP);

	label = pref_table_label(table, 0, 0, _("Type"), GTK_ALIGN_START);
	pref_label_bold(label, TRUE, FALSE);

	label = pref_table_label(table, 1, 0, _("Menu name"), GTK_ALIGN_START);
	pref_label_bold(label, TRUE, FALSE);

	label = pref_table_label(table, 2, 0, _("File"), GTK_ALIGN_START);
	pref_label_bold(label, TRUE, FALSE);

	constexpr int input_name_max_length = 32;
	constexpr auto shortcuts_list = GQ_ICC_LOCAL ";" GQ_ICC_SYSTEM;

	for (gint i = 0; i < COLOR_PROFILE_INPUTS; i++)
		{
		GtkWidget *entry;

		g_autofree gchar *buf = g_strdup_printf(_("Input %d:"), i + COLOR_PROFILE_FILE);
		pref_table_label(table, 0, i + 1, buf, GTK_ALIGN_END);

		entry = gtk_entry_new();
		gtk_entry_set_max_length(GTK_ENTRY(entry), input_name_max_length);
		if (options->color_profile.input_name[i])
			{
			entry_set_text(GTK_ENTRY(entry), options->color_profile.input_name[i]);
			}
		gtk_grid_attach(GTK_GRID(table), entry, 1, i + 1, 1, 1);
		color_profile_input_name_entry[i] = entry;

		entry = tab_completion_new(nullptr, options->color_profile.input_file[i]);
		tab_completion_add_select_button(entry, _("Select color profile"), FALSE, ".icc", "ICC Files", shortcuts_list);
		gtk_widget_set_size_request(entry, 160, -1);
		gtk_grid_attach(GTK_GRID(table), tab_completion_get_box(entry), 2, i + 1, 1, 1);
		color_profile_input_file_entry[i] = entry;
		}

	group =  pref_group_new(vbox, FALSE, _("Screen profile"), GTK_ORIENTATION_VERTICAL);
#if !HAVE_LCMS
	gtk_widget_set_sensitive(pref_group_parent(group), FALSE);
#endif
	pref_checkbox_new_int(group, _("Use system display profile when available"),
			      options->color_profile.use_x11_screen_profile, &c_options->color_profile.use_x11_screen_profile);

	table = pref_table_new(group, 2, 1, FALSE, FALSE);

	pref_table_label(table, 0, 0, _("Screen:"), GTK_ALIGN_END);
	color_profile_screen_file_entry = tab_completion_new(nullptr, options->color_profile.screen_file);
	tab_completion_add_select_button(color_profile_screen_file_entry, _("Select color profile"), FALSE, ".icc", "ICC Files", shortcuts_list);
	gtk_widget_set_size_request(color_profile_screen_file_entry, 160, -1);
#if HAVE_LCMS
	add_intent_menu(table, 0, 1, _("Render Intent:"), options->color_profile.render_intent, &c_options->color_profile.render_intent);
#endif
	gtk_grid_attach(GTK_GRID(table), tab_completion_get_box(color_profile_screen_file_entry), 1, 0, 1, 1);
}

/* advanced entry tab */
template<gboolean use_system_trash>
static void use_trash_cb(GtkWidget *widget, gpointer data)
{
	if (!gtk_check_button_get_active(GTK_CHECK_BUTTON(widget))) return;

	auto *option = static_cast<ConfOptions *>(data);
	option->file_ops.use_system_trash = use_system_trash;
	option->file_ops.no_trash = FALSE;
}

static void use_no_trash_cb(GtkWidget *widget, gpointer data)
{
	if (gtk_check_button_get_active(GTK_CHECK_BUTTON(widget)))
		{
		auto *option = static_cast<gboolean *>(data);
		*option = TRUE;
		}
}

static void date_time_format_preview_cb(GtkEditable *editable, gpointer data)
{
	auto *preview = GTK_LABEL(data);
	const auto *format = gtk_editable_get_text(editable);
	if (!date_time_format_is_valid(format))
		{
		gtk_widget_add_css_class(GTK_WIDGET(editable), "error");
		gtk_label_set_text(preview, _("Invalid date and time format"));
		return;
		}
	gtk_widget_remove_css_class(GTK_WIDGET(editable), "error");
	g_autofree gchar *text = date_time_format(time(nullptr), format);
	gtk_label_set_text(preview, text);
}

static void config_tab_behavior(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *hbox;
	GtkWidget *vbox;
	GtkWidget *group;
	GtkWidget *ct_button;
	GtkWidget *spin;
	GtkWidget *table;
	GtkWidget *marks;
	GtkWidget *with_rename;
	GtkWidget *collections_duplicates;
	GtkWidget *hide_window_in_fullscreen;
	GtkWidget *hide_osd_in_fullscreen;
	GtkWidget *tmp;

	vbox = scrolled_notebook_page(notebook, _("Behavior"));

	group = pref_group_new(vbox, FALSE, _("Date and time"), GTK_ORIENTATION_VERTICAL);
	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(hbox, _("Date and time format:"));
	date_time_format_entry = gtk_entry_new();
	gtk_widget_set_hexpand(date_time_format_entry, TRUE);
	gtk_entry_set_placeholder_text(GTK_ENTRY(date_time_format_entry), _("Locale default"));
	gtk_widget_set_tooltip_text(date_time_format_entry, _("Use POSIX strftime conversions, for example %Y-%m-%d %H:%M:%S. Leave empty to use the locale default."));
	entry_set_text(GTK_ENTRY(date_time_format_entry), options->date_time_format);
	gtk_box_append(GTK_BOX(hbox), date_time_format_entry);
	auto *preview = gtk_label_new(nullptr);
	gtk_label_set_xalign(GTK_LABEL(preview), 0.0);
	gtk_label_set_selectable(GTK_LABEL(preview), TRUE);
	gtk_box_append(GTK_BOX(group), preview);
	g_signal_connect(date_time_format_entry, "changed", G_CALLBACK(date_time_format_preview_cb), preview);
	date_time_format_preview_cb(GTK_EDITABLE(date_time_format_entry), preview);


	group = pref_group_new(vbox, FALSE, _("Delete"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Confirm permanent file delete"),
			      options->file_ops.confirm_delete, &c_options->file_ops.confirm_delete);
	pref_checkbox_new_int(group, _("Confirm move file to Trash"),
			      options->file_ops.confirm_move_to_trash, &c_options->file_ops.confirm_move_to_trash);
	pref_checkbox_new_int(group, _("Confirm permanent folder delete"),
			      options->file_ops.confirm_delete_dir, &c_options->file_ops.confirm_delete_dir);
	pref_checkbox_new_int(group, _("Confirm move folder to Trash"),
			      options->file_ops.confirm_move_dir_to_trash, &c_options->file_ops.confirm_move_dir_to_trash);
	pref_checkbox_new_int(group, _("Enable Delete key"),
			      options->file_ops.enable_delete_key, &c_options->file_ops.enable_delete_key);

	ct_button = pref_radiobutton_new(group, nullptr, _("Use Geeqie trash location"),
	                                 !options->file_ops.use_system_trash && !options->file_ops.no_trash,
	                                 G_CALLBACK(use_trash_cb<FALSE>), c_options);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_checkbox_link_sensitivity(ct_button, hbox);

	/* Avoid error: both sides of operator are equivalent
	 * [misc-redundant-expression,-warnings-as-errors]
	 * issued because PREF_PAD_INDENT = PREF_PAD_SPACE
	 */
	gint pad_indent = PREF_PAD_INDENT;
	gint pad_space = PREF_PAD_SPACE;
	pref_spacer(hbox, pad_indent - pad_space);
	pref_label_new(hbox, _("Folder:"));

	safe_delete_path_entry = tab_completion_new(hbox, options->file_ops.safe_delete_path);
	tab_completion_add_select_button(safe_delete_path_entry, nullptr, TRUE, nullptr, nullptr, nullptr);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	pref_checkbox_link_sensitivity(ct_button, hbox);

	pref_spacer(hbox, PREF_PAD_INDENT - PREF_PAD_GAP);
	spin = pref_spin_new_int(hbox, _("Maximum size:"), _("MiB"),
				 0, 102400, 1, options->file_ops.safe_delete_folder_maxsize, &c_options->file_ops.safe_delete_folder_maxsize);
	gtk_widget_set_tooltip_markup(spin, _("Set to 0 for unlimited size"));
	GtkWidget *end_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	gtk_widget_set_hexpand(end_box, TRUE);
	gtk_widget_set_halign(end_box, GTK_ALIGN_END);
	gtk_box_append(GTK_BOX(hbox), end_box);

	pref_button_new(end_box, GQ_ICON_CLEAR, nullptr, G_CALLBACK(safe_delete_clear_cb), nullptr);
	pref_button_new(end_box, nullptr, _("View"), G_CALLBACK(safe_delete_view_cb), nullptr);

	c_options->file_ops.no_trash = options->file_ops.no_trash;
	c_options->file_ops.use_system_trash = options->file_ops.use_system_trash;

	pref_radiobutton_new(group, ct_button, _("Use system Trash bin"),
	                     options->file_ops.use_system_trash && !options->file_ops.no_trash,
	                     G_CALLBACK(use_trash_cb<TRUE>), c_options);

	pref_radiobutton_new(group, ct_button, _("Use no trash at all"),
	                     options->file_ops.no_trash, G_CALLBACK(use_no_trash_cb), &c_options->file_ops.no_trash);


	pref_spacer(group, PREF_PAD_GROUP);


	group = pref_group_new(vbox, FALSE, _("Behavior"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Check subfolders for expansion arrows"),
			      options->tree_descend_subdirs, &c_options->tree_descend_subdirs);

	pref_checkbox_new_int(group, _("In-place renaming"),
			      options->file_ops.enable_in_place_rename, &c_options->file_ops.enable_in_place_rename);

	pref_checkbox_new_int(group, _("List directory view uses single click to enter"),
			      options->view_dir_list_single_click_enter, &c_options->view_dir_list_single_click_enter);

	tmp = pref_checkbox_new_int(group, _("Circular selection lists"),
			      options->circular_selection_lists, &c_options->circular_selection_lists);
	gtk_widget_set_tooltip_text(tmp, _("Traverse selection lists in a circular manner"));

	tmp = pref_checkbox_new_int(group, _("Auto next folder"),
			      options->auto_next_folder, &c_options->auto_next_folder);
	gtk_widget_set_tooltip_text(tmp, _("Automatically advance to the next folder when reaching the last image in the current folder"));

	marks = pref_checkbox_new_int(group, _("Save marks on exit"),
				options->marks_save, &c_options->marks_save);
	gtk_widget_set_tooltip_text(marks,_("Note that marks linked to a keyword will be saved irrespective of this setting"));

	with_rename = pref_checkbox_new_int(group, _("Use 'With Rename' as default for Copy/Move dialogs"),
				options->with_rename, &c_options->with_rename);
	gtk_widget_set_tooltip_text(with_rename,_("Change the default button for Copy/Move dialogs"));

	collections_duplicates = pref_checkbox_new_int(group, _("Permit duplicates in Collections"),
				options->collections_duplicates, &c_options->collections_duplicates);
	gtk_widget_set_tooltip_text(collections_duplicates, _("Allow the same image to be in a Collection more than once"));

	hide_window_in_fullscreen = pref_checkbox_new_int(group, _("Hide window in fullscreen"),
				options->hide_window_in_fullscreen, &c_options->hide_window_in_fullscreen);
	gtk_widget_set_tooltip_text(hide_window_in_fullscreen, _("When alt-tabbing, prevent the normal Geeqie window from showing alongside the fullscreen window"));

	hide_osd_in_fullscreen = pref_checkbox_new_int(group, _("Hide OSD in fullscreen"),
				options->hide_osd_in_fullscreen, &c_options->hide_osd_in_fullscreen);
	gtk_widget_set_tooltip_text(hide_osd_in_fullscreen, _("Hide Overlay Screen Display in fullscreen mode"));

	pref_spin_new_int(group, _("Recent folder list maximum size"), nullptr,
			  1, 50, 1, options->open_recent_list_maxsize, &c_options->open_recent_list_maxsize);

	pref_spin_new_int(group, _("Recent collections list maximum size"), nullptr,
			  1, 1000, 1, options->recent_collections_list_maxsize, &c_options->recent_collections_list_maxsize);

	tmp = pref_spin_new_int(group, _("Recent folder-image list maximum size"), nullptr, 0, 1000, 1, options->recent_folder_image_list_maxsize, &c_options->recent_folder_image_list_maxsize);
	gtk_widget_set_tooltip_text(tmp, _("List of the last image viewed in each recent folder.\nRe-opening a folder will set focus to the last image viewed."));

	pref_spin_new_int(group, _("Drag-and-drop icon size"), nullptr,
			  16, 256, 16, options->dnd_icon_size, &c_options->dnd_icon_size);

	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_dnd_default_action_selection_menu(table, 0, 0, _("Drag-and-drop default action:"), options->dnd_default_action, &c_options->dnd_default_action);

	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_clipboard_selection_menu(table, 0, 0, _("Copy path clipboard selection:"), options->clipboard_selection, &c_options->clipboard_selection);

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Navigation"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Progressive keyboard scrolling"),
			      options->progressive_key_scrolling, &c_options->progressive_key_scrolling);
	pref_spin_new_int(group, _("Keyboard scrolling step multiplier:"), nullptr,
			  1, 32, 1, options->keyboard_scroll_step, reinterpret_cast<int *>(&c_options->keyboard_scroll_step));
	pref_checkbox_new_int(group, _("Mouse wheel scrolls image"),
			      options->mousewheel_scrolls, &c_options->mousewheel_scrolls);
	pref_checkbox_new_int(group, _("Show bird's-eye view when zoomed in"),
			      options->show_birdseye, &c_options->show_birdseye);
	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_image_click_menu(table);
	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_video_menu(table, 0, 0, _("Video player:"), options->image_l_click_video_editor, &c_options->image_l_click_video_editor);

	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_mouse_selection_menu(table, 0, 0, _("Mouse button Back:"), options->mouse_button_8, &c_options->mouse_button_8);
	table = pref_table_new(group, 2, 1, FALSE, FALSE);
	add_mouse_selection_menu(table, 0, 0, _("Mouse button Forward:"), options->mouse_button_9, &c_options->mouse_button_9);

#ifdef DEBUG
	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("Debugging"), GTK_ORIENTATION_VERTICAL);

	pref_spin_new_int(group, _("Debug level:"), nullptr,
			  DEBUG_LEVEL_MIN, DEBUG_LEVEL_MAX, 1, get_debug_level(), &debug_c);

	pref_checkbox_new_int(group, _("Show per-thread debug timing deltas"),
			options->log_window.timer_data, &c_options->log_window.timer_data);

	pref_spin_new_int(group, _("Log Window max. lines:"), nullptr,
			  1, 99999, 1, options->log_window_lines, &options->log_window_lines);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_SPACE);
	pref_label_new(hbox, _("Log Window command: "));
	log_window_command_entry = gtk_entry_new();
	entry_set_text(GTK_ENTRY(log_window_command_entry), options->log_window.action);
	gtk_box_append(GTK_BOX(hbox), log_window_command_entry);
	gtk_editable_set_width_chars(GTK_EDITABLE(log_window_command_entry), 15);
#endif
}

/* accelerators tab */

static const gchar *accel_row_text(AccelRow *row, gint column)
{
	switch (column)
		{
		case AE_ACTION: return row->action;
		case AE_KEY: return row->key;
		case AE_DESCRIPTION: return row->description;
		case AE_ICON: return row->icon;
		default: return "";
		}
}

static gint accel_sort_cb(gconstpointer item1, gconstpointer item2, gpointer data)
{
	auto *row1 = reinterpret_cast<AccelRow *>(const_cast<gpointer>(item1));
	auto *row2 = reinterpret_cast<AccelRow *>(const_cast<gpointer>(item2));
	const gint result = g_utf8_collate(accel_row_text(row1, GPOINTER_TO_INT(data)),
	                                  accel_row_text(row2, GPOINTER_TO_INT(data)));
	return result;
}

static void accel_factory_setup(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer)
{
	const gint column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(factory), "accel-column"));
	GtkWidget *widget;
	if (column == AE_ICON)
		{
		widget = gtk_image_new();
		}
	else if (column == AE_KEY)
		{
		widget = gtk_editable_label_new("");
		g_signal_connect(widget, "notify::editing", G_CALLBACK(accel_key_editing_changed), nullptr);
		}
	else
		{
		widget = gtk_label_new("");
		gtk_label_set_xalign(GTK_LABEL(widget), 0.0);
		}
	gtk_list_item_set_child(list_item, widget);
}

static void accel_factory_bind(GtkSignalListItemFactory *factory, GtkListItem *list_item, gpointer)
{
	auto *row = static_cast<AccelRow *>(gtk_list_item_get_item(list_item));
	GtkWidget *widget = gtk_list_item_get_child(list_item);
	const gint column = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(factory), "accel-column"));
	if (column == AE_ICON)
		{
		ui_image_set_from_icon_name(GTK_IMAGE(widget), row->icon);
		}
	else if (column == AE_KEY)
		{
		g_object_set_data(G_OBJECT(widget), "accel-row", row);
		gtk_editable_set_text(GTK_EDITABLE(widget), row->key);
		}
	else
		{
		gtk_label_set_text(GTK_LABEL(widget), accel_row_text(row, column));
		}
}

static void accel_factory_unbind(GtkSignalListItemFactory *, GtkListItem *list_item, gpointer)
{
	GtkWidget *widget = gtk_list_item_get_child(list_item);
	g_object_set_data(G_OBJECT(widget), "accel-row", nullptr);
}

static GtkColumnViewColumn *accel_column_new(const gchar *title, gint column)
{
	auto *factory = gtk_signal_list_item_factory_new();
	g_object_set_data(G_OBJECT(factory), "accel-column", GINT_TO_POINTER(column));
	g_signal_connect(factory, "setup", G_CALLBACK(accel_factory_setup), nullptr);
	g_signal_connect(factory, "bind", G_CALLBACK(accel_factory_bind), nullptr);
	g_signal_connect(factory, "unbind", G_CALLBACK(accel_factory_unbind), nullptr);

	auto *view_column = gtk_column_view_column_new(title, GTK_LIST_ITEM_FACTORY(factory));
	gtk_column_view_column_set_resizable(view_column, TRUE);
	auto *sorter = gtk_custom_sorter_new(accel_sort_cb, GINT_TO_POINTER(column), nullptr);
	gtk_column_view_column_set_sorter(view_column, GTK_SORTER(sorter));
	g_object_unref(sorter);
	return view_column;
}

static gboolean accel_filter_cb(gpointer item, gpointer data)
{
	auto *row = static_cast<AccelRow *>(item);
	const gchar *query = gtk_editable_get_text(GTK_EDITABLE(data));
	if (!query || query[0] == '\0') return TRUE;

	g_autofree gchar *query_folded = g_utf8_casefold(query, -1);
	for (const gchar *text : { row->action, row->key, row->description })
		{
		g_autofree gchar *text_folded = g_utf8_casefold(text, -1);
		if (g_strstr_len(text_folded, -1, query_folded)) return TRUE;
		}
	return FALSE;
}

static void accel_search_changed(GtkSearchEntry *, gpointer data)
{
	gtk_filter_changed(GTK_FILTER(data), GTK_FILTER_CHANGE_DIFFERENT);
}

static bool accel_capture_key_press(GtkEventControllerKey *, guint keyval, [[maybe_unused]] guint keycode, GdkModifierType state, gpointer data)
{
	auto *widget = static_cast<GtkWidget *>(data);
	unsigned int key = keyval;
	auto mods = (GdkModifierType)(state & gtk_accelerator_get_default_mod_mask());

	/* Ignore pure modifier presses */
	if (key == GDK_KEY_Shift_L || key == GDK_KEY_Shift_R ||
	        key == GDK_KEY_Control_L || key == GDK_KEY_Control_R ||
	        key == GDK_KEY_Alt_L || key == GDK_KEY_Alt_R ||
	        key == GDK_KEY_Meta_L || key == GDK_KEY_Meta_R ||
	        key == GDK_KEY_Super_L || key == GDK_KEY_Super_R)
		{
		return TRUE;
		}

	g_autofree char *accel = nullptr;
	const guint lowercase_key = gdk_keyval_to_lower(key);
	const bool alphabetic_key = lowercase_key != gdk_keyval_to_upper(key);
	const bool shifted_alpha = alphabetic_key &&
	                           ((mods & GDK_SHIFT_MASK) || (gdk_keyval_is_upper(key) && lowercase_key != key));
	if (shifted_alpha)
		{
		/* GTK may report a shifted letter as an uppercase keyval without
		 * retaining Shift in the controller state. Build the explicit form. */
		key = lowercase_key;
		auto mods_without_shift = static_cast<GdkModifierType>(mods & ~GDK_SHIFT_MASK);
		g_autofree gchar *unshifted = gtk_accelerator_name(key, mods_without_shift);
		accel = g_strconcat("<Shift>", unshifted, nullptr);
		}
	else if ((mods & GDK_SHIFT_MASK) &&
	         g_unichar_isgraph(gdk_keyval_to_unicode(key)) &&
	         !g_unichar_isalnum(gdk_keyval_to_unicode(key)))
		{
		/* The keyval already represents the shifted symbol, for example
		 * parenright for Shift+0, so an additional Shift is incorrect. */
		auto mods_without_shift = static_cast<GdkModifierType>(mods & ~GDK_SHIFT_MASK);
		accel = gtk_accelerator_name(key, mods_without_shift);
		}
	else
		{
		accel = gtk_accelerator_name(key, mods);
		}
	gtk_editable_set_text(GTK_EDITABLE(widget), accel);

	GdkClipboard *cb = gdk_display_get_clipboard(gdk_display_get_default());
	gdk_clipboard_set_text(cb, accel);

	return TRUE;
}

static void config_tab_accelerators(GtkWidget *notebook)
{
	GtkWidget *hbox;
	GtkWidget *vbox;
	GtkWidget *group;
	GtkWidget *scrolled;
	GtkWidget *accel_view;

	vbox = scrolled_notebook_page(notebook, _("Keyboard"));
	GtkWidget *keyboard_page = gtk_widget_get_parent(vbox);
	g_signal_connect(keyboard_page, "map", G_CALLBACK(accel_keyboard_page_map_cb), nullptr);

	group = pref_group_new(vbox, TRUE, _("Keyboard Shortcuts"), GTK_ORIENTATION_VERTICAL);
	GtkWidget *search_entry = gtk_search_entry_new();
	gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search_entry), _("Search commands"));
	gtk_box_append(GTK_BOX(group), search_entry);

	scrolled = gtk_scrolled_window_new();
	gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scrolled), true);
	gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_ALWAYS);
	gtk_widget_set_hexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(scrolled, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(group))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(group), scrolled);

	accel_store = g_list_store_new(accel_row_get_type());
	auto *filter = gtk_custom_filter_new(accel_filter_cb, search_entry, nullptr);
	g_signal_connect(search_entry, "search-changed", G_CALLBACK(accel_search_changed), filter);
	auto *filter_model = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(accel_store)), GTK_FILTER(filter));
	auto *sort_model = gtk_sort_list_model_new(G_LIST_MODEL(filter_model), nullptr);
	auto *selection = gtk_single_selection_new(G_LIST_MODEL(sort_model));
	accel_view = gtk_column_view_new(GTK_SELECTION_MODEL(selection));
	gtk_sort_list_model_set_sorter(sort_model, gtk_column_view_get_sorter(GTK_COLUMN_VIEW(accel_view)));

	gtk_column_view_append_column(GTK_COLUMN_VIEW(accel_view), accel_column_new(_("Command"), AE_ACTION));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(accel_view), accel_column_new(_("Shortcut"), AE_KEY));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(accel_view), accel_column_new(_("Icon"), AE_ICON));
	gtk_column_view_append_column(GTK_COLUMN_VIEW(accel_view), accel_column_new(_("Description"), AE_DESCRIPTION));

	accel_store_populate();
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), accel_view);

	hbox = pref_box_new(group, FALSE, GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);

	GtkWidget *key_label = gtk_label_new_with_mnemonic(_("_Keystroke converter:"));
	GtkWidget *key_value = gtk_entry_new();
	const char *tooltip = _("Click here and type the required key combination \n \
The converted keycode is copied to the clipboard. \n\n \
Use a semicolon to separate multiple entries. \n \
Double-click on the Shortcut column and add or replace the text.\n");

	gtk_widget_set_tooltip_text(key_label, tooltip);
	gtk_widget_set_tooltip_text(key_value, tooltip);

	gtk_label_set_mnemonic_widget(GTK_LABEL(key_label), key_value);
	gtk_box_append(GTK_BOX(hbox), key_label);

	entry_set_text(GTK_ENTRY(key_value), "");
	gtk_box_append(GTK_BOX(hbox), key_value);

	GtkEventController *controller = gtk_event_controller_key_new();
	gtk_event_controller_set_propagation_phase(controller, GTK_PHASE_CAPTURE);
	g_signal_connect(controller, "key-pressed",  G_CALLBACK(accel_capture_key_press), key_value);
	gtk_widget_add_controller(key_value, controller);

	GtkWidget *end_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	gtk_widget_set_hexpand(end_box, TRUE);
	gtk_widget_set_halign(end_box, GTK_ALIGN_END);
	gtk_box_append(GTK_BOX(hbox), end_box);

	pref_button_new(end_box, nullptr, _("Reset selected"), G_CALLBACK(accel_reset_cb), selection);
	pref_button_new(end_box, nullptr, _("Defaults"), G_CALLBACK(accel_default_cb), accel_view);
}

/* toolbar tab */
static void config_tab_toolbar(GtkWidget *notebook, GtkWidget *window, ToolbarType bar)
{
	const gchar *title = (bar == TOOLBAR_MAIN) ? _("Toolbar Main") : _("Toolbar Status");
	GtkWidget *vbox = scrolled_notebook_page(notebook, title);

	GtkWidget *toolbardata = toolbar_select_new(layout_window_first(), window, bar);
	gtk_widget_set_hexpand(toolbardata, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(toolbardata, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(vbox), toolbardata);
}

/* advanced tab */
static void config_tab_advanced(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *dupes_threads_spin;
	GtkWidget *group;
	GtkWidget *threads_string_label;
	GtkWidget *types_string_label;
	GtkWidget *vbox;

	vbox = scrolled_notebook_page(notebook, _("Advanced"));
	group = pref_group_new(vbox, FALSE, _("Keyboard shortcuts"), GTK_ORIENTATION_VERTICAL);
	auto *shortcuts_button = pref_button_new(group, nullptr, _("Restore v2.x shortcuts…"), G_CALLBACK(accel_v2_cb), nullptr);
	gtk_widget_set_halign(shortcuts_button, GTK_ALIGN_START);
	group = pref_group_new(vbox, FALSE, _("External preview extraction"), GTK_ORIENTATION_VERTICAL);

	pref_checkbox_new_int(group, _("Use external preview extraction -  Requires restart"), options->external_preview.enable, &c_options->external_preview.enable);

	pref_spacer(group, PREF_PAD_GROUP);

	GList *extensions_list = pixbuf_gdk_known_extensions();

	g_autoptr(GString) types_string = string_list_join(extensions_list, ", ");

	g_list_free_full(extensions_list, g_free);

	types_string = g_string_prepend(types_string, _("Usable file types:\n"));
	types_string_label = pref_label_new(group, types_string->str);
	gtk_label_set_wrap(GTK_LABEL(types_string_label), TRUE);

	pref_spacer(group, PREF_PAD_GROUP);

	group = pref_group_new(vbox, FALSE, _("File identification tool"), GTK_ORIENTATION_VERTICAL);
	external_preview_select_entry = tab_completion_new(group, options->external_preview.select);
	tab_completion_add_select_button(external_preview_select_entry, _("Select file identification tool"), FALSE, nullptr, nullptr, nullptr);

	group = pref_group_new(vbox, FALSE, _("Preview extraction tool"), GTK_ORIENTATION_VERTICAL);
	external_preview_extract_entry = tab_completion_new(group, options->external_preview.extract);
	tab_completion_add_select_button(external_preview_extract_entry, _("Select preview extraction tool"), FALSE, nullptr, nullptr, nullptr);


	pref_spacer(group, PREF_PAD_GROUP);

	pref_line(vbox, PREF_PAD_SPACE);
	group = pref_group_new(vbox, FALSE, _("Thread pool limits"), GTK_ORIENTATION_VERTICAL);

	threads_string_label = pref_label_new(group, _("This option limits the number of threads (or cpu cores) that Geeqie will use when running duplicate checks.\nThe value 0 means all available cores will be used."));
	gtk_label_set_wrap(GTK_LABEL(threads_string_label), TRUE);

	pref_spacer(vbox, PREF_PAD_GROUP);

	dupes_threads_spin = pref_spin_new_int(vbox, _("Duplicate check:"), _("max. threads"), 0, get_cpu_cores(), 1, options->threads.duplicates, &c_options->threads.duplicates);
	gtk_widget_set_tooltip_markup(dupes_threads_spin, _("Set to 0 for unlimited"));
}

/* stereo tab */
static void config_tab_stereo(GtkWidget *notebook, ConfOptions *c_options)
{
	GtkWidget *group;

	GtkWidget *vbox = scrolled_notebook_page(notebook, _("Stereo"));

	group = pref_group_new(vbox, FALSE, _("Windowed stereo mode"), GTK_ORIENTATION_VERTICAL);

	add_stereo_mode_menu(group, _("Windowed stereo mode"), options->stereo.mode, &c_options->stereo.mode, false);
	add_stereo_mode_options(group, options->stereo.mode, c_options->stereo.tmp);

	group = pref_group_new(vbox, FALSE, _("Fullscreen stereo mode"), GTK_ORIENTATION_VERTICAL);

	GtkWidget *fs_button = pref_checkbox_new_int(group, _("Use different settings for fullscreen"),
	                                             options->stereo.enable_fsmode, &c_options->stereo.enable_fsmode);
	GtkWidget *box = pref_box_new(group, FALSE, GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
	pref_checkbox_link_sensitivity(fs_button, box);

	add_stereo_mode_menu(box, _("Fullscreen stereo mode"), options->stereo.fsmode, &c_options->stereo.fsmode, true);
	add_stereo_mode_options(box, options->stereo.fsmode, c_options->stereo.fstmp);

	GtkWidget *group2 = pref_group_new(box, FALSE, _("Fixed position"), GTK_ORIENTATION_VERTICAL);
	GtkWidget *table = pref_table_new(group2, 5, 3, FALSE, FALSE);
	pref_table_spin_new_int(table, 0, 0, _("Width"), nullptr, 1, 5000, 1,
	                        options->stereo.fixed_size.width, &c_options->stereo.fixed_size.width);
	pref_table_spin_new_int(table, 3, 0, _("Height"), nullptr, 1, 5000, 1,
	                        options->stereo.fixed_size.height, &c_options->stereo.fixed_size.height);
	pref_table_spin_new_int(table, 0, 1, _("Left X"), nullptr, 0, 5000, 1,
	                        options->stereo.fixed_left.x, &c_options->stereo.fixed_left.x);
	pref_table_spin_new_int(table, 3, 1, _("Left Y"), nullptr, 0, 5000, 1,
	                        options->stereo.fixed_left.y, &c_options->stereo.fixed_left.y);
	pref_table_spin_new_int(table, 0, 2, _("Right X"), nullptr, 0, 5000, 1,
	                        options->stereo.fixed_right.x, &c_options->stereo.fixed_right.x);
	pref_table_spin_new_int(table, 3, 2, _("Right Y"), nullptr, 0, 5000, 1,
	                        options->stereo.fixed_right.y, &c_options->stereo.fixed_right.y);
}

/* Main preferences window */
static GtkWidget *config_window_create(LayoutWindow *lw, ConfOptions *c_options)
{
	GtkWidget *configwindow = window_new("preferences", PIXBUF_INLINE_ICON_CONFIG, _("Preferences"));
	window_close_on_escape(configwindow, GTK_PHASE_CAPTURE);
	DEBUG_NAME(configwindow);
	if (lw && lw->window) gtk_window_set_transient_for(GTK_WINDOW(configwindow), GTK_WINDOW(lw->window));
	g_signal_connect(G_OBJECT(configwindow), "close-request",
			 G_CALLBACK(config_window_delete), NULL);
	if (options->save_dialog_window_positions)
		{
		gtk_window_set_default_size(GTK_WINDOW(configwindow), lw->options.preferences_window.rect.width, lw->options.preferences_window.rect.height);
		}
	else
		{
		gtk_window_set_default_size(GTK_WINDOW(configwindow), CONFIG_WINDOW_DEF_WIDTH, CONFIG_WINDOW_DEF_HEIGHT);
		}
	gtk_window_set_resizable(GTK_WINDOW(configwindow), TRUE);

	GtkWidget *win_vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, PREF_PAD_SPACE);
	gtk_widget_set_margin_top(win_vbox, PREF_PAD_BORDER);
	gtk_widget_set_margin_bottom(win_vbox, PREF_PAD_BORDER);
	gtk_widget_set_margin_start(win_vbox, PREF_PAD_BORDER);
	gtk_widget_set_margin_end(win_vbox, PREF_PAD_BORDER);
	gtk_window_set_child(GTK_WINDOW(configwindow), win_vbox);

	GtkWidget *notebook = gtk_notebook_new();
	gtk_notebook_set_tab_pos(GTK_NOTEBOOK(notebook), GTK_POS_LEFT);
	gtk_notebook_set_scrollable(GTK_NOTEBOOK(notebook), TRUE);
	gtk_widget_set_hexpand(notebook, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(win_vbox))) == GTK_ORIENTATION_HORIZONTAL ? TRUE : FALSE);
	gtk_widget_set_vexpand(notebook, gtk_orientable_get_orientation(GTK_ORIENTABLE(GTK_BOX(win_vbox))) == GTK_ORIENTATION_VERTICAL ? TRUE : FALSE);
	gtk_box_append(GTK_BOX(win_vbox), notebook);

	config_tab_general(notebook, c_options);
	config_tab_image(notebook, c_options);
	config_tab_osd(notebook, c_options);
	config_tab_windows(notebook, c_options);
	config_tab_accelerators(notebook);
	config_tab_files(notebook, c_options);
	config_tab_metadata(notebook, c_options);
	config_tab_keywords(notebook);
	config_tab_color(notebook, c_options);
	config_tab_stereo(notebook, c_options);
	config_tab_behavior(notebook, c_options);
	config_tab_toolbar(notebook, configwindow, TOOLBAR_MAIN);
	config_tab_toolbar(notebook, configwindow, TOOLBAR_STATUS);
	config_tab_advanced(notebook, c_options);

	gtk_notebook_set_current_page(GTK_NOTEBOOK(notebook), lw->options.preferences_window.page_number);

	GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, PREF_PAD_BUTTON_GAP);
	gtk_widget_set_halign(hbox, GTK_ALIGN_END);
	gtk_box_append(GTK_BOX(win_vbox), hbox);

	pref_button_new(hbox, GQ_ICON_HELP, _("Help"),
	                G_CALLBACK(config_window_help_cb), notebook);

	pref_button_new(hbox, GQ_ICON_CANCEL, _("Cancel"),
	                G_CALLBACK(config_window_close_cb), nullptr);

	GtkWidget *button = pref_button_new(hbox, GQ_ICON_OK, "OK",
	                                    G_CALLBACK(config_window_ok_cb), notebook);
	gtk_window_set_default_widget(GTK_WINDOW(configwindow), button);

	return configwindow;
}

/*
 *-----------------------------------------------------------------------------
 * config window show (public)
 *-----------------------------------------------------------------------------
 */

void show_config_window(LayoutWindow *lw)
{
	if (!configwindow)
		{
		if (!c_options) c_options = conf_options_new();

		configwindow = config_window_create(lw, c_options);
		}

	gtk_window_present(GTK_WINDOW(configwindow));
}

/*
 *-----------------
 * about window
 *-----------------
 */

void show_about_window(LayoutWindow *lw)
{
	GDataInputStream *data_stream;
	GInputStream *in_stream_authors;
	GInputStream *in_stream_translators;
	ZoneDetect *cd;
	gchar *author_line;
	gchar *authors[1000];
	gint i_authors = 0;
	gint n = 0;
	gsize bytes_read;
	gsize length;
	gsize size;
	guint32 flags;

	g_autoptr(GString) copyright = g_string_new(_("This program comes with absolutely no warranty.\nGNU General Public License, version 2 or later.\nSee https://www.gnu.org/licenses/old-licenses/gpl-2.0.html\n\n"));

	g_autofree gchar *timezone_path = g_build_filename(get_rc_dir(), TIMEZONE_DATABASE_FILE, NULL);
	if (g_file_test(timezone_path, G_FILE_TEST_EXISTS))
		{
		cd = ZDOpenDatabase(timezone_path);
		if (cd)
			{
			copyright = g_string_append(copyright, ZDGetNotice(cd));
			}
		else
			{
			log_printf("Error: Init of timezone database %s failed\n", timezone_path); // NOTRANSLATE: Diagnostic message.
			}
		ZDCloseDatabase(cd);
		}

	copyright = g_string_append(copyright, _("\n\nMap Data Open Database License OpenStreetMap Contributors Map Imagery CC-BY-SA 2.0"));
	copyright = g_string_append(copyright, _("\n\nSome icons by https://www.flaticon.com"));

	in_stream_authors = g_resources_open_stream(GQ_RESOURCE_PATH_CREDITS "/authors", G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);

	data_stream = g_data_input_stream_new(in_stream_authors);

	authors[0] = nullptr;
	while ((author_line = g_data_input_stream_read_line(G_DATA_INPUT_STREAM(data_stream), &length, nullptr, nullptr)))
		{
		authors[i_authors] = author_line;
		i_authors++;
		}
	authors[i_authors] = nullptr;

	g_input_stream_close(in_stream_authors, nullptr, nullptr);

	constexpr auto translators_path = GQ_RESOURCE_PATH_CREDITS "/translators";

	g_resources_get_info(translators_path, G_RESOURCE_LOOKUP_FLAGS_NONE, &size, &flags, nullptr);

	in_stream_translators = g_resources_open_stream(translators_path, G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
	g_autofree auto *translators = static_cast<gchar *>(g_malloc0(size));
	g_input_stream_read_all(in_stream_translators, translators, size, &bytes_read, nullptr, nullptr);
	g_input_stream_close(in_stream_translators, nullptr, nullptr);

	g_autofree gchar *comment = g_strconcat(_("Project created by John Ellis\nGQview 1998\nGeeqie 2007\n\n\nDevelopment and bug reports:\n"),
	                                        GQ_EMAIL_ADDRESS, _("\nhttps://github.com/BestImageViewer/geeqie/issues"), NULL);

	const gchar *artists[2] = {
	    "Néstor Díaz Valencia <nestor@estudionexos.com>",
	    nullptr,
	};

	gtk_show_about_dialog(GTK_WINDOW(lw->window),
	                      "title", _("About Geeqie"),
	                      "resizable", TRUE,
	                      "program-name", GQ_APPNAME,
	                      "version", VERSION,
	                      "logo-icon-name", PIXBUF_INLINE_LOGO,
	                      "icon-name", PIXBUF_INLINE_ICON,
	                      "website", GQ_WEBSITE,
	                      "website-label", _("Website"),
	                      "comments", comment,
	                      "artists", artists,
	                      "authors", authors,
	                      "translator-credits", translators,
	                      "wrap-license", TRUE,
	                      "license", copyright->str,
	                      NULL);

	while(n < i_authors)
		{
		g_free(authors[n]);
		n++;
		}

	g_object_unref(data_stream);
	g_object_unref(in_stream_authors);
	g_object_unref(in_stream_translators);
}

/*
 *-----------------------------------------------------------------------------
 * timezone database routines
 *-----------------------------------------------------------------------------
 */

static void timezone_async_ready_cb(GObject *source_object, GAsyncResult *res, gpointer data)
{
	auto tz = static_cast<TZData *>(data);

	if (!g_cancellable_is_cancelled(tz->cancellable))
		{
		generic_dialog_close(tz->gd);
		}

	g_autoptr(GError) error = nullptr;
	if (g_file_copy_finish(G_FILE(source_object), res, &error))
		{
		g_autofree gchar *tmp_filename = g_file_get_path(tz->tmp_g_file);
		FileData *fd = file_data_new_simple(tmp_filename);

		g_autofree gchar *tmp_dir = open_archive(fd);
		if (tmp_dir)
			{
			g_autofree gchar *timezone_bin = g_build_filename(tmp_dir, TIMEZONE_DATABASE_VERSION, TIMEZONE_DATABASE_FILE, NULL);
			if (isfile(timezone_bin))
				{
				move_file(timezone_bin, tz->timezone_database_user);
				}
			else
				{
				warning_dialog(_("Warning: Cannot open timezone database file"), _("See the Log Window"), GQ_ICON_DIALOG_WARNING, nullptr);
				}

			// The folder in /tmp is deleted in exit_program_final()
			}
		else
			{
			warning_dialog(_("Warning: Cannot open timezone database file"), _("See the Log Window"), GQ_ICON_DIALOG_WARNING, nullptr);
			}
		file_data_unref(fd);
		}
	else
		{
		file_util_warning_dialog(_("Error: Timezone database download failed"), error->message, GQ_ICON_DIALOG_ERROR, nullptr);
		}

	g_file_delete(tz->tmp_g_file, nullptr, nullptr);
	g_clear_object(&tz->tmp_g_file);
	g_object_unref(tz->cancellable);
	g_object_unref(tz->timezone_database_gq);
}

static void timezone_progress_cb(goffset current_num_bytes, goffset total_num_bytes, gpointer data)
{
	auto tz = static_cast<TZData *>(data);

	if (g_cancellable_is_cancelled(tz->cancellable)) return;

	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(tz->progress), static_cast<gdouble>(current_num_bytes) / total_num_bytes);
}

static void timezone_cancel_button_cb(GenericDialog *, gpointer data)
{
	auto tz = static_cast<TZData *>(data);

	g_cancellable_cancel(tz->cancellable);
}

static void timezone_database_install_cb(GtkWidget *widget, gpointer data)
{
	auto tz = static_cast<TZData *>(data);

	if (tz->tmp_g_file) return;

	GFileIOStream *io_stream;
	g_autoptr(GError) error = nullptr;
	tz->tmp_g_file = g_file_new_tmp("geeqie_timezone_XXXXXX", &io_stream, &error);

	if (error)
		{
		file_util_warning_dialog(_("Timezone database download failed"), error->message, GQ_ICON_DIALOG_ERROR, nullptr);
		log_printf("Error: Download timezone database failed:\n%s", error->message); // NOTRANSLATE: Diagnostic message.
		g_clear_object(&tz->tmp_g_file);
		return;
		}

	tz->timezone_database_gq = g_file_new_for_uri(TIMEZONE_DATABASE_WEB);

	tz->gd = generic_dialog_new(_("Timezone database"), "download_timezone_database", nullptr, TRUE, timezone_cancel_button_cb, tz);

	generic_dialog_add_message(tz->gd, GQ_ICON_DIALOG_INFO, _("Downloading timezone database"), nullptr, FALSE);

	tz->progress = gtk_progress_bar_new();
	gtk_box_append(GTK_BOX(tz->gd->vbox), tz->progress);

	gtk_window_present(GTK_WINDOW(tz->gd->dialog));
	tz->cancellable = g_cancellable_new();
	g_file_copy_async(tz->timezone_database_gq, tz->tmp_g_file, G_FILE_COPY_OVERWRITE, G_PRIORITY_LOW, tz->cancellable, timezone_progress_cb, tz, timezone_async_ready_cb, tz);

	gtk_button_set_label(GTK_BUTTON(widget), _("Update"));
}

GtkWidget *get_config_window()
{
	return configwindow;
}

/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
