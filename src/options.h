/*
 * Copyright (C) 2008 - 2016 The Geeqie Team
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
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef OPTIONS_H
#define OPTIONS_H

#include <string>
#include <vector>

#include <gdk/gdk.h>
#include <glib.h>

#include "filefilter.h"
#include "geometry.h"
#include "gq-color.h"
#include "main-defines.h"

enum ColorScheme : guint {
	COLOR_SCHEME_SYSTEM = 0,
	COLOR_SCHEME_LIGHT,
	COLOR_SCHEME_DARK
};

enum ImageClickAction : guint {
	IMAGE_CLICK_FOCUS = 0,
	IMAGE_CLICK_NEXT,
	IMAGE_CLICK_OPEN,
	IMAGE_CLICK_FULLSCREEN,
	IMAGE_CLICK_LEGACY,
	IMAGE_CLICK_ACTION
};

enum DupeSelectType : guint;
enum ScrollReset : guint;
enum TextPosition : gint;

#define COLOR_PROFILE_INPUTS 4
#define OVERLAY_SCREEN_DISPLAY_PROFILE_COUNT 4

/**
 * @enum DnDAction
 * drag and drop default action
 */
enum DnDAction {
	DND_ACTION_ASK,
	DND_ACTION_COPY,
	DND_ACTION_MOVE
};

enum ClipboardSelection {
	CLIPBOARD_PRIMARY   = 0,
	CLIPBOARD_CLIPBOARD = 1,
	CLIPBOARD_BOTH      = 2
};

enum RectangleDrawAspectRatio {
	RECTANGLE_DRAW_ASPECT_RATIO_NONE = 0,
	RECTANGLE_DRAW_ASPECT_RATIO_ONE_ONE,
	RECTANGLE_DRAW_ASPECT_RATIO_FOUR_THREE,
	RECTANGLE_DRAW_ASPECT_RATIO_THREE_TWO,
	RECTANGLE_DRAW_ASPECT_RATIO_SIXTEEN_NINE
};

enum OverlayScreenDisplaySelectedTab {
	OVERLAY_SCREEN_DISPLAY_1 = 0,
	OVERLAY_SCREEN_DISPLAY_2,
	OVERLAY_SCREEN_DISPLAY_3,
	OVERLAY_SCREEN_DISPLAY_4
};

enum ZoomMode {
	ZOOM_RESET_ORIGINAL	= 0,
	ZOOM_RESET_FIT_WINDOW	= 1,
	ZOOM_RESET_NONE		= 2
};

enum ZoomStyle {
	ZOOM_GEOMETRIC	= 0,
	ZOOM_ARITHMETIC	= 1
};

struct ConfOptions
{
	/* ui */
	gchar *date_time_format;
	gboolean progressive_key_scrolling;
	guint keyboard_scroll_step;
	gboolean place_dialogs_under_mouse;
	gboolean mousewheel_scrolls;
	gboolean show_birdseye;
	ImageClickAction image_click_action;
	gchar *image_click_command;
	gchar *image_click_command_standalone;
	/* Read only to migrate older configuration files. */
	gboolean image_lm_click_nav;
	gboolean image_l_click_archive;
	gboolean image_l_click_video;
	gchar *image_l_click_video_editor;
	gboolean show_icon_names;
	gboolean show_star_rating;
	struct {
		gboolean enabled;
		gchar *red;
		gchar *yellow;
		gchar *green;
		gchar *blue;
		gchar *purple;
	} color_labels;
	gboolean show_collection_infotext;
	gboolean show_collection_marks;
	gboolean draw_rectangle;
	gboolean show_predefined_keyword_tree;
	gchar *keyword_tree_file;
	gboolean keyword_tree_file_pending;
	gboolean overunderexposed;
	gboolean expand_menu_toolbar;
	gboolean hamburger_menu;
	ColorScheme color_scheme;

	/* various */
	gboolean tree_descend_subdirs;
	gboolean view_dir_list_single_click_enter;

	gboolean circular_selection_lists;

	gboolean auto_next_folder;

	gboolean lazy_image_sync;
	gboolean update_on_time_change;

	guint duplicates_similarity_threshold;
	guint duplicates_match;
	gboolean duplicates_thumbnails;
	DupeSelectType duplicates_select_type;
	gboolean rot_invariant_sim;
	gboolean sort_totals;

	gint open_recent_list_maxsize;
	gint recent_collections_list_maxsize;
	gint recent_folder_image_list_maxsize;
	gint dnd_icon_size;
	DnDAction dnd_default_action;
	ClipboardSelection clipboard_selection;
	RectangleDrawAspectRatio rectangle_draw_aspect_ratio;
	gboolean rectangle_draw_portrait;

	gboolean save_window_positions;
	gboolean save_window_workspace;
	gboolean save_window_monitor;
	gboolean save_window_fullscreen;
	gboolean tools_restore_state; /**< Legacy configuration key retained for compatibility. */
	gboolean sidebars_with_tools;
	gboolean save_dialog_window_positions;
	gboolean hide_window_decorations;
	gboolean show_window_ids;

	gint log_window_lines;

	gboolean marks_save;		/**< save marks on exit */
	gchar *marks_tooltips[FILEDATA_MARKS_SIZE];

	gboolean with_rename;
	gboolean collections_duplicates;
	gboolean hide_window_in_fullscreen;
	gboolean hide_osd_in_fullscreen;

	gchar *help_search_engine;

	/* file ops */
	struct {
		gboolean enable_in_place_rename;

		gboolean confirm_delete;
		gboolean confirm_move_to_trash;
		gboolean confirm_delete_dir;
		gboolean confirm_move_dir_to_trash;
		gboolean enable_delete_key;
		gboolean safe_delete_enable;
		gboolean use_system_trash;
		gchar *safe_delete_path;
		gint safe_delete_folder_maxsize;
		gboolean no_trash;
	} file_ops;

	/* image */
	struct {
		gboolean exif_rotate_enable;
		ScrollReset scroll_reset_method;
		gboolean fit_window_to_image;
		gboolean limit_window_size;
		gint max_window_size;
		gboolean limit_autofit_size;
		gint max_autofit_size;
		gint max_enlargement_size;

		gint tile_cache_max;	/**< in megabytes */
		gint image_cache_max;   /**< in megabytes */
		gint jpeg_decode_memory_limit; /**< in MiB */
		gboolean enable_read_ahead;
		gint read_ahead_images;
		gboolean read_ahead_until_full;

		ZoomMode zoom_mode;
		gboolean zoom_2pass;
		gboolean zoom_to_fit_allow_expand;
		gboolean allow_overscroll;
		gboolean nearest_above_200;
		GdkInterpType zoom_quality;
		gint zoom_increment;	/**< 100 is 1.0, 5 is 0.05, 200 is 2.0, etc. */
		ZoomStyle zoom_style;

		gboolean use_custom_border_color_in_fullscreen;
		gboolean use_custom_border_color;
		GdkRGBA border_color;
		GdkRGBA alpha_color_1;
		GdkRGBA alpha_color_2;

		gint tile_size;
	} image;

	/* thumbnails */
	struct {
		GqSize size;
		gint memory_cache_size; /**< Shared file-pane thumbnail budget in MiB. Visible thumbnails are protected. */
		gboolean enable_caching;
		gboolean background_generation; /**< Generate remaining file-pane thumbnails when disk caching is enabled. */
		gboolean cache_into_dirs;
		gchar *cache_dir;
		gboolean spec_standard;
		GdkInterpType quality;
		gboolean use_exif;
		gboolean use_color_management;
		gboolean use_ft_metadata;
	} thumbnails;

	/* file filtering */
	struct {
		gboolean show_hidden_files;
		gboolean dot_prefix_hidden_files;
		gboolean show_parent_directory;
		gboolean show_dot_directory;
		gboolean disable_file_extension_checks;
		gboolean disable;
	} file_filter;

	struct {
		gchar *ext;
	} sidecar;

	/* collections */
	struct {
		gboolean rectangular_selection;
	} collections;

	/* shell */
	struct {
		gchar *path;
		gchar *options;
	} shell;

	/* file sorting */
	struct {
		gboolean case_sensitive; /**< file sorting method (case) */
	} file_sort;

	/* slideshow */
	struct {
		gint delay;	/**< in tenths of a second */
		gint delay_step; /**< Faster/Slower adjustment, in tenths of a second. */
		gboolean random;
		gboolean repeat;
		gboolean blurred_background;
		gint transition; /**< GtkStackTransitionType */
		gint transition_duration; /**< milliseconds */
	} slideshow;

	/* fullscreen */
	struct {
		gint screen;
		gboolean clean_flip;
		gboolean disable_saver;
		gboolean cover_monitor; /**< cover the monitor in the current space instead of using a fullscreen space (macOS) */
	} fullscreen;

	/* image overlay */
	struct ImageOverlay {
		gchar *template_string;
		gint x;
		gint y;
		GqColor text_color;
		GqColor background;
		gchar *font;
	} image_overlay;

	ImageOverlay image_overlay_n[OVERLAY_SCREEN_DISPLAY_PROFILE_COUNT];

	OverlayScreenDisplaySelectedTab overlay_screen_display_selected_profile;

	/* color profiles */
	struct {
		gboolean enabled;
		gint input_type;
		gchar *input_file[COLOR_PROFILE_INPUTS];
		gchar *input_name[COLOR_PROFILE_INPUTS];
		gchar *screen_file;
		gboolean use_image;
		gboolean use_x11_screen_profile;
		gint render_intent;
	} color_profile;

	/* Metadata */
	struct {
		gboolean enable_metadata_dirs;

		gboolean save_in_image_file;
		gboolean save_legacy_IPTC;
		gboolean warn_on_write_problems;

		gboolean save_legacy_format;

		gboolean sync_grouped_files;

		gboolean confirm_write;
		gint confirm_timeout;
		gboolean confirm_after_timeout;
		gboolean confirm_on_image_change;
		gboolean confirm_on_dir_change;
		gboolean keywords_case_sensitive;
		gboolean write_orientation;
		gboolean sidecar_extended_name;

		gboolean check_spelling;
	} metadata;

	/* Stereo */
	struct Stereo {
		gint mode;
		gint fsmode;
		gboolean enable_fsmode;
		GqSize fixed_size;
		GqPoint fixed_left;
		GqPoint fixed_right;
		/**
		 * @struct ModeOptions
		 * options in this struct are packed to mode and fsmode entries
		 */
		struct ModeOptions {
			gboolean mirror_right;
			gboolean mirror_left;
			gboolean flip_right;
			gboolean flip_left;
			gboolean swap;
			gboolean temp_disable;
		};
		ModeOptions tmp;
		ModeOptions fstmp;
	} stereo;

	/* External preview extraction */
	struct {
		gboolean enable;
		gchar *select; /**< path to executable */
		gchar *extract; /**< path to executable */
	} external_preview;

	/**
	 * @struct cp_mv_rn
	 * copy move rename
	 */
	struct {
		gint auto_start;
		gchar *auto_end;
		gint auto_padding;
		gint formatted_start;
	} cp_mv_rn;

	/* log window */
	struct {
		gboolean paused;
		bool line_wrap;
		gboolean timer_data;
		gchar *action; /** Command for selected log text or the current line. */
	} log_window;

	/* star rating */
	struct {
		gunichar star;
		gunichar rejected;
	} star_rating;

	/* Printer */
	struct {
		gchar *image_font;
		gchar *page_font;
		gboolean show_image_text;
		gboolean show_page_text;
		gchar *page_text;
		TextPosition image_text_position;
		TextPosition page_text_position;
		gchar *template_string;
		gboolean proof_sheet;
		gint image_scale;
		gint proof_width;
		gint proof_height;
	} printer;

	/* Threads */
	struct {
		gint duplicates;
	} threads;

	/* Selectable bars */
	struct {
		gboolean menu_bar;
		gboolean tool_bar;
		gboolean status_bar;
	} selectable_bars;

	/* Alternate similarity algorithm */
	struct {
		gboolean enabled;
	} alternate_similarity_algorithm;

	gchar *mouse_button_8; /**< user-definable mouse buttons */
	gchar *mouse_button_9; /**< user-definable mouse buttons */

	gboolean class_filter[FILE_FORMAT_CLASSES]; /**< class file filter */
	guint rating_filter; /**< rating file filter */

	gboolean read_metadata_in_idle;

	std::vector<std::string> disabled_plugins;
};

struct CommandLine
{
	gchar *log_file;
};

extern ConfOptions *options;
extern CommandLine *command_line;

ConfOptions *conf_options_new();
void setup_default_options(ConfOptions *options);
gboolean save_options(ConfOptions *options);
gboolean load_options(ConfOptions *options, bool load_layouts = true);
void set_default_image_overlay_template_string(ConfOptions *options);
/** Resolve a completed image click without delaying navigation for double-click detection. */
ImageClickAction image_click_get_action(const ConfOptions *settings, bool standalone, guint press_count);
/** Whether middle click navigates backward instead of changing the wheel mode. */
bool image_click_navigation_enabled(const ConfOptions *settings, bool standalone = false);

#endif /* OPTIONS_H */
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
