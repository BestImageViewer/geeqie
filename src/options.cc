/*
 * Copyright (C) 2008, 2016 The Geeqie Team -
 *
 * Authors: Vladimir Nadvornik, Laurent Monin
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
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA. */

#include "options.h"

#include <cstring>

#include <gdk-pixbuf/gdk-pixbuf.h>

#include "intl.h"
#include "keyword-tree-file.h"
#include "layout-image.h"
#include "layout.h"
#include "main-defines.h"
#include "main.h"
#include "misc.h"
#include "pixbuf-renderer.h"
#include "print.h"
#include "rcfile.h"
#include "ui-fileops.h"

namespace
{

gchar *default_shell_path()
{
#ifdef _WIN32
	if (gq_prefix)
		{
		g_autofree gchar *shell = g_build_filename(gq_prefix, "runtime", "usr", "bin", GQ_DEFAULT_SHELL_PATH, nullptr);
		if (g_file_test(shell, G_FILE_TEST_IS_REGULAR)) return g_steal_pointer(&shell);
		}

	// An uninstalled developer build can use the host MSYS2 shell.
	constexpr char msys_shell[] = "C:/msys64/usr/bin/sh.exe";
	if (g_file_test(msys_shell, G_FILE_TEST_IS_REGULAR)) return g_strdup(msys_shell);

	g_autofree gchar *shell = g_find_program_in_path(GQ_DEFAULT_SHELL_PATH);
	return shell ? g_steal_pointer(&shell) : g_strdup(msys_shell);
#else
	return g_strdup(GQ_DEFAULT_SHELL_PATH);
#endif
}

constexpr gint DEFAULT_THUMB_WIDTH = 96;
constexpr gint DEFAULT_THUMB_HEIGHT = 72;

void image_overlay_init(ConfOptions::ImageOverlay &image_overlay)
{
	image_overlay.template_string = nullptr;
	image_overlay.x = 10;
	image_overlay.y = -10;
	image_overlay.text_color = { 0, 0, 0, 255 };
	image_overlay.background = { 240, 240, 240, 210 };
	image_overlay.font = g_strdup("Sans 10"); // NOTRANSLATE: Font description.
}

} // namespace

ConfOptions *options;
CommandLine *command_line;

ConfOptions *conf_options_new()
{
	gint i;

	auto *options = g_new0(ConfOptions, 1);

	options->alternate_similarity_algorithm.enabled = FALSE;

	options->collections.rectangular_selection = FALSE;

	options->color_profile.enabled = TRUE;
	options->color_profile.input_type = 0;
	options->color_profile.screen_file = nullptr;
	options->color_profile.use_image = TRUE;
	options->color_profile.use_x11_screen_profile = TRUE;
	options->color_profile.render_intent = 0;

	options->dnd_icon_size = 48;
	options->dnd_default_action = DND_ACTION_ASK;
	options->duplicates_similarity_threshold = 99;
	options->rot_invariant_sim = TRUE;
	options->sort_totals = FALSE;
	options->rectangle_draw_aspect_ratio = RECTANGLE_DRAW_ASPECT_RATIO_NONE;
	options->rectangle_draw_portrait = FALSE;

	options->file_filter.disable = FALSE;
	options->file_filter.show_dot_directory = FALSE;
	options->file_filter.show_hidden_files = FALSE;
	options->file_filter.dot_prefix_hidden_files = FALSE;
	options->file_filter.show_parent_directory = TRUE;
	options->file_filter.disable_file_extension_checks = FALSE;

	options->save_window_positions = TRUE;
	options->sidebars_with_tools = FALSE;
	options->save_window_workspace = FALSE;
	options->save_window_monitor = FALSE;
	options->save_window_fullscreen = FALSE;
	options->tools_restore_state = TRUE;
	options->save_dialog_window_positions = TRUE;
	options->hide_window_decorations = FALSE;
	options->show_window_ids = FALSE;

	options->file_ops.confirm_delete = TRUE;
	options->file_ops.confirm_move_to_trash = TRUE;
	options->file_ops.confirm_delete_dir = TRUE;
	options->file_ops.confirm_move_dir_to_trash = TRUE;
	options->file_ops.enable_delete_key = TRUE;
	options->file_ops.use_system_trash = TRUE;
	options->file_ops.enable_in_place_rename = TRUE;
	options->file_ops.safe_delete_enable = TRUE;
	options->file_ops.safe_delete_folder_maxsize = 5120;
	options->file_ops.safe_delete_path = nullptr;
	options->file_ops.no_trash = FALSE;

	options->file_sort.case_sensitive = FALSE;

	options->fullscreen.clean_flip = FALSE;
	options->fullscreen.disable_saver = TRUE;
	options->fullscreen.cover_monitor = FALSE;
	options->fullscreen.screen = -1;

	options->marks_save = TRUE;
	options->with_rename = FALSE;
	options->collections_duplicates = FALSE;
	options->hide_window_in_fullscreen = TRUE;
	options->hide_osd_in_fullscreen = FALSE;

	memset(&options->image.border_color, 0, sizeof(options->image.border_color));
	memset(&options->image.alpha_color_1, 0, sizeof(options->image.alpha_color_1));
	memset(&options->image.alpha_color_2, 0, sizeof(options->image.alpha_color_2));
	options->image.border_color.red = static_cast<gdouble>(0x009999) / 65535;
	options->image.border_color.green = static_cast<gdouble>(0x009999) / 65535;
	options->image.border_color.blue = static_cast<gdouble>(0x009999) / 65535;
/* alpha channel checkerboard background (same as gimp) */
	options->image.alpha_color_1.red = static_cast<gdouble>(0x009999) / 65535;
	options->image.alpha_color_1.green = static_cast<gdouble>(0x009999) / 65535;
	options->image.alpha_color_1.blue = static_cast<gdouble>(0x009999) / 65535;
	options->image.alpha_color_2.red = static_cast<gdouble>(0x006666) / 65535;
	options->image.alpha_color_2.green = static_cast<gdouble>(0x006666) / 65535;
	options->image.alpha_color_2.blue = static_cast<gdouble>(0x006666) / 65535;
	options->image.enable_read_ahead = TRUE;
	options->image.read_ahead_images = 4;
	options->image.read_ahead_until_full = FALSE;
	options->image.exif_rotate_enable = TRUE;
	options->image.fit_window_to_image = FALSE;
	options->image.limit_autofit_size = FALSE;
	options->image.limit_window_size = TRUE;
	options->image.max_autofit_size = 100;
	options->image.max_enlargement_size = 900;
	options->image.max_window_size = 90;
	options->image.scroll_reset_method = ScrollReset::NOCHANGE;
	options->image.tile_cache_max = 64;
	options->image.image_cache_max = 128; /* 4 x 10MPix */
	options->image.jpeg_decode_memory_limit = 1024;
	options->image.use_custom_border_color = FALSE;
	options->image.use_custom_border_color_in_fullscreen = TRUE;
	options->image.zoom_2pass = TRUE;
	options->image.zoom_increment = 5;
	options->image.zoom_mode = ZOOM_RESET_NONE;
	options->image.zoom_quality = GDK_INTERP_BILINEAR;
	options->image.zoom_to_fit_allow_expand = FALSE;
	options->image.allow_overscroll = FALSE;
	options->image.nearest_above_200 = FALSE;
	options->image.zoom_style = ZOOM_GEOMETRIC;
	options->image.tile_size = 128;

	image_overlay_init(options->image_overlay);

	for (auto &image_overlay : options->image_overlay_n)
		{
		image_overlay_init(image_overlay);
		}

	options->lazy_image_sync = FALSE;
	options->mousewheel_scrolls = FALSE;
	options->show_birdseye = FALSE;
	options->image_click_action = IMAGE_CLICK_FOCUS;
	options->image_click_command = g_strdup("win.main-win-focus-image");
	options->image_click_command_standalone = g_strdup("win.image-win-focus-image");
	options->image_lm_click_nav = FALSE;
	options->image_l_click_archive = FALSE;
	options->image_l_click_video = TRUE;
	options->image_l_click_video_editor = g_strdup("");
	options->open_recent_list_maxsize = 10;
	options->recent_collections_list_maxsize = 100;
	options->recent_folder_image_list_maxsize = 10;
	options->place_dialogs_under_mouse = FALSE;

	options->date_time_format = g_strdup("");
	options->progressive_key_scrolling = TRUE;
	options->keyboard_scroll_step = 1;

	options->metadata.enable_metadata_dirs = FALSE;
	options->metadata.save_in_image_file = FALSE;
	options->metadata.save_legacy_IPTC = FALSE;
	options->metadata.warn_on_write_problems = TRUE;
	options->metadata.save_legacy_format = FALSE;
	options->metadata.sync_grouped_files = TRUE;
	options->metadata.confirm_write = TRUE;
	options->metadata.confirm_after_timeout = FALSE;
	options->metadata.confirm_timeout = 10;
	options->metadata.confirm_on_image_change = FALSE;
	options->metadata.confirm_on_dir_change = TRUE;
	options->metadata.keywords_case_sensitive = FALSE;
	options->metadata.write_orientation = TRUE;
	options->metadata.sidecar_extended_name = FALSE;
	options->metadata.check_spelling = TRUE;

	options->show_icon_names = TRUE;
	options->show_star_rating = FALSE;
	options->color_labels.enabled = TRUE;
	gchar **label_names[] = {&options->color_labels.red, &options->color_labels.yellow, &options->color_labels.green,
	                        &options->color_labels.blue, &options->color_labels.purple};
	const gchar *label_defaults[] = {"Red", "Yellow", "Green", "Blue", "Purple"}; // NOTRANSLATE: Interoperable XMP label values.
	for (guint i = 0; i < G_N_ELEMENTS(label_names); ++i)
		{
		g_free(*label_names[i]);
		*label_names[i] = g_strdup(label_defaults[i]);
		}
	options->show_collection_infotext = FALSE;
	options->show_collection_marks = FALSE;
	options->show_predefined_keyword_tree = TRUE;
	options->expand_menu_toolbar = FALSE;
	options->hamburger_menu = FALSE;
	options->color_scheme = COLOR_SCHEME_SYSTEM;

	options->slideshow.delay = 50;
	options->slideshow.delay_step = 5;
	options->slideshow.random = FALSE;
	options->slideshow.repeat = FALSE;
	options->slideshow.blurred_background = FALSE;
	options->slideshow.transition = 0;
	options->slideshow.transition_duration = 300;

	options->thumbnails.cache_into_dirs = FALSE;
	options->thumbnails.enable_caching = TRUE;
	options->thumbnails.size = { DEFAULT_THUMB_WIDTH, DEFAULT_THUMB_HEIGHT };
	options->thumbnails.memory_cache_size = 64;
	options->thumbnails.background_generation = FALSE;
	options->thumbnails.quality = GDK_INTERP_TILES;
	options->thumbnails.spec_standard = TRUE;
	options->thumbnails.use_exif = FALSE;
	options->thumbnails.use_color_management = FALSE;
	options->thumbnails.use_ft_metadata = TRUE;

	options->tree_descend_subdirs = FALSE;
	options->view_dir_list_single_click_enter = TRUE;
	options->circular_selection_lists = TRUE;
	options->auto_next_folder = FALSE;
	options->update_on_time_change = TRUE;
	options->clipboard_selection = CLIPBOARD_BOTH;

	options->stereo.fixed_size = { 1920, 1080 };
	options->stereo.fixed_left = { 0, 0 };
	options->stereo.fixed_right = { 0, 1125 };

	options->log_window_lines = 1000;
	options->log_window.line_wrap = false;
	options->log_window.paused = FALSE;
	options->log_window.timer_data = TRUE;
	options->log_window.action = g_strdup("echo");

	options->read_metadata_in_idle = FALSE;
	options->star_rating.star = STAR_RATING_STAR;
	options->star_rating.rejected = STAR_RATING_REJECTED;

	options->printer.template_string = nullptr;
	options->printer.image_scale = 100;
	options->printer.proof_width = 144;
	options->printer.proof_height = 144;
	options->printer.image_font = g_strdup("Serif 10"); // NOTRANSLATE: Font description.
	options->printer.page_font = g_strdup("Serif 10"); // NOTRANSLATE: Font description.
	options->printer.page_text = g_strdup("");
	options->printer.image_text_position = FOOTER_1;
	options->printer.page_text_position = HEADER_1;

	options->threads.duplicates = get_cpu_cores() - 1;

	options->disabled_plugins.clear();

	options->mouse_button_8 = g_strdup("win.main-win-image-back");
	options->mouse_button_9 = g_strdup("win.main-win-image-forward");

	for (i = 0; i < FILE_FORMAT_CLASSES; i++)
		{
		options->class_filter[i] = TRUE;
		}

	 /* Always start with the filter disabled. Extracting Rating
	  * from the metadata takes time
	  */
	options->rating_filter = 0;

	return options;
}

void setup_default_options(ConfOptions *options)
{
	gint i;

	g_free(options->file_ops.safe_delete_path);
	options->file_ops.safe_delete_path = g_strdup(get_trash_dir());

	for (i = 0; i < COLOR_PROFILE_INPUTS; i++)
		{
		options->color_profile.input_file[i] = nullptr;
		options->color_profile.input_name[i] = nullptr;
		}

	set_default_image_overlay_template_string(options);
	options->sidecar.ext = g_strdup("%raw;.jpg;.gqv;.xmp;.pp3;.arp;%unknown");

	options->shell.path = default_shell_path();
	options->shell.options = g_strdup(GQ_DEFAULT_SHELL_OPTIONS);

	for (i = 0; i < FILEDATA_MARKS_SIZE; i++)
		{
		options->marks_tooltips[i] = g_strdup_printf("%s%d", _("Mark "), i + 1);
		}

	options->help_search_engine = g_strdup(HELP_SEARCH_ENGINE);
}

static void sync_options_with_current_state(ConfOptions *options)
{
	LayoutWindow *lw = get_current_layout();

	if (lw)
		{
		layout_sync_options_with_current_state(lw);

		options->color_profile.enabled = layout_image_color_profile_get_use(lw);
		layout_image_color_profile_get(lw,
		                               options->color_profile.input_type,
		                               options->color_profile.use_image);
		}

}

gboolean save_options(ConfOptions *options)
{
	keyword_tree_file_save();
	sync_options_with_current_state(options);

	g_autofree gchar *rc_path = g_build_filename(get_rc_dir(), RC_FILE_NAME, NULL);
	return save_config_to_file(rc_path, options, nullptr);
}

gboolean load_options(ConfOptions *, bool load_layouts)
{
	gboolean success;

	if (isdir(GQ_SYSTEM_WIDE_DIR))
		{
		g_autofree gchar *rc_path = g_build_filename(GQ_SYSTEM_WIDE_DIR, RC_FILE_NAME, NULL);
		success = isfile(rc_path) && load_config_from_file(rc_path, TRUE, load_layouts);
		DEBUG_LOG(DebugCategory::CONFIG, success ? 2 : 1, "Loading options from %s … %s", rc_path, success ? "done" : "failed"); // NOTRANSLATE: Diagnostic message.
		}

	g_autofree gchar *rc_path = g_build_filename(get_rc_dir(), RC_FILE_NAME, NULL);
	success = isfile(rc_path) && load_config_from_file(rc_path, TRUE, load_layouts);
	DEBUG_LOG(DebugCategory::CONFIG, success ? 2 : 1, "Loading options from %s … %s", rc_path, success ? "done" : "failed"); // NOTRANSLATE: Diagnostic message.
	return success;
}

void set_default_image_overlay_template_string(ConfOptions *options)
{
	g_free(options->image_overlay.template_string);
	options->image_overlay.template_string = g_strdup(DEFAULT_OVERLAY_INFO);
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */

bool image_click_navigation_enabled(const ConfOptions *settings, bool standalone)
{
	const gchar *command = standalone ? settings->image_click_command_standalone : settings->image_click_command;
	if (!command) return false;
	if (g_str_has_prefix(command, "win.")) command += 4;
	return g_strcmp0(command, standalone ? "image-win-step-next" : "main-win-next-image") == 0;
}

ImageClickAction image_click_get_action(const ConfOptions *settings, bool standalone, guint press_count)
{
	if (image_click_navigation_enabled(settings, standalone)) return IMAGE_CLICK_NEXT;
	const gchar *command = standalone ? settings->image_click_command_standalone : settings->image_click_command;
	if (command && g_str_has_prefix(command, "win.")) command += 4;
	if (g_strcmp0(command, standalone ? "image-win-focus-image" : "main-win-focus-image") == 0)
		return press_count == 2 ? IMAGE_CLICK_FULLSCREEN : IMAGE_CLICK_FOCUS;
	return press_count > 1 ? IMAGE_CLICK_FOCUS : IMAGE_CLICK_ACTION;
}
