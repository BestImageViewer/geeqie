# SPDX-License-Identifier: GPL-2.0-or-later

main_sources = files('accelerators.cc',
'accelerators.h',
'action-history.cc',
'action-history.h',
'actions.cc',
'actions.h',
'advanced-exif.cc',
'advanced-exif.h',
'archives.cc',
'archives.h',
'bar.cc',
'bar.h',
'bar-comment.cc',
'bar-comment.h',
'bar-exif.cc',
'bar-exif.h',
'bar-histogram.cc',
'bar-histogram.h',
'bar-keywords.cc',
'bar-keywords.h',
'bar-rating.cc',
'bar-rating.h',
'bash-completion.cc',
'bash-completion.h',
'bar-sort.cc',
'bar-sort.h',
'cache.cc',
'cache.h',
'cache-loader.cc',
'cache-loader.h',
'cache-maint.cc',
'cache-maint.h',
'cellrenderericon.cc',
'cellrenderericon.h',
'clipboard-image.cc',
'clipboard-image.h',
'collect.cc',
'collect.h',
'collect-dlg.cc',
'collect-dlg.h',
'collect-io.cc',
'collect-io.h',
'color-man.cc',
'color-man.h',
'color-label.cc',
'color-label.h',
'color-man-heif.cc',
'color-man-heif.h',
'command-line-handling.cc',
'command-line-handling.h',
'compat.h',
'convert-configuration.cc',
'convert-configuration.h',
'date-time.cc',
'date-time.h',
'debug-operation.cc',
'debug-operation.h',
'debug.cc',
'debug.h',
'diagnostic-report.cc',
'diagnostic-report.h',
'desktop-file.cc',
'desktop-file.h',
'display-profile.cc',
'display-profile.h',
'dnd.cc',
'dnd.h',
'dupe.cc',
'dupe-export.cc',
'dupe.h',
'editors.cc',
'editors.h',
'exif-common.cc',
'exif.h',
'filecache.cc',
'filecache.h',
'filedata.cc',
'filedata.h',
'filefilter.cc',
'filefilter.h',
'fullscreen.cc',
'fullscreen.h',
'geometry.cc',
'geometry.h',
'gq-color.cc',
'gq-color.h',
'histogram.cc',
'histogram.h',
'history-list.cc',
'history-list.h',
'image.cc',
'image.h',
'image-crop.cc',
'image-crop.h',
'image-load.cc',
'image-load.h',
'image-load-dds.cc',
'image-load-dds.h',
'image-load-external.cc',
'image-load-external.h',
'image-load-gdk.cc',
'image-load-gdk.h',
'image-load-libraw.cc',
'image-load-libraw.h',
'image-load-psd.cc',
'image-load-psd.h',
'image-load-svgz.cc',
'image-load-svgz.h',
'image-load-zxscr.cc',
'image-load-zxscr.h',
'image-overlay.cc',
'image-overlay.h',
'img-view.cc',
'img-view.h',
'intl.h',
'jpeg-parser.cc',
'jpeg-parser.h',
'keyboard-shortcuts.cc',
'keyboard-shortcuts.h',
'layout.cc',
'layout.h',
'layout-config.cc',
'layout-config.h',
'layout-image.cc',
'layout-image.h',
'layout-util.cc',
'layout-util.h',
'log-capture-file.cc',
'log-capture-file.h',
'log-capture.cc',
'log-capture.h',
'logwindow.cc',
'logwindow.h',
'log-queue.h',
'log.h',
'main.cc',
'main.h',
'main-defines.h',
'md5-util.cc',
'md5-util.h',
'menu.cc',
'menu.h',
#~ 'menu-actions.cc',
#~ 'menu-actions.h',
'metadata.cc',
'keyword-tree-file.cc',
'metadata.h',
'metadata-template.cc',
'metadata-template.h',
'memory-guard.cc',
'memory-guard.h',
'misc.cc',
'misc.h',
'options.cc',
'options.h',
'osd.cc',
'osd.h',
'pan-view.h',
'path-availability.cc',
'path-availability.h',
'pixbuf-renderer.cc',
'pixbuf-renderer.h',
'pixbuf-util.cc',
'pixbuf-util.h',
'preferences.cc',
'preferences.h',
'print.cc',
'print.h',
'rcfile.cc',
'rcfile.h',
'renderer-tiles.cc',
'renderer-tiles.h',
'search-and-run.cc',
'search-and-run.h',
'search.cc',
'search-presets.cc',
'search-presets.h',
'search.h',
'shortcut-upgrade.cc',
'shortcut-upgrade.h',
'shortcuts.cc',
'shortcuts.h',
'signal-handler.cc',
'signal-handler.h',
'similar.cc',
'similar.h',
'slideshow.cc',
'slideshow.h',
'sort-type.cc',
'sort-type.h',
'thumb.cc',
'thumb.h',
'thumb-standard.cc',
'thumb-standard.h',
'toolbar.cc',
'toolbar.h',
'file-tree-task.cc',
'file-tree-task.h',
'trash.cc',
'trash.h',
'ui-bookmark.cc',
'ui-bookmark.h',
'ui-file-chooser.cc',
'ui-file-chooser.h',
'ui-fileops.cc',
'ui-fileops.h',
'ui-help.cc',
'ui-help.h',
'ui-menu.cc',
'ui-menu.h',
'ui-misc.cc',
'ui-misc.h',
'ui-tabcomp.cc',
'ui-tabcomp.h',
'ui-tree-edit.cc',
'ui-tree-edit.h',
'ui-utildlg.cc',
'ui-utildlg.h',
'uri-utils.cc',
'uri-utils.h',
'utilops.cc',
'utilops.h',
'video-player.cc',
'video-player.h',
'video-metadata.cc',
'video-metadata.h',
'view-dir.cc',
'view-dir.h',
'view-dir-list.cc',
'view-dir-list.h',
'view-dir-tree.cc',
'view-dir-tree.h',
'view-file.h',
'window.cc',
'window.h',
'window-placement.cc',
'window-placement.h',
'window-fullscreen.cc',
'window-fullscreen.h',
'window-position.cc',
'window-position.h')

if conf_data.get('HAVE_ARCHIVE', 0) == 1
    main_sources += files('image-load-ora.cc', 'image-load-ora.h')
endif

if conf_data.get('HAVE_DJVU', 0) == 1
    main_sources += files(
        'image-load-djvu.cc',
        'image-load-djvu.h',
    )
endif

if conf_data.get('HAVE_EXIV2', 0) == 1
    main_sources += files(
        'exiv2.cc',
    )
else
    main_sources += files(
        'exif.cc',
        'exif-int.h',
        'format-canon.cc',
        'format-canon.h',
        'format-fuji.cc',
        'format-fuji.h',
        'format-nikon.cc',
        'format-nikon.h',
        'format-olympus.cc',
        'format-olympus.h',
        'format-raw.cc',
        'format-raw.h',
    )
endif

if conf_data.get('HAVE_FFMPEGTHUMBNAILER', 0) == 1
    main_sources += files(
        'image-load-ffmpegthumbnailer.cc',
        'image-load-ffmpegthumbnailer.h',
    )
endif

if conf_data.get('HAVE_EXR', 0) == 1
    main_sources += files(
        'image-load-exr.cc',
        'image-load-exr.h',
    )
endif

if conf_data.get('HAVE_FITS', 0) == 1
    main_sources += files(
        'image-load-fits.cc',
        'image-load-fits.h',
    )
endif

if conf_data.get('HAVE_HEIF', 0) == 1
    main_sources += files(
        'image-load-heif.cc',
        'image-load-heif.h',
    )
endif

if conf_data.get('HAVE_J2K', 0) == 1
    main_sources += files(
        'image-load-j2k.cc',
        'image-load-j2k.h',
    )
endif

if conf_data.get('HAVE_JPEG', 0) == 1
    main_sources += files(
        'image-load-jpeg.cc',
        'image-load-jpeg.h',
    )

    if conf_data.get('HAVE_RAW', 0) == 0
        main_sources += files(
            'image-load-cr3.cc',
            'image-load-cr3.h',
        )
    endif
endif

if conf_data.get('HAVE_JPEGXL', 0) == 1
    main_sources += files(
        'image-load-jpegxl.cc',
        'image-load-jpegxl.h',
    )
endif

if conf_data.get('HAVE_LIBSHUMATE', 0) == 1
    main_sources += files(
        'bar-gps.cc',
        'bar-gps.h',
    )
endif

if conf_data.get('HAVE_LUA', 0) == 1
    main_sources += files(
        'glua.h',
        'lua.cc',
        'lua-actions.cc',
    )
endif

if conf_data.get('HAVE_NPY', 0) == 1
    main_sources += files(
        'image-load-npy.cc',
        'image-load-npy.h',
    )
endif

if conf_data.get('HAVE_PDF', 0) == 1
    main_sources += files(
        'image-load-pdf.cc',
        'image-load-pdf.h',
    )
endif

if conf_data.get('HAVE_SPELL', 0) == 1
    main_sources += files(
        'spell.cc',
        'spell.h',
    )
endif

if conf_data.get('HAVE_TIFF', 0) == 1
    main_sources += files(
        'image-load-tiff.cc',
        'image-load-tiff.h',
    )
endif

if conf_data.get('HAVE_WEBP', 0) == 1
    main_sources += files(
        'image-load-webp.cc',
        'image-load-webp.h',
    )
endif

if host_machine.system() == 'windows'
    main_sources += files('signal-handler-win32.cc', 'win32-compat.h')
endif

code_sources += main_sources

# The AppKit backends of window-fullscreen.cc and window-position.cc are
# Objective-C++, which the analysis suite does not check, so they are not
# part of code_sources.
macos_window_sources = []
appkit_dep = []
if gtk_dep.get_variable(pkgconfig : 'targets', default_value : '').split().contains('macos')
    add_languages('objcpp', native : false, required : true)
    appkit_dep = dependency('appleframeworks', modules : ['AppKit', 'ApplicationServices'])
    macos_window_sources = files(
        'window-fullscreen-macos.h',
        'window-fullscreen-macos.mm',
        'window-position-macos.h',
        'window-position-macos.mm',
    )
endif

subdir('filedata')
subdir('pan-view')
subdir('third-party')
subdir('view-file')

project_sources += code_sources + macos_window_sources

geeqie_exe = executable('geeqie', project_sources,
dependencies : [
gtk_dep,
appkit_dep,
ddjvuapi_dep,
exiv2_dep,
exr_dep,
fits_dep,
glib_dep,
gio_dep,
gio_unix_dep,
imath_dep,
lcms_dep,
libarchive_dep,
libavformat_dep,
libavutil_dep,
libexecinfo_dep,
libffmpegthumbnailer_dep,
libheif_dep,
libjpeg_dep,
libjxl_dep,
libopenjp2_dep,
libraw_dep,
libwebp_dep,
libwebpdemux_dep,
lua_dep,
pango_dep,
poppler_glib_dep,
shumate_dep,
spelling_dep,
thread_dep,
tiff_dep
] + conditional_unit_test_deps,
include_directories : [configuration_inc], install : true)
