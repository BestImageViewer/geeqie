/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef KEYWORD_TREE_FILE_H
#define KEYWORD_TREE_FILE_H

#include <glib.h>

/** @brief Select an external tree; existing files are loaded, new files exported.
 * An empty path returns to embedded storage. On failure the current tree is retained.
 */
bool keyword_tree_file_select(const char *path, GError **error);
/** @brief Load the configured file without creating a missing file. */
void keyword_tree_file_init();
/** @brief Save changes using the last observed file version; never overwrite conflicts. */
void keyword_tree_file_save();
/** @brief Stop monitoring before application shutdown. */
void keyword_tree_file_stop();

#endif
