/* SPDX-License-Identifier: GPL-2.0-or-later */

/** @file window-fullscreen-macos.mm
 * @brief AppKit implementation of window-fullscreen.h.
 *
 * A covering window is an ordinary window in the current space, with the
 * frame of a screen. The menu bar and the Dock are hidden while it is shown.
 * On displays with a camera housing it stays below the menu bar, and a black
 * window covers the strip above it.
 */

#include "window-fullscreen-macos.h"

#include <cmath>

#import <AppKit/AppKit.h>
#import <objc/runtime.h>

namespace
{

/** Associated object key of the window covering the camera housing strip. */
char strip_window_key;
/** Associated object key of the presentation options to restore. */
char presentation_options_key;
/** Associated object key of the collection behavior to restore. */
char collection_behavior_key;

/**
 * @brief Finds the screen with the given geometry.
 *
 * GDK and AppKit use different coordinate systems, so the geometries are
 * compared relative to the bounding box of all monitors or screens.
 */
NSScreen *screen_for_monitor(const GdkRectangle &monitor, const GdkRectangle &monitors)
{
	NSRect bounds = NSZeroRect;
	for (NSScreen *screen in [NSScreen screens])
		{
		bounds = NSIsEmptyRect(bounds) ? screen.frame : NSUnionRect(bounds, screen.frame);
		}

	for (NSScreen *screen in [NSScreen screens])
		{
		NSRect frame = screen.frame;
		if (std::lround(NSWidth(frame)) == monitor.width &&
		    std::lround(NSHeight(frame)) == monitor.height &&
		    std::lround(NSMinX(frame) - NSMinX(bounds)) == monitor.x - monitors.x &&
		    std::lround(NSMaxY(bounds) - NSMaxY(frame)) == monitor.y - monitors.y)
			{
			return screen;
			}
		}

	return nil;
}

/**
 * @brief Height of the strip at the top of a screen that fullscreen windows leave free.
 *
 * On displays with a camera housing, fullscreen windows are placed below
 * the menu bar, which is taller than the safe area.
 */
CGFloat screen_top_inset(NSScreen *screen)
{
	CGFloat inset = 0;
	if (@available(macOS 12.0, *))
		{
		inset = screen.safeAreaInsets.top;
		if (inset > 0)
			{
			inset = std::fmax(inset, NSMaxY(screen.frame) - NSMaxY(screen.visibleFrame));
			}
		}

	return inset;
}

void show_strip_window(NSWindow *window, NSScreen *screen, CGFloat height)
{
	NSRect frame = screen.frame;
	frame.origin.y = NSMaxY(frame) - height;
	frame.size.height = height;

	NSWindow *strip = [[NSWindow alloc] initWithContentRect:frame
	                                              styleMask:NSWindowStyleMaskBorderless
	                                                backing:NSBackingStoreBuffered
	                                                  defer:NO];
	strip.releasedWhenClosed = NO;
	strip.backgroundColor = [NSColor blackColor];
	strip.ignoresMouseEvents = YES;
	strip.collectionBehavior = window.collectionBehavior;
	strip.level = window.level;
	[strip setFrame:frame display:YES];
	[strip orderWindow:NSWindowBelow relativeTo:window.windowNumber];

	/* The association keeps the window alive; this file is not built with ARC */
	objc_setAssociatedObject(window, &strip_window_key, strip, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	[strip release];
}

void hide_menu_bar_and_dock(NSWindow *window)
{
	NSApplicationPresentationOptions options = NSApp.presentationOptions;

	/* The menu bar and the Dock are already hidden in the space of a
	 * fullscreen window, and changing the options there is not allowed. */
	if (options & NSApplicationPresentationFullScreen) return;

	NSApplicationPresentationOptions hidden = options;
	hidden &= ~(NSApplicationPresentationAutoHideDock | NSApplicationPresentationAutoHideMenuBar);
	hidden |= NSApplicationPresentationHideDock | NSApplicationPresentationHideMenuBar;

	@try
		{
		NSApp.presentationOptions = hidden;
		}
	@catch (NSException *)
		{
		return;
		}

	objc_setAssociatedObject(window, &presentation_options_key, @(options), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

} // namespace

void window_fullscreen_macos_prepare(gpointer native_window)
{
	auto *window = (__bridge NSWindow *)native_window;
	if (!window) return;

	objc_setAssociatedObject(window, &collection_behavior_key, @(window.collectionBehavior), OBJC_ASSOCIATION_RETAIN_NONATOMIC);

	/* Show the window in the current space, also when that is the space of
	 * a fullscreen window, rather than in a fullscreen space of its own. */
	window.collectionBehavior = NSWindowCollectionBehaviorMoveToActiveSpace |
	                            NSWindowCollectionBehaviorFullScreenAuxiliary |
	                            NSWindowCollectionBehaviorFullScreenNone;
}

bool window_fullscreen_macos_cover(gpointer native_window, const GdkRectangle &monitor, const GdkRectangle &monitors,
                                   gint &width, gint &height)
{
	auto *window = (__bridge NSWindow *)native_window;
	NSScreen *screen = screen_for_monitor(monitor, monitors);
	if (!window || !screen) return false;

	/* Before hiding the menu bar, which changes the visible frame */
	const CGFloat top_inset = screen_top_inset(screen);

	/* Before moving the window, as AppKit keeps windows below the menu bar */
	hide_menu_bar_and_dock(window);

	/* Without the rounded corners and the shadow of a window */
	window.styleMask = NSWindowStyleMaskBorderless;
	window.hasShadow = NO;

	NSRect frame = screen.frame;
	frame.size.height -= top_inset;
	[window setFrame:frame display:NO];

	if (top_inset > 0) show_strip_window(window, screen, top_inset);

	width = static_cast<gint>(std::lround(NSWidth(frame)));
	height = static_cast<gint>(std::lround(NSHeight(frame)));

	return true;
}

void window_fullscreen_macos_uncover(gpointer native_window)
{
	auto *window = (__bridge NSWindow *)native_window;
	if (!window) return;

	NSWindow *strip = objc_getAssociatedObject(window, &strip_window_key);
	if (strip)
		{
		[strip close];
		objc_setAssociatedObject(window, &strip_window_key, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
		}

	NSNumber *options = objc_getAssociatedObject(window, &presentation_options_key);
	if (options)
		{
		@try
			{
			NSApp.presentationOptions = options.unsignedIntegerValue;
			}
		@catch (NSException *)
			{
			}
		objc_setAssociatedObject(window, &presentation_options_key, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
		}

	/* Let the window become fullscreen again */
	NSNumber *behavior = objc_getAssociatedObject(window, &collection_behavior_key);
	if (behavior)
		{
		window.collectionBehavior = behavior.unsignedIntegerValue;
		objc_setAssociatedObject(window, &collection_behavior_key, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
		}
}

void window_fullscreen_macos_hide_cursor()
{
	[NSCursor setHiddenUntilMouseMoves:YES];
}
/* vim: set shiftwidth=8 softtabstop=0 cindent cinoptions={1s: */
