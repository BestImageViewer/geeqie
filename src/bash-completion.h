/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef GQ_BASH_COMPLETION_H
#define GQ_BASH_COMPLETION_H

#include <optional>

/** @brief Handle completion export before GUI startup.
 * @param argc Number of command-line arguments
 * @param argv Command-line arguments
 * @return Exit status when export was requested, otherwise no value
 */
std::optional<int> bash_completion_handle_command_line(int argc, char *argv[]);

#endif
