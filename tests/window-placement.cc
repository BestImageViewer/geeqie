/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "window-placement.h"

#include <set>
#include <string>

#include "gtest/gtest.h"

namespace
{

constexpr const gchar *BUILT_IN = "built-in";
constexpr const gchar *EXTERNAL = "external";

WindowPlacement make_placement(const gchar *monitor, gint x, gint y, gboolean maximized = FALSE)
{
	WindowPlacement placement{};
	window_placement_set_monitor(placement, monitor);
	placement.rect = {x, y, 1200, 800};
	placement.maximized = maximized;
	placement.hdivider_ratio = 0.25;
	placement.vdivider_ratio = 0.5;
	placement.folder_divider_ratio = 0.1;
	return placement;
}

WindowMonitorConnectedFunc connected_monitors(const std::set<std::string> &monitors)
{
	return [monitors](const gchar *monitor) { return monitors.count(monitor) > 0; };
}

TEST(WindowPlacement, FirstRecordedMonitorBecomesPreferred)
{
	WindowPlacements placements{};

	window_placements_record(placements, make_placement(EXTERNAL, 10, 20), connected_monitors({BUILT_IN, EXTERNAL}));

	EXPECT_STREQ(placements.preferred, EXTERNAL);
	ASSERT_EQ(placements.count, 1);
	EXPECT_EQ(placements.entries[0].rect.x, 10);
}

TEST(WindowPlacement, FallbackDoesNotReplacePreferredMonitor)
{
	WindowPlacements placements{};
	window_placements_record(placements, make_placement(EXTERNAL, 10, 20), connected_monitors({BUILT_IN, EXTERNAL}));

	/* External monitor disconnected: there is no external placement to restore */
	const auto built_in_only = connected_monitors({BUILT_IN});
	EXPECT_EQ(window_placements_choose(placements, built_in_only), nullptr);

	/* The window was used on the built-in display and the session saved */
	window_placements_record(placements, make_placement(BUILT_IN, 30, 40), built_in_only);
	EXPECT_STREQ(placements.preferred, EXTERNAL);

	const WindowPlacement *fallback = window_placements_choose(placements, built_in_only);
	ASSERT_NE(fallback, nullptr);
	EXPECT_STREQ(fallback->monitor, BUILT_IN);
	EXPECT_EQ(fallback->rect.x, 30);

	/* External monitor reconnected */
	const WindowPlacement *restored = window_placements_choose(placements, connected_monitors({BUILT_IN, EXTERNAL}));
	ASSERT_NE(restored, nullptr);
	EXPECT_STREQ(restored->monitor, EXTERNAL);
	EXPECT_EQ(restored->rect.x, 10);
}

TEST(WindowPlacement, MovingToAnotherConnectedMonitorChangesPreference)
{
	WindowPlacements placements{};
	const auto both = connected_monitors({BUILT_IN, EXTERNAL});
	window_placements_record(placements, make_placement(EXTERNAL, 10, 20), both);

	window_placements_record(placements, make_placement(BUILT_IN, 30, 40), both);

	EXPECT_STREQ(placements.preferred, BUILT_IN);
	const WindowPlacement *restored = window_placements_choose(placements, both);
	ASSERT_NE(restored, nullptr);
	EXPECT_STREQ(restored->monitor, BUILT_IN);
}

TEST(WindowPlacement, RecordingReplacesPlacementOnSameMonitor)
{
	WindowPlacements placements{};
	const auto both = connected_monitors({BUILT_IN, EXTERNAL});
	window_placements_record(placements, make_placement(EXTERNAL, 10, 20), both);
	window_placements_record(placements, make_placement(BUILT_IN, 30, 40), both);

	window_placements_record(placements, make_placement(EXTERNAL, 50, 60), both);

	ASSERT_EQ(placements.count, 2);
	EXPECT_STREQ(placements.entries[0].monitor, EXTERNAL);
	EXPECT_EQ(placements.entries[0].rect.x, 50);
	EXPECT_STREQ(placements.entries[1].monitor, BUILT_IN);
}

TEST(WindowPlacement, MaximizedAndFullscreenPlacementsKeepCurrentNormalSizeAndState)
{
	for (const bool fullscreen : {false, true})
		{
		SCOPED_TRACE(fullscreen);
		WindowPlacements placements{};
		const auto connected = connected_monitors({EXTERNAL});
		window_placements_record(placements, make_placement(EXTERNAL, 10, 20, fullscreen), connected);
		auto current = make_placement(EXTERNAL, 0, 0, !fullscreen);
		current.rect.width = 900;
		current.rect.height = 600;
		window_placement_preserve_normal_state(current, placements, fullscreen);
		window_placements_record(placements, current, connected);

		WindowPlacements loaded{};
		window_placements_from_string(loaded, window_placements_to_string(placements).c_str());
		const auto *restored = window_placements_choose(loaded, connected);
		ASSERT_NE(restored, nullptr);
		EXPECT_EQ(restored->rect.x, 10);
		EXPECT_EQ(restored->rect.y, 20);
		EXPECT_EQ(restored->rect.width, 900);
		EXPECT_EQ(restored->rect.height, 600);
		EXPECT_EQ(restored->maximized, !fullscreen);
		}
}

TEST(WindowPlacement, UnknownDividerRatiosKeepTheMonitorsPreviousRatios)
{
	WindowPlacements placements{};
	const auto both = connected_monitors({BUILT_IN, EXTERNAL});
	window_placements_record(placements, make_placement(EXTERNAL, 10, 20), both);
	auto built_in = make_placement(BUILT_IN, 10, 20);
	built_in.folder_divider_ratio = 0.6;
	window_placements_record(placements, built_in, both);

	auto current = make_placement(EXTERNAL, 30, 40);
	current.hdivider_ratio = 0.4;
	current.vdivider_ratio = -1.0;
	current.folder_divider_ratio = -1.0;
	window_placement_preserve_divider_ratios(current, placements);
	EXPECT_DOUBLE_EQ(current.hdivider_ratio, 0.4);
	EXPECT_DOUBLE_EQ(current.vdivider_ratio, 0.5);
	EXPECT_DOUBLE_EQ(current.folder_divider_ratio, 0.1);

	auto unknown = make_placement("unknown", 30, 40);
	unknown.vdivider_ratio = -1.0;
	window_placement_preserve_divider_ratios(unknown, placements);
	EXPECT_LT(unknown.vdivider_ratio, 0.0);
}

TEST(WindowPlacement, NormalWindowCanReplacePreviousPositionAndMaximizedState)
{
	WindowPlacements placements{};
	window_placements_record(placements, make_placement(EXTERNAL, 10, 20, TRUE), connected_monitors({EXTERNAL}));
	auto current = make_placement(EXTERNAL, 30, 40);
	current.rect.width = 900;
	current.rect.height = 600;
	window_placement_preserve_normal_state(current, placements, FALSE);
	EXPECT_EQ(current.rect.x, 30);
	EXPECT_EQ(current.rect.y, 40);
	EXPECT_EQ(current.rect.width, 900);
	EXPECT_EQ(current.rect.height, 600);
	EXPECT_FALSE(current.maximized);
}

TEST(WindowPlacement, NewMonitorKeepsCurrentGeometryWithoutAPreviousPlacement)
{
	WindowPlacements placements{};
	window_placements_record(placements, make_placement(BUILT_IN, 10, 20, TRUE), connected_monitors({BUILT_IN}));
	auto current = make_placement(EXTERNAL, 30, 40);
	current.rect.width = 900;
	current.rect.height = 600;
	window_placement_preserve_normal_state(current, placements, TRUE);
	EXPECT_EQ(current.rect.x, 30);
	EXPECT_EQ(current.rect.y, 40);
	EXPECT_EQ(current.rect.width, 900);
	EXPECT_EQ(current.rect.height, 600);
	EXPECT_FALSE(current.maximized);
}

TEST(WindowPlacement, ChoosesMostRecentConnectedPlacementWithoutPreferredMonitor)
{
	WindowPlacements placements{};
	window_placements_record(placements, make_placement("a", 1, 1), connected_monitors({"a"}));
	window_placements_record(placements, make_placement("b", 2, 2), connected_monitors({"a", "b"}));
	window_placements_record(placements, make_placement("c", 3, 3), connected_monitors({"a", "b", "c"}));

	const WindowPlacement *restored = window_placements_choose(placements, connected_monitors({"a", "b"}));

	ASSERT_NE(restored, nullptr);
	EXPECT_STREQ(restored->monitor, "b");
}

TEST(WindowPlacement, DroppingOldPlacementsKeepsPreferredMonitor)
{
	WindowPlacements placements{};
	window_placements_record(placements, make_placement("preferred", 0, 0), connected_monitors({"preferred"}));

	/* Use the window on many other monitors while the preferred one is disconnected */
	for (gint i = 0; i < WINDOW_PLACEMENT_MAX + 2; i++)
		{
		const std::string monitor = "other-" + std::to_string(i);
		window_placements_record(placements, make_placement(monitor.c_str(), i, i), connected_monitors({monitor}));
		}

	EXPECT_EQ(placements.count, WINDOW_PLACEMENT_MAX);
	EXPECT_STREQ(placements.preferred, "preferred");
	EXPECT_NE(window_placements_find(placements, "preferred"), nullptr);
	EXPECT_NE(window_placements_find(placements, ("other-" + std::to_string(WINDOW_PLACEMENT_MAX + 1)).c_str()), nullptr);
	EXPECT_EQ(window_placements_find(placements, "other-0"), nullptr);
}

TEST(WindowPlacement, StringRoundTrip)
{
	WindowPlacements placements{};
	const auto both = connected_monitors({BUILT_IN, EXTERNAL});
	window_placements_record(placements, make_placement(BUILT_IN, -30, 40), both);
	WindowPlacement external = make_placement(EXTERNAL, 10, -20, TRUE);
	external.vdivider_ratio = -1.0;
	window_placements_record(placements, external, both);

	const std::string text = window_placements_to_string(placements);
	WindowPlacements loaded{};
	window_placements_from_string(loaded, text.c_str());

	EXPECT_EQ(text, "external,10,-20,1200,800,1,0.2500,-1.0000,0.1000;built-in,-30,40,1200,800,0,0.2500,0.5000,0.1000");
	ASSERT_EQ(loaded.count, 2);
	EXPECT_STREQ(loaded.entries[0].monitor, EXTERNAL);
	EXPECT_EQ(loaded.entries[0].rect.y, -20);
	EXPECT_TRUE(loaded.entries[0].maximized);
	EXPECT_DOUBLE_EQ(loaded.entries[0].hdivider_ratio, 0.25);
	EXPECT_LT(loaded.entries[0].vdivider_ratio, 0.0);
	EXPECT_STREQ(loaded.entries[1].monitor, BUILT_IN);
	EXPECT_EQ(loaded.entries[1].rect.x, -30);
	EXPECT_FALSE(loaded.entries[1].maximized);
	EXPECT_DOUBLE_EQ(loaded.entries[1].vdivider_ratio, 0.5);
	EXPECT_DOUBLE_EQ(loaded.entries[1].folder_divider_ratio, 0.1);
}

TEST(WindowPlacement, ParsesEntriesWithoutRatios)
{
	WindowPlacements placements{};

	window_placements_from_string(placements, "old,1,2,300,200,1;new,3,4,300,200,0,0.25,0.5,0.2");

	ASSERT_EQ(placements.count, 2);
	EXPECT_STREQ(placements.entries[0].monitor, "old");
	EXPECT_TRUE(placements.entries[0].maximized);
	EXPECT_LT(placements.entries[0].hdivider_ratio, 0.0);
	EXPECT_LT(placements.entries[0].vdivider_ratio, 0.0);
	EXPECT_LT(placements.entries[0].folder_divider_ratio, 0.0);
	EXPECT_STREQ(placements.entries[1].monitor, "new");
	EXPECT_DOUBLE_EQ(placements.entries[1].folder_divider_ratio, 0.2);
}

TEST(WindowPlacement, ParsingSkipsMalformedEntries)
{
	WindowPlacements placements{};

	window_placements_from_string(placements,
	                              "ok,1,2,300,200,0,0.5,0.5,0.5;"
	                              "short,1,2;"
	                              "missing-field,1,2,300,200,0,0.5,0.5;"
	                              "extra-field,1,2,300,200,0,0.5,0.5,0.5,9;"
	                              ",1,2,300,200,0,0.5,0.5,0.5;"
	                              "bad-size,1,2,0,200,0,0.5,0.5,0.5;"
	                              "bad-int,1,x,300,200,0,0.5,0.5,0.5;"
	                              "ok,9,9,300,200,0,0.5,0.5,0.5;"
	                              "ratio,1,2,300,200,1,2.5,nan,-3");

	ASSERT_EQ(placements.count, 2);
	EXPECT_STREQ(placements.entries[0].monitor, "ok");
	EXPECT_EQ(placements.entries[0].rect.x, 1);
	EXPECT_STREQ(placements.entries[1].monitor, "ratio");
	EXPECT_LT(placements.entries[1].hdivider_ratio, 0.0);
	EXPECT_LT(placements.entries[1].vdivider_ratio, 0.0);
	EXPECT_LT(placements.entries[1].folder_divider_ratio, 0.0);
}

TEST(WindowPlacement, MonitorSeparatorsAreReplaced)
{
	WindowPlacement placement{};

	window_placement_set_monitor(placement, "a,b;c\n");

	EXPECT_STREQ(placement.monitor, "a_b_c_");
}

} // namespace
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
