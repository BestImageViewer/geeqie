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

#include "ui-fileops.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <gio/gio.h>
#ifdef G_OS_UNIX
#include <gio/gunixmounts.h>
#endif
#include <glib-object.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>

#include <config.h>

#include "filefilter.h"
#include "intl.h"
#include "layout.h"
#include "main-defines.h"
#include "md5-util.h"
#include "ui-utildlg.h"
#include "utilops.h"
#include "win32-compat.h"

/*
 *-----------------------------------------------------------------------------
 * generic file information and manipulation routines (public)
 *-----------------------------------------------------------------------------
 */

namespace
{

using FileDescriptor = int;
G_DEFINE_AUTO_CLEANUP_FREE_FUNC(FileDescriptor, close, -1) // NOLINT(readability-non-const-parameter)

void encoding_dialog(const gchar *path)
{
	static gboolean warned_user = FALSE;
	GenericDialog *gd;
	const gchar *lc;
	const gchar *bf;

	if (warned_user) return;
	warned_user = TRUE;

	lc = getenv("LANG");
	bf = getenv("G_BROKEN_FILENAMES");

	g_autoptr(GString) string = g_string_new(_("One or more filenames are not encoded with the preferred locale character set.\n"));
	g_string_append_printf(string, _("Operations on, and display of these files with %s may not succeed.\n"), PACKAGE);
	g_string_append(string, "\n");
	g_string_append(string, _("If your filenames are not encoded in utf-8, try setting the environment variable G_BROKEN_FILENAMES=1\n"));
	if (bf)
		g_string_append_printf(string, _("It appears G_BROKEN_FILENAMES is set to %s\n"), bf);
	else
		g_string_append(string, _("It appears G_BROKEN_FILENAMES is not set\n"));
	g_string_append(string, "\n");
	g_string_append_printf(string, _("The locale appears to be set to \"%s\"\n(set by the LANG environment variable)\n"), (lc) ? lc : "undefined");
	if (lc && (strstr(lc, "UTF-8") || strstr(lc, "utf-8")))
		{
		g_autofree gchar *name = g_convert(path, -1, "UTF-8", "ISO-8859-1", nullptr, nullptr, nullptr);
		string = g_string_append(string, _("\nPreferred encoding appears to be UTF-8, however the file:\n"));
		g_string_append_printf(string, "\"%s\"\n", (name) ? name : _("[name not displayable]"));

		if (g_utf8_validate(path, -1, nullptr))
			g_string_append_printf(string, _("\"%s\" is encoded in valid UTF-8."), (name) ? name : _("[name not displayable]"));
		else
			g_string_append_printf(string, _("\"%s\" is not encoded in valid UTF-8."), (name) ? name : _("[name not displayable]"));
		g_string_append(string, "\n");
		}

	gd = generic_dialog_new(_("Filename encoding locale mismatch"),
				"locale warning", nullptr, TRUE, nullptr, nullptr);
	generic_dialog_add_button(gd, GQ_ICON_CLOSE, _("Close"), nullptr, TRUE);

	generic_dialog_add_message(gd, GQ_ICON_DIALOG_WARNING,
				   _("Filename encoding locale mismatch"), string->str, TRUE);

	gtk_window_present(GTK_WINDOW(gd->dialog));
}

} // namespace

#if GQ_DEBUG_PATH_UTF8
gchar *path_to_utf8_debug(const gchar *path, const gchar *file, gint line)
#else
gchar *path_to_utf8(const gchar *path)
#endif
{
	gchar *utf8;

	if (!path) return nullptr;

	g_autoptr(GError) error = nullptr;
	utf8 = g_filename_to_utf8(path, -1, nullptr, nullptr, &error);
	if (error)
		{
#if GQ_DEBUG_PATH_UTF8
		log_printf("%s:%d: Unable to convert filename to UTF-8:\n%s\n%s\n", file, line, path, error->message);
#else
		log_printf("Unable to convert filename to UTF-8:\n%s\n%s\n", path, error->message); // NOTRANSLATE: Diagnostic message.
#endif
		encoding_dialog(path);
		}

	if (!utf8)
		{
		/* just let it through, but bad things may happen */
		utf8 = g_strdup(path);
		}

	return utf8;
}

#if GQ_DEBUG_PATH_UTF8
gchar *path_from_utf8_debug(const gchar *utf8, const gchar *file, gint line)
#else
gchar *path_from_utf8(const gchar *utf8)
#endif
{
	gchar *path;

	if (!utf8) return nullptr;

	g_autoptr(GError) error = nullptr;
	path = g_filename_from_utf8(utf8, -1, nullptr, nullptr, &error);
	if (error)
		{
#if GQ_DEBUG_PATH_UTF8
		log_printf("%s:%d: Unable to convert filename to locale from UTF-8:\n%s\n%s\n", file, line, utf8, error->message);
#else
		log_printf("Unable to convert filename to locale from UTF-8:\n%s\n%s\n", utf8, error->message); // NOTRANSLATE: Diagnostic message.
#endif
		}

	if (!path)
		{
		/* if invalid UTF-8, text probably still in original form, so just copy it */
		path = g_strdup(utf8);
		}

	return path;
}

/* first we try the HOME environment var, if that doesn't work, we try g_get_homedir(). */
const gchar *homedir()
{
	static gchar *home = []()
	{
		gchar *home = path_to_utf8(getenv("HOME"));
		if (home) return home;

		return path_to_utf8(g_get_home_dir());
	}();

	DEBUG_LOG(DebugCategory::FILES, 3, "Home directory: %s", home); // NOTRANSLATE: Diagnostic message.

	return home;
}

const gchar *get_desktop_dir()
{
	static const gchar *desktop_dir = path_to_utf8(g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP));

	return desktop_dir;
}

const gchar *xdg_data_home_get()
{
	static const gchar *xdg_data_home = path_to_utf8(g_get_user_data_dir());

	return xdg_data_home;
}

const gchar *xdg_config_home_get()
{
	static const gchar *xdg_config_home = path_to_utf8(g_get_user_config_dir());

	return xdg_config_home;
}

const gchar *xdg_cache_home_get()
{
	static const gchar *xdg_cache_home = path_to_utf8(g_get_user_cache_dir());

	return xdg_cache_home;
}

const gchar *get_rc_dir()
{
#if USE_XDG
	static gchar *rc_dir = g_build_filename(xdg_config_home_get(), GQ_APPNAME_LC, NULL);
#else
	static gchar *rc_dir = g_build_filename(homedir(), GQ_RC_DIR, NULL);
#endif

	return rc_dir;
}

const gchar *get_collections_dir()
{
#if USE_XDG
	static gchar *collections_dir = g_build_filename(xdg_data_home_get(), GQ_APPNAME_LC, GQ_COLLECTIONS_DIR, NULL);
#else
	static gchar *collections_dir = g_build_filename(get_rc_dir(), GQ_COLLECTIONS_DIR, NULL);
#endif

	return collections_dir;
}

const gchar *get_trash_dir()
{
#if USE_XDG
	static gchar *trash_dir = g_build_filename(xdg_data_home_get(), GQ_APPNAME_LC, GQ_TRASH_DIR, NULL);
#else
	static gchar *trash_dir = g_build_filename(get_rc_dir(), GQ_TRASH_DIR, NULL);
#endif

	return trash_dir;
}

const gchar *get_window_layouts_dir()
{
#if USE_XDG
	static gchar *window_layouts_dir = g_build_filename(xdg_config_home_get(), GQ_APPNAME_LC, GQ_WINDOW_LAYOUTS_DIR, NULL);
#else
	static gchar *window_layouts_dir = g_build_filename(get_rc_dir(), GQ_WINDOW_LAYOUTS_DIR, NULL);
#endif

	return window_layouts_dir;
}

gboolean stat_utf8(const gchar *s, struct stat *st)
{
	if (!s) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);

	return stat(sl, st) == 0;
}

gboolean lstat_utf8(const gchar *s, struct stat *st)
{
	if (!s) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);

#ifdef _WIN32
	return stat(sl, st) == 0;
#else
	return lstat(sl, st) == 0;
#endif
}

gboolean isname(const gchar *s)
{
	struct stat st;

	return stat_utf8(s, &st);
}

gboolean isfile(const gchar *s)
{
	struct stat st;

	return (stat_utf8(s, &st) && S_ISREG(st.st_mode));
}

gboolean isdir(const gchar *s)
{
	struct stat st;

	return (stat_utf8(s, &st) && S_ISDIR(st.st_mode));
}

gboolean islink(const gchar *s)
{
#ifdef _WIN32
	return s && g_file_test(s, G_FILE_TEST_IS_SYMLINK);
#else
	struct stat st;

	return (lstat_utf8(s, &st) && S_ISLNK(st.st_mode));
#endif
}

gint64 filesize(const gchar *s)
{
	struct stat st;

	if (!stat_utf8(s, &st)) return 0;
	return st.st_size;
}

time_t filetime(const gchar *s)
{
	struct stat st;

	if (!stat_utf8(s, &st)) return 0;
	return st.st_mtime;
}

gboolean filetime_set(const gchar *s, time_t tval)
{
	if (tval <= 0) return FALSE;

	struct utimbuf ut;
	ut.actime = ut.modtime = tval;

	g_autofree gchar *sl = path_from_utf8(s);

	return utime(sl, &ut) == 0;
}

gboolean is_readable_file(const gchar *s)
{
	if (!s || !s[0] || !isfile(s)) return FALSE;
	return access_file(s, R_OK);
}

gboolean access_file(const gchar *s, gint mode)
{
	if (!s || !s[0]) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);

	return access(sl, mode) == 0;
}

gboolean unlink_file(const gchar *s)
{
	if (!s) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);

	return unlink(sl) == 0;
}

gboolean mkdir_utf8(const gchar *s, gint mode)
{
	if (!s) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);

	return g_mkdir(sl, mode) == 0;
}

gboolean rmdir_utf8(const gchar *s)
{
	if (!s) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);

	return rmdir(sl) == 0;
}

gboolean copy_file_attributes(const gchar *s, const gchar *t, gint perms, gint mtime)
{
	if (!s || !t) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);

	struct stat st;
	if (stat(sl, &st) != 0) return FALSE;

	g_autofree gchar *tl = path_from_utf8(t);
	gboolean ret = TRUE;

	/* set the dest file attributes to that of source (ignoring errors) */

	if (perms)
		{
#ifndef _WIN32
		/* Ignores chown errors, while still doing chown
		   (so root still can copy files preserving ownership) */
		[[maybe_unused]] int err = chown(tl, st.st_uid, st.st_gid);
#endif

		if (chmod(tl, st.st_mode) < 0)
			{
			struct stat st2;
			if (stat(tl, &st2) != 0 || st2.st_mode != st.st_mode)
				{
				ret = FALSE;
				}
			}
		}

	struct utimbuf tb;
	tb.actime = st.st_atime;
	tb.modtime = st.st_mtime;
	if (mtime && utime(tl, &tb) < 0) ret = FALSE;

	return ret;
}

#ifndef _WIN32
/* paths are in filesystem encoding */
static gboolean hard_linked(const gchar *a, const gchar *b)
{
	struct stat sta;
	struct stat stb;

	if (stat(a, &sta) !=  0 || stat(b, &stb) != 0) return FALSE;

	return (sta.st_dev == stb.st_dev &&
		sta.st_ino == stb.st_ino);
}

/* Paths use filesystem encoding. Resolve the containing directories, but never
 * the target: it may be dangling or contain another symlink followed by "..".
 */
static gboolean transfer_symbolic_link(const gchar *source, const gchar *destination, gboolean move)
{
	g_autofree gchar *link = g_file_read_link(source, nullptr);
	if (!link) return FALSE;
	g_autofree gchar *source_dir = g_path_get_dirname(source);
	g_autofree gchar *destination_dir = g_path_get_dirname(destination);
	g_autofree gchar *source_parent = realpath(source_dir, nullptr);
	g_autofree gchar *destination_parent = realpath(destination_dir, nullptr);
	if (!source_parent || !destination_parent) return FALSE;
	const bool same_parent = strcmp(source_parent, destination_parent) == 0;
	g_autofree gchar *source_name = g_path_get_basename(source);
	g_autofree gchar *destination_name = g_path_get_basename(destination);
	if (same_parent && strcmp(source_name, destination_name) == 0) return TRUE;

	std::string target = link;
	if (!g_path_is_absolute(link) && !same_parent)
		{
		auto absolute = std::filesystem::path(source_parent);
		const auto relative = std::filesystem::path(link);
		auto component = relative.begin();
		// Leading dot components refer to the resolved containing directory.
		// Leave later components intact: a name followed by ".." may be a symlink.
		while (component != relative.end() && (*component == "." || *component == ".."))
			{
			if (*component == "..") absolute = absolute.parent_path();
			++component;
			}
		for (; component != relative.end(); ++component) absolute /= *component;
		target = absolute.lexically_relative(destination_parent).native();
		if (target.empty()) return FALSE;
		}

	if (move && target == link)
		{
		if (rename(source, destination) == 0) return TRUE;
		if (errno != EXDEV) return FALSE;
		}

	// Publish the complete link atomically without following an existing destination.
	g_autofree gchar *temporary = g_build_filename(destination_dir, ".geeqie-link-XXXXXX", nullptr);
	const gint fd = g_mkstemp(temporary);
	if (fd < 0) return FALSE;
	close(fd);
	if (unlink(temporary) != 0) return FALSE;
	if (symlink(target.c_str(), temporary) != 0) return FALSE;
	if (rename(temporary, destination) != 0)
		{
		unlink(temporary);
		return FALSE;
		}

	return !move || unlink(source) == 0;
}
#endif

gboolean copy_file(const gchar *s, const gchar *t)
{
	if (!s || !t) return FALSE;
#ifdef _WIN32
	g_autoptr(GFile) source = g_file_new_for_path(s);
	g_autoptr(GFile) destination = g_file_new_for_path(t);
	return g_file_copy(source, destination, static_cast<GFileCopyFlags>(G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS), nullptr, nullptr, nullptr, nullptr);
#else
	gchar buf[16384];
	size_t b;
	gint fd = -1;

	g_autofree gchar *sl = path_from_utf8(s);
	g_autofree gchar *tl = path_from_utf8(t);
	struct stat source_stat;
	if (lstat(sl, &source_stat) != 0) return FALSE;
	if (S_ISLNK(source_stat.st_mode)) return transfer_symbolic_link(sl, tl, FALSE);

	if (hard_linked(sl, tl))
		{
		return TRUE;
		}

	g_autoptr(FILE) fi = fopen(sl, "rb");
	if (!fi)
		{
		return FALSE;
		}

	/* First we write to a temporary file, then we rename it on success,
	   and attributes from original file are copied */
	g_autofree gchar *directory = g_path_get_dirname(tl);
	g_autofree gchar *randname = g_build_filename(directory, ".geeqie-copy-XXXXXX", nullptr);

	fd = g_mkstemp(randname);
	if (fd == -1)
		{
		return FALSE;
		}

	g_autoptr(FILE) fo = fdopen(fd, "wb");
	if (!fo)
		{
		close(fd);
		return FALSE;
		}

	while ((b = fread(buf, sizeof(gchar), sizeof(buf), fi)) != 0)
		{
		if (fwrite(buf, sizeof(gchar), b, fo) != b)
			{
			unlink(randname);
			return FALSE;
			}
		}

        /* close explicitly the files before rename and copy_file_attributes,
        to avoid buffered data being flushed after copy_file_attributes,
        which would reset mtime to current time (cf issue #1535) */
	fclose(fi); fi = nullptr;
	fclose(fo); fo = nullptr;

	if (rename(randname, tl) < 0)
		{
		unlink(randname);
		return FALSE;
		}

	return copy_file_attributes(s, t, TRUE, TRUE);
#endif
}

gboolean move_file(const gchar *s, const gchar *t)
{
	if (!s || !t) return FALSE;

#ifdef _WIN32
	g_autoptr(GFile) source = g_file_new_for_path(s);
	g_autoptr(GFile) destination = g_file_new_for_path(t);
	return g_file_move(source, destination, static_cast<GFileCopyFlags>(G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS), nullptr, nullptr, nullptr, nullptr);
#else
	g_autofree gchar *sl = path_from_utf8(s);
	g_autofree gchar *tl = path_from_utf8(t);
	struct stat source_stat;
	if (lstat(sl, &source_stat) != 0) return FALSE;
	if (S_ISLNK(source_stat.st_mode)) return transfer_symbolic_link(sl, tl, TRUE);
	if (rename(sl, tl) < 0)
		{
		/* this may have failed because moving a file across filesystems
		was attempted, so try copy and delete instead */

		if (!copy_file(s, t)) return FALSE;

		if (unlink(sl) < 0)
			{
			/* err, now we can't delete the source file so return FALSE */
			return FALSE;
			}
		}

	return TRUE;
#endif
}

gboolean rename_file(const gchar *s, const gchar *t)
{
	if (!s || !t) return FALSE;

	g_autofree gchar *sl = path_from_utf8(s);
	g_autofree gchar *tl = path_from_utf8(t);

	return rename(sl, tl) == 0;
}

gchar *get_current_dir()
{
	g_autofree gchar *pathl = g_get_current_dir();

	return path_to_utf8(pathl);
}

GList *string_list_copy(const GList *list)
{
	GList *new_list = nullptr;
	auto work = const_cast<GList *>(list);

	while (work)
		{
		gchar *path;

		path = static_cast<gchar *>(work->data);
		work = work->next;

		new_list = g_list_prepend(new_list, g_strdup(path));
		}

	return g_list_reverse(new_list);
}

GString *string_list_join(const GList *list, const gchar *sep)
{
	GString *result = g_string_new(nullptr);

	for (const GList *work = list; work; work = work->next)
		{
		auto *str = static_cast<gchar *>(work->data);
		if (!str) continue;

		if (result->len > 0)
			{
			result = g_string_append(result, sep);
			}

		result = g_string_append(result, str);
		}

	return result;
}

gchar *unique_filename(const gchar *path, const gchar *ext, const gchar *divider, gboolean pad)
{
	gint n = 1;

	if (!ext) ext = "";
	if (!divider) divider = "";

	g_autofree gchar *unique = g_strconcat(path, ext, NULL);
	while (isname(unique))
		{
		g_free(unique);
		if (pad)
			{
			unique = g_strdup_printf("%s%s%03d%s", path, divider, n, ext);
			}
		else
			{
			unique = g_strdup_printf("%s%s%d%s", path, divider, n, ext);
			}
		n++;
		if (n > 999)
			{
			/* well, we tried */
			return nullptr;
			}
		}

	return g_steal_pointer(&unique);
}

const gchar *filename_from_path(const gchar *path)
{
	const gchar *base;

	if (!path) return nullptr;

	base = strrchr(path, G_DIR_SEPARATOR);
	if (base) return base + 1;

	return path;
}

// Keep the drive prefix outside the part processed as a rooted path.
static size_t drive_prefix_length(const gchar *path)
{
#ifdef G_OS_WIN32
	if (g_ascii_isalpha(path[0]) && path[1] == ':' && G_IS_DIR_SEPARATOR(path[2])) return 2;
#else
	(void)path;
#endif
	return 0;
}

bool path_is_root(const gchar *path)
{
	const gchar *root = path + drive_prefix_length(path);
	return G_IS_DIR_SEPARATOR(root[0]) && root[1] == '\0';
}

gchar *remove_trailing_slash(const gchar *path)
{
	if (!path) return nullptr;

	size_t l = strlen(path);
	const size_t minimum = drive_prefix_length(path) + 1;
	while (l > minimum && G_IS_DIR_SEPARATOR(path[l - 1])) l--;

	return g_strndup(path, l);
}

gchar *remove_level_from_path(const gchar *path)
{
	if (!path) return g_strdup("");

	size_t length = strlen(path);
	while (length && !G_IS_DIR_SEPARATOR(path[length - 1])) length--;
	if (!length) return g_strdup("");
	if (length > drive_prefix_length(path) + 1) length--;
	return g_strndup(path, length);
}

gboolean file_extension_match(const gchar *path, const gchar *ext)
{
	if (!path) return FALSE;
	if (!ext) return TRUE;

	const size_t path_length = strlen(path);
	const size_t extension_length = strlen(ext);

	// Extensions are matched case-insensitively in ASCII. Byte offsets also
	// handle UTF-8 filenames correctly when the extension is ASCII.
	return path_length > extension_length &&
	       g_ascii_strncasecmp(path + path_length - extension_length, ext, extension_length) == 0;
}

gchar *remove_extension_from_path(const gchar *path)
{
	const gchar *reg_ext;

	if (!path) return nullptr;

	reg_ext = registered_extension_from_path(path);

	return g_strndup(path, strlen(path) - (reg_ext == nullptr ? 0 : strlen(reg_ext)));
}

/**
 * @brief Warning note: this modifies path string!
 */
void parse_out_relatives(gchar *path)
{
	gint s;
	gint t;

	if (!path) return;

#ifdef G_OS_WIN32
	g_strdelimit(path, "/", G_DIR_SEPARATOR);
	path += drive_prefix_length(path);
#endif
	s = t = 0;

	while (path[s] != '\0')
		{
		if (path[s] == G_DIR_SEPARATOR && path[s+1] == '.')
			{
			/* /. occurrence, let's see more */
			gint p = s + 2;

			if (path[p] == G_DIR_SEPARATOR || path[p] == '\0')
				{
				/* /./ or /., just skip this part */
				s = p;
				continue;
				}

			if (path[p] == '.' && (path[p+1] == G_DIR_SEPARATOR || path[p+1] == '\0'))
				{
				/* /../ or /.., remove previous part, ie. /a/b/../ becomes /a/ */
				s = p + 1;
				if (t > 0) t--;
				while (path[t] != G_DIR_SEPARATOR && t > 0) t--;
				continue;
				}
			}

		if (s != t) path[t] = path[s];
		t++;
		s++;
		}

	if (t == 0 && path[t] == G_DIR_SEPARATOR) t++;
	if (t > 1 && path[t-1] == G_DIR_SEPARATOR) t--;
	path[t] = '\0';
}

gboolean file_in_path(const gchar *name)
{
	if (!name) return FALSE;

	g_autofree gchar *path = g_strdup(getenv("PATH"));
	if (!path) return FALSE;

	g_auto(GStrv) paths = g_strsplit(path, ":", 0);
	g_autofree gchar *namel = path_from_utf8(name);

	for (gint i = 0; paths[i]; i++)
		{
		g_autofree gchar *f = g_build_filename(paths[i], namel, NULL);
		if (isfile(f)) return TRUE;
		}

	return FALSE;
}

gboolean recursive_mkdir_if_not_exists(const gchar *path, mode_t mode)
{
	if (!path) return FALSE;

	g_autofree gchar *local_path = path_from_utf8(path);
	if (!local_path) return FALSE;

	if (g_mkdir_with_parents(local_path, mode) != 0)
		{
		log_printf("create dir failed: %s (%s)\n", path, g_strerror(errno));
		return FALSE;
		}

	return TRUE;
}

/* does filename utf8 to filesystem encoding first */
gboolean md5_get_digest_from_file_utf8(const gchar *path, Md5Digest &digest)
{
	g_autofree gchar *pathl = path_from_utf8(path);

	return md5_get_digest_from_file(pathl, digest);
}

/**
 * @brief Generate md5 string from file,
 * on failure returns newly allocated copy of error_text, error_text may be NULL
 */
std::string md5_text_from_file_utf8(const gchar *path)
{
	g_autofree gchar *pathl = path_from_utf8(path);

	return md5_get_string_from_file(pathl);
}

/* Download web file
 */
struct WebData
{
	GenericDialog *gd;
	GCancellable *cancellable;
	LayoutWindow *lw;

	GtkWidget *progress;
	GFile *tmp_g_file;
	GFile *web_file;
};

static void web_file_async_ready_cb(GObject *source_object, GAsyncResult *res, gpointer data)
{
	auto web = static_cast<WebData *>(data);

	if (!g_cancellable_is_cancelled(web->cancellable))
		{
		generic_dialog_close(web->gd);
		}

	g_autoptr(GError) error = nullptr;
	if (g_file_copy_finish(G_FILE(source_object), res, &error))
		{
		g_autofree gchar *tmp_filename = g_file_get_parse_name(web->tmp_g_file); // @todo Is it required?
		layout_set_path(web->lw, g_file_get_path(web->tmp_g_file));
		}
	else
		{
		file_util_warning_dialog(_("Web file download failed"), error->message, GQ_ICON_DIALOG_ERROR, nullptr);
		}

	g_object_unref(web->tmp_g_file);
	web->tmp_g_file = nullptr;
	g_object_unref(web->cancellable);
	g_object_unref(web->web_file);
}

static void web_file_progress_cb(goffset current_num_bytes, goffset total_num_bytes, gpointer data)
{
	auto web = static_cast<WebData *>(data);

	if (!g_cancellable_is_cancelled(web->cancellable))
		{
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(web->progress), static_cast<gdouble>(current_num_bytes) / total_num_bytes);
		}
}

static void download_web_file_cancel_button_cb(GenericDialog *, gpointer data)
{
	auto web = static_cast<WebData *>(data);

	g_cancellable_cancel(web->cancellable);
}

/**
 * @brief Determine if file is a web URL
 * @param text File name to check
 * @param minimized
 * @param data Layout window or null
 * @returns Full path to the created temporary file or null
 *
 * If the file is a web file, start a background load to a temporary file.
 */
gchar *download_web_file(const gchar *text, gboolean minimized, gpointer data)
{
	g_autofree gchar *scheme = g_uri_parse_scheme(text);
	if (g_strcmp0("http", scheme) != 0 && g_strcmp0("https", scheme) != 0)
		{
		return nullptr;
		}

	FileFormatClass format_class = filter_file_get_class(text);
	if (format_class != FORMAT_CLASS_IMAGE &&
	    format_class != FORMAT_CLASS_RAWIMAGE &&
	    format_class != FORMAT_CLASS_VIDEO &&
	    format_class != FORMAT_CLASS_DOCUMENT)
		{
		return nullptr;
		}

	g_autoptr(GError) error = nullptr;
	g_autofree gchar *tmp_dir = g_dir_make_tmp("geeqie_XXXXXX", &error);
	if (error)
		{
		log_printf("Error: could not create temporary file n%s\n", error->message); // NOTRANSLATE: Diagnostic message.
		return nullptr;
		}

	auto *web = g_new0(WebData, 1);
	web->lw = static_cast<LayoutWindow *>(data);

	web->web_file = g_file_new_for_uri(text);

	g_autofree gchar *base = g_file_get_basename(web->web_file);
	web->tmp_g_file = g_file_new_for_path(g_build_filename(tmp_dir, base, NULL));

	web->gd = generic_dialog_new(_("Download web file"), "download_web_file", nullptr, TRUE, download_web_file_cancel_button_cb, web);

	g_autofree gchar *message = g_strconcat(_("Downloading "), base, NULL);
	generic_dialog_add_message(web->gd, GQ_ICON_DIALOG_INFO, message, nullptr, FALSE);

	web->progress = gtk_progress_bar_new();
	gtk_box_append(GTK_BOX(web->gd->vbox), web->progress);
	if (minimized)
		{
		gtk_window_minimize(GTK_WINDOW(web->gd->dialog));
		}

	gtk_window_present(GTK_WINDOW(web->gd->dialog));
	web->cancellable = g_cancellable_new();
	g_file_copy_async(web->web_file, web->tmp_g_file, G_FILE_COPY_OVERWRITE, G_PRIORITY_LOW, web->cancellable, web_file_progress_cb, web, web_file_async_ready_cb, web);

	return g_file_get_path(web->tmp_g_file);
}

namespace
{

constexpr auto TREE_ATTRIBUTES = G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_SIZE ","
    G_FILE_ATTRIBUTE_UNIX_DEVICE "," G_FILE_ATTRIBUTE_UNIX_INODE ","
    G_FILE_ATTRIBUTE_TIME_MODIFIED "," G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC ",time::modified-nsec,"
    G_FILE_ATTRIBUTE_TIME_CHANGED "," G_FILE_ATTRIBUTE_TIME_CHANGED_USEC ",time::changed-nsec";

struct TreeEntry
{
	std::string uri;
	GFileType type;
	guint32 device;
	guint64 inode;
	guint64 size;
	guint64 modified;
	guint32 modified_usec;
	guint32 modified_nsec;
	guint64 changed;
	guint32 changed_usec;
	guint32 changed_nsec;
};

using TreePlan = std::vector<TreeEntry>;

TreeEntry tree_entry(GFile *file, GFileInfo *info)
{
	g_autofree gchar *uri = g_file_get_uri(file);
	return {uri, g_file_info_get_file_type(info),
	        g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE),
	        g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_INODE),
	        static_cast<guint64>(g_file_info_get_size(info)),
	        g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED),
	        g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC),
	        g_file_info_get_attribute_uint32(info, "time::modified-nsec"),
	        g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_CHANGED),
	        g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_TIME_CHANGED_USEC),
	        g_file_info_get_attribute_uint32(info, "time::changed-nsec")};
}

bool tree_entry_matches(const TreeEntry &before, const TreeEntry &after, bool identity_only = false, bool ignore_changed = false)
{
	return before.type == after.type && before.device == after.device && before.inode == after.inode &&
	       (identity_only || (before.size == after.size && before.modified == after.modified &&
	                          before.modified_usec == after.modified_usec && before.modified_nsec == after.modified_nsec &&
	                          (ignore_changed || (before.changed == after.changed && before.changed_usec == after.changed_usec &&
	                                              before.changed_nsec == after.changed_nsec))));
}

GCancellable *tree_cancellable(FileTreeOperation *operation)
{
	return operation ? operation->cancellable : nullptr;
}

gboolean tree_progress(GFile *file, FileTreeOperation *operation, GError **error)
{
	if (operation && operation->progress) operation->progress(file, operation->data);
	return !g_cancellable_set_error_if_cancelled(tree_cancellable(operation), error);
}

// Retained for GLib 2.66 compatibility; the renamed mount APIs require 2.84.
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
#endif
#ifdef G_OS_UNIX
gboolean tree_mount_check(GFile *file, GFileInfo *info, guint32 root_device, GError **error)
{
	if (g_file_info_get_file_type(info) == G_FILE_TYPE_SYMBOLIC_LINK) return TRUE;
	g_autofree gchar *path = g_file_get_path(file);
	g_autofree gchar *resolved = path ? realpath(path, nullptr) : nullptr;
	// Cache the mount table per thread, refreshing it when the OS reports a change.
	// Checking device numbers alone misses bind mounts on the same filesystem.
	thread_local guint64 mounts_read = 0;
	thread_local std::unordered_set<std::string> mount_paths;
	if (!mounts_read || g_unix_mounts_changed_since(mounts_read))
		{
		mount_paths.clear();
		GList *mounts = g_unix_mounts_get(&mounts_read);
		for (GList *item = mounts; item; item = item->next)
			mount_paths.emplace(g_unix_mount_get_mount_path(static_cast<GUnixMountEntry *>(item->data)));
		g_list_free_full(mounts, reinterpret_cast<GDestroyNotify>(g_unix_mount_free));
		}
	const bool boundary = (resolved && mount_paths.count(resolved) > 0) ||
	                      g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE) != root_device;
	if (!boundary) return TRUE;
	g_autofree gchar *display = g_file_get_parse_name(file);
	g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Refusing to cross or remove a mount point:\n%s"), display);
	return FALSE;
}
#else
gboolean tree_mount_check(GFile *, GFileInfo *info, guint32, GError **error)
{
	// Trash also scans individual files, which require no directory traversal.
	if (g_file_info_get_file_type(info) == G_FILE_TYPE_REGULAR) return TRUE;

	// Do not traverse junctions or volume mount points without native boundary checks.
	g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
	                    _("Recursive file operations are not supported on this platform yet."));
	return FALSE;
}
#endif
#ifndef SHOW_ALL_DEPRECATED_WARNINGS
G_GNUC_END_IGNORE_DEPRECATIONS
#endif

gboolean tree_scan(GFile *file, FileTreeStats &stats, TreePlan *plan, guint32 root_device,
                   FileTreeOperation *operation, GError **error)
{
	if (!tree_progress(file, operation, error)) return FALSE;
	g_autoptr(GFileInfo) info = g_file_query_info(file, TREE_ATTRIBUTES, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
	                                          tree_cancellable(operation), error);
	if (!info || !tree_mount_check(file, info, root_device, error)) return FALSE;
	const auto entry = tree_entry(file, info);
	if (entry.type == G_FILE_TYPE_DIRECTORY)
		{
		g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(file,
		                            G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
		                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, tree_cancellable(operation), error);
		if (!enumerator) return FALSE;
		while (TRUE)
			{
			GFileInfo *child_info;
			GFile *child;
			if (!g_file_enumerator_iterate(enumerator, &child_info, &child, tree_cancellable(operation), error)) return FALSE;
			if (!child) break;
			if (g_file_info_get_file_type(child_info) == G_FILE_TYPE_DIRECTORY) stats.directories++;
			else stats.files++;
			if (!tree_scan(child, stats, plan, root_device, operation, error)) return FALSE;
			}
		// Detect changes to a directory while its contents were enumerated.
		g_autoptr(GFileInfo) after = g_file_query_info(file, TREE_ATTRIBUTES, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
		                                            tree_cancellable(operation), error);
		if (!after) return FALSE;
		if (!tree_entry_matches(entry, tree_entry(file, after)))
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Folder contents changed while being scanned. Please try again."));
			return FALSE;
			}
		}
	else stats.bytes += entry.size;
	if (plan) plan->push_back(entry);
	return TRUE;
}

gboolean tree_prepare(GFile *file, FileTreeStats &stats, TreePlan *plan, FileTreeOperation *operation, GError **error)
{
	if (operation) operation->phase = FileTreePhase::SCAN;
	g_autoptr(GFileInfo) info = g_file_query_info(file, G_FILE_ATTRIBUTE_UNIX_DEVICE,
	                                          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, tree_cancellable(operation), error);
	return info && tree_scan(file, stats, plan, g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE), operation, error);
}

gboolean tree_verify(const TreeEntry &entry, FileTreeOperation *operation, GError **error, bool identity_only = false, bool ignore_changed = false)
{
	g_autoptr(GFile) file = g_file_new_for_uri(entry.uri.c_str());
	g_autoptr(GFileInfo) info = g_file_query_info(file, TREE_ATTRIBUTES, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
	                                          tree_cancellable(operation), error);
	if (!info || !tree_mount_check(file, info, entry.device, error)) return FALSE;
	if (tree_entry_matches(entry, tree_entry(file, info), identity_only, ignore_changed)) return TRUE;
	g_autofree gchar *display = g_file_get_parse_name(file);
	g_set_error(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Source changed; it has been left in place:\n%s"), display);
	return FALSE;
}

gboolean tree_verify_destination(const TreeEntry &entry, FileTreeOperation *operation, GError **error, bool identity_only)
{
	g_autoptr(GFile) file = g_file_new_for_uri(entry.uri.c_str());
	g_autoptr(GFileInfo) info = g_file_query_info(file, TREE_ATTRIBUTES, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
	                                          tree_cancellable(operation), error);
	if (!info) return FALSE;
	// Destination parents may be mount roots; they are not traversed or removed.
	if (tree_entry_matches(entry, tree_entry(file, info), identity_only)) return TRUE;
	g_autofree gchar *display = g_file_get_parse_name(file);
	g_set_error(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("The destination changed during the merge:\n%s"), display);
	return FALSE;
}

gboolean tree_verify_ancestors(GFile *file, const std::unordered_map<std::string, const TreeEntry *> &directories,
                               FileTreeOperation *operation, GError **error, bool destination = false)
{
	g_autoptr(GFile) parent = g_file_get_parent(file);
	while (parent)
		{
		g_autofree gchar *uri = g_file_get_uri(parent);
		const auto found = directories.find(uri);
		if (found == directories.end()) break;
		if (destination ? !tree_verify_destination(*found->second, operation, error, true)
		                : !tree_verify(*found->second, operation, error, true)) return FALSE;
		auto *next = g_file_get_parent(parent);
		g_object_unref(g_steal_pointer(&parent));
		parent = next;
		}
	return TRUE;
}

std::unordered_map<std::string, const TreeEntry *> tree_directories(const TreePlan &plan)
{
	std::unordered_map<std::string, const TreeEntry *> directories;
	for (const auto &entry : plan)
		if (entry.type == G_FILE_TYPE_DIRECTORY) directories.emplace(entry.uri, &entry);
	return directories;
}

gboolean tree_remove_plan(const TreePlan &plan, FileTreeOperation *operation, GError **error, guint64 *removed = nullptr,
                          const std::unordered_set<std::string> *retained = nullptr)
{
	if (operation) operation->phase = FileTreePhase::REMOVE;
	// Validate the complete copy before deleting any source entries.
	const auto directories = tree_directories(plan);
	std::unordered_map<guint32, std::unordered_set<guint64>> removed_inodes;
	for (const auto &entry : plan)
		if (!tree_verify(entry, operation, error)) return FALSE;
	for (const auto &entry : plan)
		{
		if (retained && retained->count(entry.uri)) continue;
		g_autoptr(GFile) file = g_file_new_for_uri(entry.uri.c_str());
		if (!tree_progress(file, operation, error) ||
		    !tree_verify_ancestors(file, directories, operation, error) ||
		    !tree_verify(entry, operation, error, entry.type == G_FILE_TYPE_DIRECTORY,
		                 removed_inodes[entry.device].count(entry.inode) > 0)) return FALSE;
		if (!g_file_delete(file, tree_cancellable(operation), error)) return FALSE;
		if (removed) (*removed)++;
		// Unlinking one hard link changes ctime on its remaining links. Their identities,
		// sizes and modification times must still match the original snapshot.
		if (entry.type != G_FILE_TYPE_DIRECTORY) removed_inodes[entry.device].insert(entry.inode);
		}
	return TRUE;
}

struct TreeCopyProgress
{
	GFile *file;
	FileTreeOperation *operation;
};

void tree_copy_progress(goffset, goffset, gpointer data)
{
	auto *progress = static_cast<TreeCopyProgress *>(data);
	if (progress->operation && progress->operation->progress)
		progress->operation->progress(progress->file, progress->operation->data);
}

gboolean tree_copy_plan(GFile *source, GFile *dest, const TreePlan &plan, FileTreeOperation *operation, GError **error)
{
	if (operation) operation->phase = FileTreePhase::COPY;
	g_autofree gchar *source_path = g_file_get_path(source);
	g_autoptr(GFile) parent = g_file_get_parent(dest);
	g_autofree gchar *parent_path = parent ? g_file_get_path(parent) : nullptr;
	g_autofree gchar *real_source = source_path ? realpath(source_path, nullptr) : nullptr;
	g_autofree gchar *real_parent = parent_path ? realpath(parent_path, nullptr) : nullptr;
	if (plan.back().type == G_FILE_TYPE_DIRECTORY && real_source && real_parent)
		{
		g_autoptr(GFile) resolved_source = g_file_new_for_path(real_source);
		g_autoptr(GFile) resolved_parent = g_file_new_for_path(real_parent);
		if (g_file_equal(resolved_parent, resolved_source) || g_file_has_prefix(resolved_parent, resolved_source))
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Cannot copy a folder into itself"));
			return FALSE;
			}
		}
	bool created = false;
	const auto directories = tree_directories(plan);
	for (auto it = plan.rbegin(); it != plan.rend(); ++it)
		{
		g_autoptr(GFile) file = g_file_new_for_uri(it->uri.c_str());
		g_autofree gchar *relative = g_file_get_relative_path(source, file);
		g_autoptr(GFile) destination = relative ? g_file_resolve_relative_path(dest, relative) : G_FILE(g_object_ref(dest));
		if (!tree_progress(file, operation, error) || !tree_verify_ancestors(file, directories, operation, error) ||
		    !tree_verify(*it, operation, error)) goto fail;
		if (it->type == G_FILE_TYPE_DIRECTORY)
			{
			if (!g_file_make_directory(destination, tree_cancellable(operation), error)) goto fail;
			}
		else
			{
			TreeCopyProgress progress{file, operation};
			if (!g_file_copy(file, destination, G_FILE_COPY_NOFOLLOW_SYMLINKS, tree_cancellable(operation), tree_copy_progress, &progress, error)) goto fail;
			}
		if (g_file_equal(file, source)) created = true;
		if (!tree_verify(*it, operation, error)) goto fail;
		}
	for (const auto &entry : plan)
		{
		if (entry.type != G_FILE_TYPE_DIRECTORY) continue;
		g_autoptr(GFile) file = g_file_new_for_uri(entry.uri.c_str());
		g_autofree gchar *relative = g_file_get_relative_path(source, file);
		g_autoptr(GFile) destination = relative ? g_file_resolve_relative_path(dest, relative) : G_FILE(g_object_ref(dest));
		g_autoptr(GFileInfo) attributes = g_file_query_info(file,
		                     G_FILE_ATTRIBUTE_UNIX_MODE "," G_FILE_ATTRIBUTE_TIME_MODIFIED ","
		                     G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC "," G_FILE_ATTRIBUTE_TIME_ACCESS ","
		                     G_FILE_ATTRIBUTE_TIME_ACCESS_USEC ",xattr::*",
		                     G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, tree_cancellable(operation), error);
		if (!attributes || !g_file_set_attributes_from_info(destination, attributes, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
		                                                  tree_cancellable(operation), error)) goto fail;
		}
	for (const auto &entry : plan)
		if (!tree_verify(entry, operation, error)) goto fail;
	return TRUE;

fail:
	{
	// Cancellation during copying leaves the source intact. Remove only our destination.
	g_autofree gchar *source_display = g_file_get_parse_name(source);
	g_autofree gchar *dest_display = g_file_get_parse_name(dest);
	g_autoptr(GError) cleanup_error = nullptr;
	if (created && !rmdir_recursive(dest, nullptr, &cleanup_error))
		{
		g_prefix_error(error, _("Copying did not complete. Source contents were not removed:\n%s\n\nAn incomplete copy remains at:\n%s\n\nCould not remove the incomplete copy: %s\n\n"),
		               source_display, dest_display, cleanup_error ? cleanup_error->message : _("Unknown error"));
		}
	else
		{
		g_prefix_error(error, _("Copying did not complete. Source contents were not removed:\n%s\n\nDestination: %s\n%s\n\n"),
		               source_display, dest_display, created ? _("The incomplete copy was removed.") : _("No completed copy was created by this operation."));
		}
	return FALSE;
	}
}

} // namespace

gboolean file_tree_stats(GFile *file, FileTreeStats &stats, GError **error, FileTreeOperation *operation)
{
	return tree_prepare(file, stats, nullptr, operation, error);
}

gboolean rmdir_recursive(GFile *file, GCancellable *cancellable, GError **error, FileTreeOperation *operation)
{
	FileTreeOperation local = operation ? *operation : FileTreeOperation{};
	auto *effective = operation ? operation : &local;
	if (cancellable) effective->cancellable = cancellable;
	FileTreeStats stats;
	TreePlan plan;
	if (!tree_prepare(file, stats, &plan, effective, error)) return FALSE;
	guint64 removed = 0;
	if (tree_remove_plan(plan, effective, error, &removed)) return TRUE;
	g_autofree gchar *path = g_file_get_parse_name(file);
	g_prefix_error(error, _("Deletion did not finish. Entries permanently deleted: %" PRIu64 "\nAny remaining contents are at:\n%s\n\n"), static_cast<std::uint64_t>(removed), path);
	return FALSE;
}

gboolean file_tree_copy(GFile *source, GFile *dest, GError **error, FileTreeOperation *operation)
{
	FileTreeStats stats;
	TreePlan plan;
	return tree_prepare(source, stats, &plan, operation, error) && tree_copy_plan(source, dest, plan, operation, error);
}

gboolean file_tree_move(GFile *source, GFile *dest, GError **error, FileTreeOperation *operation)
{
	FileTreeStats stats;
	TreePlan plan;
	if (!tree_prepare(source, stats, &plan, operation, error) || !tree_progress(source, operation, error) ||
	    !tree_verify(plan.back(), operation, error)) return FALSE;
	g_autoptr(GError) move_error = nullptr;
	if (g_file_move(source, dest, static_cast<GFileCopyFlags>(G_FILE_COPY_NOFOLLOW_SYMLINKS | G_FILE_COPY_NO_FALLBACK_FOR_MOVE),
	                tree_cancellable(operation), nullptr, nullptr, &move_error)) return TRUE;
	if (!g_error_matches(move_error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
		{
		g_propagate_error(error, g_steal_pointer(&move_error));
		return FALSE;
		}
	if (!tree_copy_plan(source, dest, plan, operation, error)) return FALSE;
	guint64 removed = 0;
	if (tree_remove_plan(plan, operation, error, &removed)) return TRUE;
	g_autofree gchar *source_display = g_file_get_parse_name(source);
	g_autofree gchar *dest_display = g_file_get_parse_name(dest);
	g_prefix_error(error, _("Copying completed, but source removal did not finish.\nThe completed copy remains at:\n%s\n\nSource entries removed: %" PRIu64 "\nAny remaining source contents are at:\n%s\n\n"), dest_display, static_cast<std::uint64_t>(removed), source_display);
	return FALSE;
}

gboolean file_tree_merge(GFile *source, GFile *dest, gboolean move, gboolean &source_removed,
                         GError **error, FileTreeOperation *operation)
{
	source_removed = FALSE;
	if (operation) operation->destination.clear();
	FileTreeStats stats;
	TreePlan plan;
	if (!tree_prepare(source, stats, &plan, operation, error)) return FALSE;
	g_autofree gchar *source_path = g_file_get_path(source);
	g_autoptr(GFile) parent = g_file_get_parent(dest);
	g_autofree gchar *parent_path = parent ? g_file_get_path(parent) : nullptr;
	g_autofree gchar *real_source = source_path ? realpath(source_path, nullptr) : nullptr;
	g_autofree gchar *real_parent = parent_path ? realpath(parent_path, nullptr) : nullptr;
	if (!real_source || !real_parent)
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, _("Source or destination folder does not exist."));
		return FALSE;
		}
	g_autoptr(GFile) resolved_source = g_file_new_for_path(real_source);
	g_autoptr(GFile) resolved_parent = g_file_new_for_path(real_parent);
	g_autofree gchar *basename = g_file_get_basename(dest);
	g_autoptr(GFile) resolved_dest = g_file_get_child(resolved_parent, basename);
	if (g_file_equal(resolved_dest, resolved_source) || g_file_has_prefix(resolved_dest, resolved_source) ||
	    g_file_has_prefix(resolved_source, resolved_dest))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Cannot merge a folder with itself, its parent folders, or its subfolders."));
		return FALSE;
		}

	const auto source_directories = tree_directories(plan);
	TreePlan destination_entries;
	std::unordered_map<std::string, const TreeEntry *> destination_directories;
	std::unordered_map<std::string, std::string> destinations;
	std::unordered_set<std::string> retained;
	std::unordered_set<std::string> created_directories;
	FileTreeConflict repeated_choice;
	bool merge_all_folders = false;
	// Reserve before taking pointers to directory entries.
	destination_entries.reserve(plan.size() + 1);
	g_autoptr(GFileInfo) parent_info = g_file_query_info(resolved_parent, TREE_ATTRIBUTES,
	                                  G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, tree_cancellable(operation), error);
	if (!parent_info) return FALSE;
	destination_entries.push_back(tree_entry(resolved_parent, parent_info));
	destination_directories.emplace(destination_entries.back().uri, &destination_entries.back());
	const auto retain_source = [&retained](GFile *file)
		{
		g_autoptr(GFile) current = G_FILE(g_object_ref(file));
		while (current)
			{
			g_autofree gchar *uri = g_file_get_uri(current);
			retained.emplace(uri);
			auto *next = g_file_get_parent(current);
			g_object_unref(g_steal_pointer(&current));
			current = next;
			}
		};
	if (operation) operation->phase = FileTreePhase::COPY;
	for (auto it = plan.rbegin(); it != plan.rend(); ++it)
		{
		g_autoptr(GFile) file = g_file_new_for_uri(it->uri.c_str());
		g_autoptr(GFile) destination = nullptr;
		if (g_file_equal(file, source)) destination = G_FILE(g_object_ref(resolved_dest));
		else
			{
			g_autoptr(GFile) source_parent = g_file_get_parent(file);
			g_autofree gchar *parent_uri = g_file_get_uri(source_parent);
			const auto found = destinations.find(parent_uri);
			if (found == destinations.end())
				{
				retain_source(file);
				continue;
				}
			g_autoptr(GFile) target_parent = g_file_new_for_uri(found->second.c_str());
			g_autofree gchar *name = g_file_get_basename(file);
			destination = g_file_get_child(target_parent, name);
			}
		if (!tree_progress(file, operation, error) || !tree_verify_ancestors(file, source_directories, operation, error) ||
		    !tree_verify(*it, operation, error)) goto fail;
		bool renamed = false;
		bool skip = false;
		bool merge_directory = false;
		bool duplicate_current = false;
		g_autofree gchar *original_name = g_file_get_basename(destination);
		guint rename_index = 0;
		while (TRUE)
			{
			if (!tree_verify_ancestors(destination, destination_directories, operation, error, true)) goto fail;
			g_autoptr(GError) query_error = nullptr;
			g_autoptr(GFileInfo) existing = g_file_query_info(destination, TREE_ATTRIBUTES,
			                               G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, tree_cancellable(operation), &query_error);
			if (!existing)
				{
				if (g_error_matches(query_error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) break;
				g_propagate_error(error, g_steal_pointer(&query_error));
				goto fail;
				}
			const bool folders = it->type == G_FILE_TYPE_DIRECTORY && g_file_info_get_file_type(existing) == G_FILE_TYPE_DIRECTORY;
			if (!renamed && folders && (!operation || !operation->confirm_merge || merge_all_folders) && !repeated_choice.apply_to_all)
				{
				merge_directory = true;
				break;
				}
			const auto choice = duplicate_current ? FileTreeConflict{FileTreeConflictAction::KEEP_BOTH, {}} :
			                    repeated_choice.apply_to_all ? repeated_choice :
			                    (operation && operation->conflict ? operation->conflict(file, destination) : FileTreeConflict{});
			if (choice.action == FileTreeConflictAction::MERGE && folders)
				{
				merge_directory = true;
				if (choice.apply_to_all) merge_all_folders = true;
				break;
				}
			if (choice.apply_to_all && (choice.action == FileTreeConflictAction::SKIP || choice.action == FileTreeConflictAction::KEEP_BOTH)) repeated_choice = choice;
			if (choice.action == FileTreeConflictAction::CANCEL)
				{
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, _("Folder merge canceled."));
				goto fail;
				}
			if (choice.action == FileTreeConflictAction::SKIP)
				{
				skip = true;
				break;
				}
			if (choice.action == FileTreeConflictAction::KEEP_BOTH)
				{
				duplicate_current = true;
				// Keep each item's own name and extension when automatically renaming.
				const gchar *extension = it->type == G_FILE_TYPE_DIRECTORY ? nullptr : strrchr(original_name, '.');
				if (extension == original_name) extension = nullptr;
				g_autofree gchar *stem = extension ? g_strndup(original_name, extension - original_name) : g_strdup(original_name);
				++rename_index;
				g_autofree gchar *name = rename_index == 1 ? g_strdup_printf(_("%s (Copy)%s"), stem, extension ? extension : "")
				                                         : g_strdup_printf(_("%s (Copy %u)%s"), stem, rename_index, extension ? extension : "");
				g_autoptr(GFile) target_parent = g_file_get_parent(destination);
				g_object_unref(g_steal_pointer(&destination));
				destination = g_file_get_child(target_parent, name);
				renamed = true;
				continue;
				}
			if (choice.name.empty() || choice.name == "." || choice.name == ".." || choice.name.find('/') != std::string::npos)
				{
				g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, _("Enter a file name without a folder path."));
				goto fail;
				}
			g_autoptr(GFile) target_parent = g_file_get_parent(destination);
			g_autofree gchar *name_fs = path_from_utf8(choice.name.c_str());
			g_object_unref(g_steal_pointer(&destination));
			destination = g_file_get_child(target_parent, name_fs);
			renamed = true;
			}
		if (skip)
			{
			retain_source(file);
			continue;
			}
		if (operation && g_file_equal(file, source))
			{
			g_autofree gchar *path = g_file_get_path(destination);
			g_autofree gchar *utf8 = path_to_utf8(path);
			operation->destination = utf8;
			}
		// Revalidate after the conflict dialog, which can remain open indefinitely.
		if (!tree_progress(file, operation, error) || !tree_verify_ancestors(file, source_directories, operation, error) ||
		    !tree_verify(*it, operation, error) || !tree_verify_ancestors(destination, destination_directories, operation, error, true)) goto fail;
		if (it->type == G_FILE_TYPE_DIRECTORY)
			{
			if (!merge_directory && !g_file_make_directory(destination, tree_cancellable(operation), error)) goto fail;
			if (!merge_directory) created_directories.emplace(it->uri);
			}
		else
			{
			TreeCopyProgress progress{file, operation};
			if (!g_file_copy(file, destination, G_FILE_COPY_NOFOLLOW_SYMLINKS, tree_cancellable(operation), tree_copy_progress, &progress, error)) goto fail;
			}
		g_autoptr(GFileInfo) copied = g_file_query_info(destination, TREE_ATTRIBUTES,
		                            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, tree_cancellable(operation), error);
		if (!copied) goto fail;
		if (g_file_info_get_file_type(copied) != it->type)
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("The destination changed during the merge."));
			goto fail;
			}
		destination_entries.push_back(tree_entry(destination, copied));
		if (it->type == G_FILE_TYPE_DIRECTORY)
			{
			destinations.emplace(it->uri, destination_entries.back().uri);
			destination_directories.emplace(destination_entries.back().uri, &destination_entries.back());
			}
		}
	// Preserve attributes on new folders, leaving existing destination folders alone.
	for (const auto &entry : plan)
		{
		if (!created_directories.count(entry.uri)) continue;
		g_autoptr(GFile) file = g_file_new_for_uri(entry.uri.c_str());
		g_autoptr(GFile) destination = g_file_new_for_uri(destinations.at(entry.uri).c_str());
		if (!tree_verify_ancestors(destination, destination_directories, operation, error, true) ||
		    !tree_verify_destination(*destination_directories.at(destinations.at(entry.uri)), operation, error, true) ||
		    !tree_verify(entry, operation, error)) goto fail;
		g_autoptr(GFileInfo) attributes = g_file_query_info(file,
		                     G_FILE_ATTRIBUTE_UNIX_MODE "," G_FILE_ATTRIBUTE_TIME_MODIFIED ","
		                     G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC "," G_FILE_ATTRIBUTE_TIME_ACCESS ","
		                     G_FILE_ATTRIBUTE_TIME_ACCESS_USEC ",xattr::*",
		                     G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, tree_cancellable(operation), error);
		if (!attributes || !g_file_set_attributes_from_info(destination, attributes, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
		                                                  tree_cancellable(operation), error)) goto fail;
		}
	for (const auto &entry : plan)
		if (!tree_verify(entry, operation, error)) goto fail;
	if (!move) return TRUE;
	for (const auto &entry : destination_entries)
		if (!tree_verify_destination(entry, operation, error, entry.type == G_FILE_TYPE_DIRECTORY)) goto fail;
	if (!tree_remove_plan(plan, operation, error, nullptr, &retained)) goto fail;
	source_removed = retained.count(plan.back().uri) == 0;
	return TRUE;

fail:
	g_autofree gchar *source_display = g_file_get_parse_name(source);
	g_autofree gchar *dest_display = g_file_get_parse_name(dest);
	g_prefix_error(error, _("The merge did not finish. Completed copies remain at:\n%s\n\nAny remaining source contents are at:\n%s\n\n"), dest_display, source_display);
	return FALSE;
}

/**
 * @brief Read owned encoded data so external truncation cannot cause SIGBUS.
 * @param path Source path in filesystem encoding.
 * @param size_out Bytes returned, or zero on failure.
 * @param error Optional read, allocation, cancellation, or change-detection error.
 * @param maximum Maximum number of bytes to read (a prefix for video backends).
 * @param cancelled Optional cancellation check before each read.
 * @return Data freed with g_free(), or nullptr on failure.
 *
 * Size and timestamp checks detect changes during reading on a best-effort
 * basis; they do not provide an atomic filesystem snapshot.
 */
guchar *read_file_snapshot(const gchar *path, gsize &size_out, GError **error, gsize maximum,
                           const std::function<bool()> &cancelled)
{
	size_out = 0;
	g_autoptr(GFile) file = g_file_new_for_path(path);
	g_autoptr(GFileInputStream) stream = g_file_read(file, nullptr, error);
	if (!stream) return nullptr;

	constexpr const gchar *attributes = G_FILE_ATTRIBUTE_STANDARD_TYPE ","
	    G_FILE_ATTRIBUTE_STANDARD_SIZE "," G_FILE_ATTRIBUTE_TIME_MODIFIED ","
	    G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC "," G_FILE_ATTRIBUTE_TIME_CHANGED ","
	    G_FILE_ATTRIBUTE_TIME_CHANGED_USEC;
	g_autoptr(GFileInfo) before = g_file_input_stream_query_info(stream, attributes, nullptr, error);
	if (!before) return nullptr;
	const goffset size = g_file_info_get_size(before);
	if (g_file_info_get_file_type(before) != G_FILE_TYPE_REGULAR || size <= 0)
		{
		g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, _("Image source is not a nonempty regular file"));
		return nullptr;
		}

	const guint64 length = std::min<guint64>(size, maximum);
	if (length > G_MAXSSIZE)
		{
		g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY, _("Image source is too large to read into memory"));
		return nullptr;
		}
	g_autofree auto *buffer = static_cast<guchar *>(g_try_malloc(length));
	if (!buffer)
		{
		g_set_error_literal(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_INSUFFICIENT_MEMORY, _("Not enough memory to read the image source"));
		return nullptr;
		}
	for (gsize offset = 0; offset < length;)
		{
		if (cancelled && cancelled())
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, _("Image source read was cancelled"));
			return nullptr;
			}
		const gsize count = std::min<gsize>(length - offset, 1024 * 1024);
		const gssize bytes = g_input_stream_read(G_INPUT_STREAM(stream), buffer + offset, count, nullptr, error);
		if (bytes < 0) return nullptr;
		if (bytes == 0)
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Image source changed while being read"));
			return nullptr;
			}
		offset += bytes;
		}

	g_autoptr(GFileInfo) after = g_file_input_stream_query_info(stream, attributes, nullptr, error);
	if (!after) return nullptr;
	if (g_file_info_get_size(after) != size ||
	    g_file_info_get_attribute_uint64(before, G_FILE_ATTRIBUTE_TIME_MODIFIED) != g_file_info_get_attribute_uint64(after, G_FILE_ATTRIBUTE_TIME_MODIFIED) ||
	    g_file_info_get_attribute_uint32(before, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC) != g_file_info_get_attribute_uint32(after, G_FILE_ATTRIBUTE_TIME_MODIFIED_USEC) ||
	    g_file_info_get_attribute_uint64(before, G_FILE_ATTRIBUTE_TIME_CHANGED) != g_file_info_get_attribute_uint64(after, G_FILE_ATTRIBUTE_TIME_CHANGED) ||
	    g_file_info_get_attribute_uint32(before, G_FILE_ATTRIBUTE_TIME_CHANGED_USEC) != g_file_info_get_attribute_uint32(after, G_FILE_ATTRIBUTE_TIME_CHANGED_USEC))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Image source changed while being read"));
		return nullptr;
		}
	size_out = length;
	return g_steal_pointer(&buffer);
}


/**
 * @brief Get list of file extensions supported by gdk_pixbuf_loader
 * @returns List of gchar
 *
 * Returned list must be freed with data by caller
 */
GList *pixbuf_gdk_known_extensions()
{
	GList *extensions_list = nullptr;

	g_autoptr(GSList) formats_list = gdk_pixbuf_get_formats();
	for (GSList *work = formats_list; work; work = work->next)
		{
		auto *fm = static_cast<GdkPixbufFormat *>(work->data);
		g_auto(GStrv) extensions = gdk_pixbuf_format_get_extensions(fm);
		const guint extensions_count = g_strv_length(extensions);

		for (guint i = 0; i < extensions_count; i++)
			{
			extensions_list = g_list_prepend(extensions_list, g_strdup(extensions[i]));
			}
		}

	return g_list_sort(extensions_list, reinterpret_cast<GCompareFunc>(g_strcmp0));
}

/**
 * @brief Save file in a safe manner
 * @param file_name
 * @param contents
 * @param length Length of contents or -1 if null-terminated string
 * @returns
 *
 * The operation is atomic in the sense that it is first written to a
 * temporary file which is then renamed to the final name.
 * After a failure, either the old version of the file or the
 * new version of the file will be available, but not a mixture.
 *
 * If the file already exists, mode and group are preserved.
 */
gboolean secure_save(const gchar *file_name, const gchar *contents, gsize length)
{
	constexpr mode_t mask = S_IXUSR | S_IRWXG | S_IRWXO;
	const mode_t saved_mask = umask(mask);

	guint permissions = 0;
#ifndef _WIN32
	guint32 gid = 0;
	guint32 uid = 0;
#endif
	struct stat st;
	if (stat(file_name, &st) == 0)
		{
		permissions = st.st_mode & 0777;
#ifndef _WIN32
		gid = st.st_gid;
		uid = st.st_uid;
#endif
		}
	else
		{
		permissions = 0600;
#ifndef _WIN32
		gid = getgid();
		uid = getuid();
#endif
		}

	constexpr auto flags = static_cast<GFileSetContentsFlags>(G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE);
	g_autoptr(GError) error = nullptr;
	gboolean success = g_file_set_contents_full(file_name, contents, length, flags, 0600, &error);
	if (!success)
		{
		g_autoptr(GNotification) notification = g_notification_new("Geeqie"); // NOTRANSLATE: Application name.
		g_notification_set_priority(notification, G_NOTIFICATION_PRIORITY_URGENT);
		g_notification_set_default_action(notification, "app.null");
		g_notification_set_title(notification, _("File was not saved"));

		if (error)
			{
			g_notification_set_body(notification, error->message);
			log_printf("Error: Failed to save file: %s\n%s", file_name, error->message); // NOTRANSLATE: Diagnostic message.
			}
		else
			{
			g_notification_set_body(notification, file_name);
			log_printf("Error: Failed to save file: %s", file_name); // NOTRANSLATE: Diagnostic message.
			}

		GApplication *app = g_application_get_default();
		g_application_send_notification(G_APPLICATION(app), "save-file-notification", notification);
		}
	else
		{
#ifndef _WIN32
		if (chown(file_name, uid, gid) == -1)
			{
			log_printf("secure_save: chown failed");
			}
#endif

		if (chmod(file_name, permissions) == -1)
			{
			log_printf("secure_save: chmod failed");
			}
		}

	umask(saved_mask);

	return success;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
