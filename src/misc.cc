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

#include "misc.h"

#include <sys/stat.h>
#include <unistd.h>

#include <config.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <gio/gio.h>
#include <glib-object.h>
#ifndef _WIN32
#include <pwd.h>
#endif

#include "main-defines.h"
#include "main.h"
#include "options.h"
#include "ui-fileops.h"

namespace
{

/**
 * @def STYLE_SHIFT_STANDARD
 * The standard shift percent for alternating list row colors
 */
constexpr gshort STYLE_SHIFT_STANDARD = 10;

} // namespace

gdouble get_zoom_increment()
{
	return ((options->image.zoom_increment != 0) ? static_cast<gdouble>(options->image.zoom_increment) / 100.0 : 1.0);
}

gchar *utf8_validate_or_convert(const gchar *text)
{
	gint len;

	if (!text) return nullptr;

	len = strlen(text);
	if (!g_utf8_validate(text, len, nullptr))
		return g_convert(text, len, "UTF-8", "ISO-8859-1", nullptr, nullptr, nullptr);

	return g_strdup(text);
}

gint utf8_compare(const gchar *s1, const gchar *s2, gboolean case_sensitive)
{
	gchar *s1_t;
	gchar *s2_t;
	gint ret;

	g_assert(g_utf8_validate(s1, -1, nullptr));
	g_assert(g_utf8_validate(s2, -1, nullptr));

	if (!case_sensitive)
		{
		s1_t = g_utf8_casefold(s1, -1);
		s2_t = g_utf8_casefold(s2, -1);
		}
	else
		{
		s1_t = const_cast<gchar *>(s1);
		s2_t = const_cast<gchar *>(s2);
		}

	g_autofree gchar *s1_key = g_utf8_collate_key(s1_t, -1);
	g_autofree gchar *s2_key = g_utf8_collate_key(s2_t, -1);

	ret = strcmp(s1_key, s2_key);

	if (!case_sensitive)
		{
		g_free(s1_t);
		g_free(s2_t);
		}

	return ret;
}

/* Borrowed from gtkfilesystemunix.c */
gchar *expand_tilde(const gchar *filename)
{
#ifndef G_OS_UNIX
	return g_strdup(filename);
#else
	const gchar *notilde;
	const gchar *slash;
	const gchar *home;

	if (filename[0] != '~')
		return g_strdup(filename);

	notilde = filename + 1;
	slash = strchr(notilde, G_DIR_SEPARATOR);
	if (slash == notilde || !*notilde)
		{
		home = g_get_home_dir();
		if (!home)
			return g_strdup(filename);
		}
	else
		{
		struct passwd *passwd;

		g_autofree gchar *username = nullptr;
		if (slash)
			username = g_strndup(notilde, slash - notilde);
		else
			username = g_strdup(notilde);

		passwd = getpwnam(username);

		if (!passwd)
			return g_strdup(filename);

		home = passwd->pw_dir;
		}

	if (slash)
		return g_build_filename(home, G_DIR_SEPARATOR_S, slash + 1, NULL);

	return g_build_filename(home, G_DIR_SEPARATOR_S, NULL);
#endif
}

/* Search for latitude/longitude parameters in a string
 */

#define GEOCODE_NAME "geocode-parameters.awk"

static gchar *decode_geo_script_contents(const gchar *script, const gchar *input_text)
{
	g_autoptr(GError) error = nullptr;
	g_autoptr(GSubprocess) process = g_subprocess_new(static_cast<GSubprocessFlags>(G_SUBPROCESS_FLAGS_STDIN_PIPE |
	                                                                             G_SUBPROCESS_FLAGS_STDOUT_PIPE |
	                                                                             G_SUBPROCESS_FLAGS_STDERR_PIPE),
	                                               &error, "awk", "-W", "posix", script, nullptr);
	if (!process) return g_strdup_printf("Error: %s", error->message); // NOTRANSLATE: Geographic decoder status token or diagnostic.

	g_autofree gchar *input = g_strconcat(input_text, "\n", nullptr);
	gchar *output = nullptr;
	if (!g_subprocess_communicate_utf8(process, input, nullptr, &output, nullptr, &error))
		{
		g_free(output);
		return g_strdup_printf("Error: %s", error->message); // NOTRANSLATE: Geographic decoder status token or diagnostic.
		}
	if (!g_subprocess_get_successful(process) || !output || !*g_strstrip(output))
		{
		g_free(output);
		return g_strdup("Error: Unable to decode geographic coordinates"); // NOTRANSLATE: Geographic decoder status token or diagnostic.
		}
	return output;
}

static gchar *decode_geo_script(const gchar *path_dir, const gchar *input_text)
{
	if (!path_dir) return nullptr;
	g_autofree gchar *path = g_build_filename(path_dir, GEOCODE_NAME, nullptr);
	g_autofree gchar *script = nullptr;
	if (!g_file_get_contents(path, &script, nullptr, nullptr)) return nullptr;
	return decode_geo_script_contents(script, input_text);
}

gchar *decode_geo_parameters(const gchar *input_text)
{
	if (!input_text || !*input_text) return g_strdup("Error: Empty geographic coordinates"); // NOTRANSLATE: Geographic decoder status token or diagnostic.

	gchar *message = decode_geo_script(gq_bindir, input_text);
	if (message && !strstr(message, "Error")) return message; // NOTRANSLATE: Geographic decoder status token or diagnostic.
	g_free(message);

	g_autofree gchar *dir = g_build_filename(get_rc_dir(), "applications", nullptr);
	message = decode_geo_script(dir, input_text);
	if (message && !strstr(message, "Error")) return message; // NOTRANSLATE: Geographic decoder status token or diagnostic.
	g_free(message);

	// Keep the decoder available when running from the build tree.
	g_autoptr(GBytes) bytes = g_resources_lookup_data(GQ_RESOURCE_PATH_DATA "/geocode-parameters.awk",
	                                               G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
	if (!bytes) return g_strdup("Error: Geographic coordinate decoder is unavailable"); // NOTRANSLATE: Geographic decoder status token or diagnostic.
	g_autofree gchar *script = g_strndup(static_cast<const gchar *>(g_bytes_get_data(bytes, nullptr)), g_bytes_get_size(bytes));
	return decode_geo_script_contents(script, input_text);
}

/* Run a command like system() but may output debug messages. */
int runcmd(const gchar *cmd)
{
#if 1
	return system(cmd);
	return 0;
#else
	/* For debugging purposes */
	int retval = -1;
	FILE *in;

	DEBUG_LOG(DebugCategory::EXTERNAL, 2, "Running command: %s", cmd); // NOTRANSLATE: Diagnostic message.

	in = popen(cmd, "r");
	if (in)
		{
		int status;
		const gchar *msg;
		gchar buf[2048];

		while (fgets(buf, sizeof(buf), in) != NULL )
			{
			DEBUG_LOG(DebugCategory::EXTERNAL, 3, "Output: %s", buf); // NOTRANSLATE: Diagnostic message.
			}

		status = pclose(in);

		if (WIFEXITED(status))
			{
			msg = "Command terminated with exit code"; // NOTRANSLATE: Diagnostic message.
			retval = WEXITSTATUS(status);
			}
		else if (WIFSIGNALED(status))
			{
			msg = "Command was killed by signal"; // NOTRANSLATE: Diagnostic message.
			retval = WTERMSIG(status);
			}
		else
			{
			msg = "pclose() returned";
			retval = status;
			}

		DEBUG_LOG(DebugCategory::EXTERNAL, retval == 0 ? 2 : 1, "%s : %d\n", msg, retval); // NOTRANSLATE: Diagnostic message.
	}

	return retval;
#endif
}

gchar *convert_rating_to_stars(gint rating)
{
	GString *str = g_string_new(nullptr);

	if (rating == -1)
		{
		str = g_string_append_unichar(str, options->star_rating.rejected);
		return g_string_free(str, FALSE);
		}

	if (rating > 0 && rating < 6)
		{
		for (; rating > 0; --rating)
			{
			str = g_string_append_unichar(str, options->star_rating.star);
			}
		return g_string_free(str, FALSE);
		}

	return g_strdup("");
}

gchar *get_symbolic_link(const gchar *path_utf8)
{
	gchar *ret = g_strdup("");

	g_autofree gchar *sl = path_from_utf8(path_utf8);

#ifdef _WIN32
	g_free(ret);
	ret = g_file_read_link(sl, nullptr);
	if (!ret) ret = g_strdup("");
#else
	struct stat st;
	if (lstat(sl, &st) == 0 && S_ISLNK(st.st_mode))
		{
		g_autofree auto *buf = static_cast<gchar *>(g_malloc(st.st_size + 1));

		const gint l = readlink(sl, buf, st.st_size);
		if (l == st.st_size)
			{
			buf[l] = '\0';

			std::swap(ret, buf);
			}
		}
#endif

	return ret;
}

gint get_cpu_cores()
{
	return g_get_num_processors();
}

/**
 * @brief Shifts a GdkRGBA values lighter or darker \n
 * val is percent from 1 to 100, or -1 for default (usually 10%) \n
 * direction is -1 darker, 0 auto, 1 lighter
 */
void shift_color(GdkRGBA &src, gshort val, gint direction)
{
	if (val == -1)
		{
		val = STYLE_SHIFT_STANDARD;
		}
	else
		{
		val = std::clamp<gshort>(val, 1, 100);
		}

	const gdouble cs = 1.0 / 100 * val;

	/* up or down ? */
	if (direction < 0 || (direction == 0 && (src.red + src.green + src.blue) / 3 > 0.5))
		{
		src.red = std::max(0.0, src.red - cs);
		src.green = std::max(0.0, src.green - cs);
		src.blue = std::max(0.0, src.blue - cs);
		}
	else
		{
		src.red = std::min(1.0, src.red + cs);
		src.green = std::min(1.0, src.green + cs);
		src.blue = std::min(1.0, src.blue + cs);
		}
}

void entry_set_text(GtkEntry *entry, const gchar *text)
{
	GtkEntryBuffer *buffer;

	buffer = gtk_entry_get_buffer(entry);
	gtk_entry_buffer_set_text(buffer, text, static_cast<gint>(g_utf8_strlen(text, -1)));
}

GtkWidget *widget_get_toplevel(GtkWidget *widget)
{
	auto *root = widget ? gtk_widget_get_root(widget) : nullptr;

	if (GTK_IS_WINDOW(root))
		{
		return GTK_WIDGET(root);
		}
	
				return nullptr;
	
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
