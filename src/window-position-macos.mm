/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-position-macos.mm
 * @brief AppKit implementation of window-position.h.
 *
 * Monitors are identified by the UUID of their CoreGraphics display, which
 * stays the same when a display is disconnected and connected again.
 *
 * AppKit screen coordinates have their origin at the bottom-left corner of
 * the primary screen and y increasing upwards. They are converted to the
 * top-left, y-down convention of window-position.h, relative to the screen.
 */

#include "window-position-macos.h"

#include <cmath>

#import <AppKit/AppKit.h>
#include <ApplicationServices/ApplicationServices.h>

namespace
{

/** Height of the title bar region that must stay on screen to restore a position. */
constexpr CGFloat TITLE_BAR_HEIGHT = 32;
/** Width of the title bar region that must stay on screen to restore a position. */
constexpr CGFloat TITLE_BAR_MIN_VISIBLE_WIDTH = 100;

std::string screen_identifier(NSScreen *screen)
{
	NSNumber *display_id = screen.deviceDescription[@"NSScreenNumber"];
	if (!display_id) return {};

	CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(display_id.unsignedIntValue);
	if (!uuid) return {};

	CFStringRef uuid_string = CFUUIDCreateString(kCFAllocatorDefault, uuid);
	CFRelease(uuid);
	if (!uuid_string) return {};

	gchar buffer[64];
	const Boolean converted = CFStringGetCString(uuid_string, buffer, sizeof(buffer), kCFStringEncodingUTF8);
	CFRelease(uuid_string);

	return converted ? std::string(buffer) : std::string();
}

NSScreen *screen_with_identifier(const gchar *monitor)
{
	if (!monitor || !monitor[0]) return nil;

	for (NSScreen *screen in [NSScreen screens])
		{
		if (screen_identifier(screen) == monitor) return screen;
		}

	return nil;
}

bool title_bar_on_screen(NSRect frame)
{
	NSRect title_bar = NSMakeRect(NSMinX(frame), NSMaxY(frame) - TITLE_BAR_HEIGHT, NSWidth(frame), TITLE_BAR_HEIGHT);
	CGFloat min_width = std::fmin(TITLE_BAR_MIN_VISIBLE_WIDTH, NSWidth(frame));

	for (NSScreen *screen in [NSScreen screens])
		{
		NSRect visible = NSIntersectionRect(screen.visibleFrame, title_bar);
		if (!NSIsEmptyRect(visible) && NSWidth(visible) >= min_width)
			{
			return true;
			}
		}

	return false;
}

} // namespace

bool window_position_macos_get(gpointer native_window, std::string &monitor, gint &x, gint &y)
{
	auto *window = (__bridge NSWindow *)native_window;
	NSScreen *screen = window.screen;
	if (!screen) return false;

	std::string identifier = screen_identifier(screen);
	if (identifier.empty()) return false;

	NSRect frame = window.frame;
	NSRect screen_frame = screen.frame;
	monitor = identifier;
	x = static_cast<gint>(std::lround(NSMinX(frame) - NSMinX(screen_frame)));
	y = static_cast<gint>(std::lround(NSMaxY(screen_frame) - NSMaxY(frame)));

	return true;
}

bool window_position_macos_set(gpointer native_window, const gchar *monitor, gint x, gint y)
{
	auto *window = (__bridge NSWindow *)native_window;
	NSScreen *screen = screen_with_identifier(monitor);
	if (!window || !screen) return false;

	NSRect frame = window.frame;
	NSRect screen_frame = screen.frame;
	frame.origin = NSMakePoint(NSMinX(screen_frame) + x, NSMaxY(screen_frame) - y - NSHeight(frame));
	if (!title_bar_on_screen(frame)) return false;

	[window setFrameOrigin:frame.origin];

	return true;
}

bool window_position_macos_monitor_connected(const gchar *monitor)
{
	return screen_with_identifier(monitor) != nil;
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
