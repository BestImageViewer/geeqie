/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "gtest/gtest.h"

#include <string>
#include <vector>

#include <glib/gstdio.h>

#include "bar.h"
#include "bar-rating.h"
#include "filedata.h"
#include "metadata.h"
#include "options.h"

namespace
{

void collect_rating_buttons(GtkWidget *widget, std::vector<GtkCheckButton *> &buttons)
{
	if (GTK_IS_CHECK_BUTTON(widget)) buttons.push_back(GTK_CHECK_BUTTON(widget));
	for (auto *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		{
		collect_rating_buttons(child, buttons);
		}
}

TEST(BarRating, TranslatedLabelsWriteNumericMetadata)
{
	if (!gtk_init_check() || !gdk_display_get_default()) GTEST_SKIP() << "No GTK display available";
	if (!options) options = conf_options_new();
	g_autofree gchar *directory = g_dir_make_tmp("geeqie-rating-XXXXXX", nullptr);
	ASSERT_NE(directory, nullptr);
	g_autofree gchar *path = g_build_filename(directory, "image.jpg", nullptr);
	ASSERT_TRUE(g_file_set_contents(path, "", 0, nullptr));
	auto image = FileData::new_simple(path);
	const gchar *attributes[] = {nullptr};
	g_autoptr(GtkWidget) pane = bar_pane_rating_new_from_config(attributes, attributes);
	g_object_ref_sink(pane);
	auto *data = static_cast<PaneData *>(g_object_get_data(G_OBJECT(pane), "pane_data"));
	ASSERT_NE(data, nullptr);
	data->fd = file_data_ref(image);
	data->pane_update(pane);

	std::vector<GtkCheckButton *> buttons;
	collect_rating_buttons(pane, buttons);
	ASSERT_EQ(buttons.size(), 7U);
	// Changing labels simulates translation without relying on installed locales.
	gtk_check_button_set_label(buttons[0], "Zurückgewiesen");
	gtk_check_button_set_label(buttons[1], "Unbewertet");
	for (int i = 0; i < 7; ++i)
		{
		gtk_check_button_set_active(buttons[i], TRUE);
		const std::string expected = std::to_string(i - 1);
		g_autofree gchar *rating = metadata_read_string(image, RATING_KEY, METADATA_PLAIN);
		EXPECT_STREQ(rating, expected.c_str());
		}

	if (image->modified_xmp) metadata_write_queue_remove(image);
	g_clear_object(&pane);
	image.reset(nullptr);
	g_remove(path);
	g_rmdir(directory);
}

} // namespace
