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

#ifndef LAYOUT_H
#define LAYOUT_H

#include <functional>

#include <glib.h>
#include <gtk/gtk.h>

#include "bar-sort.h"
#include "filedata.h"
#include "toolbar.h"
#include "window-placement.h"

enum DirViewType : guint;
enum FileViewType : guint;
enum class FileViewProgressKind;
enum ImageSplitMode : gint;

struct CollectionData;
struct AnimationData;
struct FullScreenData;
struct ImageWindow;
struct RcString;
struct SlideShow;
struct ViewDir;
struct ViewFile;

#define MAX_SPLIT_IMAGES 4

enum LayoutLocation : int {
	LAYOUT_HIDE   = 0,
	LAYOUT_LEFT   = 1 << 0,
	LAYOUT_RIGHT  = 1 << 1,
	LAYOUT_TOP    = 1 << 2,
	LAYOUT_BOTTOM = 1 << 3
};

enum StartUpPath {
	STARTUP_PATH_CURRENT	= 0,
	STARTUP_PATH_LAST,
	STARTUP_PATH_HOME,
};

struct LayoutOptions
{
	gchar *id;

	gchar *order;
	gint style;

	DirViewType dir_view_type;
	FileViewType file_view_type;

	FileData::FileList::SortSettings dir_view_list_sort;
	FileData::FileList::SortSettings file_view_list_sort;

	gboolean show_thumbnails;
	gboolean show_marks;
	gboolean show_file_filter;
	gboolean show_directory_date;
	gint shortcuts_icon_size; /**< logical pixels */
	gboolean shortcuts_grid;
	gboolean show_info_pixel;
	gboolean split_pane_sync;
	gboolean ignore_alpha;

	struct {
		GdkRectangle rect;
		gboolean maximized;
		gboolean fullscreen;          /**< The window itself fills its monitor, independent of the image fullscreen window */
		gint hdivider_pos;
		gint vdivider_pos;
		WindowPlacements placements; /**< Geometry on each monitor the window was used on */
	} main_window;

	struct {
		GdkRectangle rect;
		gint vdivider_pos;
	} float_window;

	struct {
		gint vdivider_pos;
	} folder_window;

	struct {
		gint vdivider_pos;
	} file_view_list;

	struct {
		guint state;
		gint histogram_channel;
		gint histogram_mode;
	} image_overlay;

	GdkRectangle log_window;

	struct {
		GdkRectangle rect;
		gint page_number;
	} preferences_window;

	GdkRectangle search_window;

	struct {
		GdkRectangle rect;
		gint vdivider_pos;
	} dupe_window;

	GdkRectangle advanced_exif_window;

	gboolean tools_float;
	gboolean tools_hidden;
	gboolean selectable_toolbars_hidden;

	struct {
		gboolean info;
		gboolean sort;
		gboolean tools_float;
		gboolean tools_hidden;
		gboolean hidden;
	} bars_state;

	gchar *home_path;

	StartUpPath startup_path;

	gboolean animate;
	gint workspace;

	BarSort bar_sort;
	gint sort_manager_width;
};

/** Main window dividers whose proportions are remembered: horizontal, vertical, and between shortcuts and folders */
constexpr gint LAYOUT_RESTORED_DIVIDERS = 3;

/** A divider position applied from a restored ratio */
struct LayoutRestoredDivider
{
	gint size;     /**< Size of the pane when the ratio was applied, 0 before it is */
	gint position; /**< Position the ratio was applied as */
};

struct LayoutWindow
{
	LayoutOptions options;
GtkBuilder *builder;

	FileData *dir_fd;

	/* base */

	GtkWidget *window;
	gint64 image_click_fullscreen_time = 0;

	GtkWidget *main_box;

	GtkWidget *group_box;
	guint views_idle_id;
	GtkWidget *h_pane;
	GtkWidget *v_pane;
	WindowPlacement restore_placement; /**< Placement applied when the window is mapped */
	gboolean main_window_was_maximized; /**< Last observed maximized state outside main-window fullscreen */
	gboolean main_window_was_fullscreen; /**< Last observed main-window fullscreen state */
	GtkWidget *folder_pane;            /**< Paned between shortcuts and folders, weak pointer */
	GtkWidget *shortcuts;              /**< Shortcuts bookmark list, weak pointer */
	gulong restore_dividers_id;        /**< Handler applying the divider ratios of restore_placement on layout */
	GdkSurface *restore_dividers_surface; /**< Surface restore_dividers_id is connected to, weak pointer */
	LayoutRestoredDivider restore_dividers[LAYOUT_RESTORED_DIVIDERS];
	GtkWidget *scrolled_window;

	/* menus, path selector */

	guint ui_editors_id;
	guint toolbar_merge_id[TOOLBAR_COUNT];
	GList *toolbar_actions[TOOLBAR_COUNT];

	GtkWidget *path_entry;

	/* image */

	LayoutLocation image_location;

	ImageWindow *image;

	ImageWindow *split_images[MAX_SPLIT_IMAGES];
	gboolean split_images_selected[MAX_SPLIT_IMAGES];
	ImageSplitMode split_mode;
	GtkEventController *split_images_touchpad_zoom[MAX_SPLIT_IMAGES];
	gint active_split_image;

	GtkWidget *split_image_widget;
	GtkSizeGroup *split_image_sizegroup;

	/* tools window (float) */

	GtkWidget *tools;
	GtkWidget *tools_pane;

	GtkWidget *menu_tool_bar; /**< Combined menu and toolbar box */
	GtkWidget *menu_bar; /**< referenced by lw, exist during whole lw lifetime */
	GtkWidget *menu_bar_scrolled = nullptr; /**< Referenced wrapper retained while the layout is rebuilt. */
	GtkWidget *hamburger_menu_button;
	GtkWidget *hamburger_menu_previous_focus;
	GMenuModel *menu_model;
	/* toolbar */

	GtkWidget *toolbar[TOOLBAR_COUNT]; /**< referenced by lw, exist during whole lw lifetime */

	GtkWidget *back_button;

	/* dir view */

	LayoutLocation dir_location;

	ViewDir *vd;
	GtkWidget *dir_view;

	/* file view */

	LayoutLocation file_location;

	ViewFile *vf;
	gpointer collection_confirm_data = nullptr;

	GtkWidget *file_view;

	GtkWidget *info_box; /**< status bar */
	GtkWidget *info_progress_bar; /**< status bar */
	gdouble metadata_progress = 0;
	GtkWidget *info_sort; /**< status bar */
	GtkWidget *info_status; /**< status bar */
	GtkWidget *info_details; /**< status bar */
	GtkWidget *info_preload; /**< status bar preload state icon */
	GtkWidget *info_zoom; /**< status bar */
	GtkWidget *info_pixel; /**< status bar */

	/* slide show */

	SlideShow *slideshow;

	/* full screen */

	FullScreenData *full_screen;
	GtkEventController *touchpad_zoom;

	/* misc */

	GtkWidget *utility_box; /**< referenced by lw, exist during whole lw lifetime */
	bool sidebars_in_tools = false;
	GtkWidget *utility_paned; /**< between image and bar */
	GtkWidget *sort_manager_paned; /**< between image/info sidebar and Sort Manager */
	guint sort_manager_restore_id;
	GtkWidget *bar_sort;
	GtkWidget *bar;

	gboolean bar_sort_enabled; /**< Set during start-up, and checked when the editors have loaded */

	GtkWidget *exif_window;
	GtkWidget *sar_window; /**< Search and Run window */

	AnimationData *animation;

	GtkWidget *log_window;
};

LayoutWindow *layout_new_from_config(const gchar **attribute_names, const gchar **attribute_values, gboolean use_commandline);
void layout_update_from_config(LayoutWindow *lw, const gchar **attribute_names, const gchar **attribute_values);
LayoutWindow *layout_new_from_default();

void layout_close(LayoutWindow *lw);
void layout_free(LayoutWindow *lw);

LayoutWindow *get_current_layout();
gboolean layout_valid(LayoutWindow **lw);

void layout_show_config_window(LayoutWindow *lw);

void layout_sync_options_with_current_state(LayoutWindow *lw);
/**
 * @brief Keeps the main window dividers at the ratios of restore_placement until the user moves one.
 */
void layout_restore_dividers(LayoutWindow *lw);
void layout_write_config(LayoutWindow *lw, RcString &rc);


LayoutWindow *layout_find_by_image(ImageWindow *imd);
LayoutWindow *layout_find_by_image_fd(ImageWindow *imd);
LayoutWindow *layout_find_by_layout_id(const gchar *id);

const gchar *layout_get_path(LayoutWindow *lw);
gboolean layout_set_path(LayoutWindow *lw, const gchar *path);
gboolean layout_set_fd(LayoutWindow *lw, FileData *fd);
gboolean layout_set_collection(LayoutWindow *lw, CollectionData *cd);
gboolean layout_confirm_collection_leave(LayoutWindow *lw, const std::function<void()> &continuation, gboolean force);

void layout_status_update_progress(LayoutWindow *lw, FileViewProgressKind kind, gdouble val, const gchar *text);
void layout_status_update_info(LayoutWindow *lw, const gchar *text);
void layout_status_update_image(LayoutWindow *lw);
void layout_status_update_all(LayoutWindow *lw);

GList *layout_list(LayoutWindow *lw);
guint layout_list_count(LayoutWindow *lw, gint64 *bytes = nullptr);
FileData *layout_list_get_fd(LayoutWindow *lw, gint index);
gint layout_list_get_index(LayoutWindow *lw, FileData *fd);
void layout_list_sync_fd(LayoutWindow *lw, FileData *fd);
gchar *layout_get_window_list();

GList *layout_selection_list(LayoutWindow *lw);
/* return list of indices for selection */
std::vector<int> layout_selection_list_by_index(LayoutWindow *lw);
guint layout_selection_count(LayoutWindow *lw, gint64 *bytes = nullptr);
void layout_select_all(LayoutWindow *lw);
void layout_select_none(LayoutWindow *lw);
void layout_select_invert(LayoutWindow *lw);
void layout_select_list(LayoutWindow *lw, const FileDataList *list);

void layout_mark_to_selection(LayoutWindow *lw, gint mark, MarkToSelectionMode mode);
void layout_selection_to_mark(LayoutWindow *lw, gint mark, SelectionToMarkMode mode);

void layout_mark_filter_toggle(LayoutWindow *lw, gint mark);

void layout_refresh(LayoutWindow *lw);

void layout_thumb_set(LayoutWindow *lw, gboolean enable);

void layout_marks_set(LayoutWindow *lw, gboolean enable);

void layout_file_filter_set(LayoutWindow *lw, gboolean enable);

void layout_sort_set_files(LayoutWindow *lw, FileData::FileList::SortSettings settings);
gboolean layout_sort_get(LayoutWindow *lw, FileData::FileList::SortSettings &settings);

gboolean layout_geometry_get_dividers(LayoutWindow *lw, gint *h, gint *v);

void layout_views_set(LayoutWindow *lw, DirViewType dir_view_type, FileViewType file_view_type);

void layout_views_set_sort_dir(LayoutWindow *lw, FileData::FileList::SortSettings settings);

void layout_status_update(LayoutWindow *lw, const gchar *text);

void layout_style_set(LayoutWindow *lw, gint style, const gchar *order);

void layout_menu_update_edit();
bool layout_hamburger_menu_toggle(LayoutWindow *lw);
void layout_styles_update();
void layout_colors_update();


void layout_tools_float_set(LayoutWindow *lw, gboolean popped, gboolean hidden);
gboolean layout_tools_float_get(LayoutWindow *lw, gboolean *popped, gboolean *hidden);

void layout_tools_float_toggle(LayoutWindow *lw);
void layout_tools_hide_toggle(LayoutWindow *lw);

void layout_selectable_toolbars_toggle(LayoutWindow *lw);

void layout_info_pixel_set(LayoutWindow *lw, gboolean show);

void layout_split_change(LayoutWindow *lw, ImageSplitMode mode);

void save_layout(LayoutWindow *lw);
gchar *layout_get_unique_id();


guint layout_window_count();
LayoutWindow *layout_window_first();

using LayoutWindowCallback = std::function<void(LayoutWindow *)>;
void layout_window_foreach(const LayoutWindowCallback &lw_cb);

gboolean layout_window_is_displayed(const gchar *id);

gboolean layout_focus_files(LayoutWindow *lw);

void layout_open_archive(const FileData *fd);

#endif
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
