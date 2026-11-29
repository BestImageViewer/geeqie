/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "bash-completion.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <gio/gio.h>
#include <glib.h>

#include "intl.h"

namespace
{
constexpr const char option[] = "--bash-completion"; // NOTRANSLATE: Command-line option.
constexpr const char named_option[] = "--bash-completion="; // NOTRANSLATE: Command-line option.
constexpr const char registration_marker[] = "# Register completion for installed commands."; // NOTRANSLATE: Completion template marker.

gchar *completion_script(const gchar *command, GError **error)
{
	g_autoptr(GBytes) bytes = g_resources_lookup_data("/org/geeqie/geeqie/data/bash-completion", G_RESOURCE_LOOKUP_FLAGS_NONE, error);
	if (!bytes) return nullptr;
	gsize size;
	const auto *data = static_cast<const gchar *>(g_bytes_get_data(bytes, &size));
	if (!command) return g_strndup(data, size);
	if (!*command || !g_utf8_validate(command, -1, nullptr))
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("The completion command name must be nonempty UTF-8 text"));
		return nullptr;
		}
	for (const gchar *p = command; *p; p = g_utf8_next_char(p))
		{
		if (g_unichar_iscntrl(g_utf8_get_char(p)))
			{
			g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("The completion command name must not contain control characters"));
			return nullptr;
			}
		}
	const gchar *marker = g_strstr_len(data, size, registration_marker);
	if (!marker)
		{
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("The embedded completion script has no registration marker"));
		return nullptr;
		}
	g_autofree gchar *body = g_strndup(data, marker - data);
	g_autofree gchar *digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, command, -1);
	const std::string function = std::string("_geeqie_") + digest;
	g_auto(GStrv) pieces = g_strsplit(body, "_geeqie", -1);
	g_autofree gchar *renamed = g_strjoinv(function.c_str(), pieces);
	g_autofree gchar *quoted = g_shell_quote(command);
	return g_strconcat(renamed, "complete -F ", function.c_str(), " -- ", quoted, "\n", nullptr);
}
} // namespace

std::optional<int> bash_completion_handle_command_line(int argc, char *argv[])
{
	bool requested = false;
	for (int i = 1; i < argc; ++i)
		{
		if (strcmp(argv[i], "--") == 0) break;
		if (strcmp(argv[i], option) == 0 || g_str_has_prefix(argv[i], named_option)) requested = true;
		}
	if (!requested) return std::nullopt;
	if (argc != 2)
		{
		fprintf(stderr, "%s\n", _("Use --bash-completion[=COMMAND] as the only Geeqie option"));
		return EXIT_FAILURE;
		}
	const gchar *command = g_str_has_prefix(argv[1], named_option) ? argv[1] + strlen(named_option) : nullptr;
	g_autoptr(GError) error = nullptr;
	g_autofree gchar *script = completion_script(command, &error);
	if (!script)
		{
		fprintf(stderr, _("Unable to export Bash completion: %s\n"), error->message);
		return EXIT_FAILURE;
		}
	const gsize size = strlen(script);
	if (fwrite(script, 1, size, stdout) != size || fflush(stdout) == EOF)
		{
		fprintf(stderr, _("Unable to write Bash completion: %s\n"), g_strerror(errno));
		return EXIT_FAILURE;
		}
	return EXIT_SUCCESS;
}
