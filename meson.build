# SPDX-License-Identifier: GPL-2.0-or-later

# Meson default directories used in this project:
# prefix - /usr/local
# bindir - bin
# datadir - share

# Meson core options:
# buildtype
# debug

# Project expanded default directories:
# prefix        /usr/local/
# bindir        /usr/local/bin                          geeqie executable
# gq_bindir     /usr/local/lib/geeqie               *   plugins scripts
# datadir       /usr/local/share/
#               /usr/local/share/applications           org.geeqie.Geeqie.desktop
# [gq_]appdir   /usr/local/share/geeqie/            *   org,geeqie.template.desktop
# desktopdir    /usr/local/share/geeqie/applications    plugin desktop files
# appstreamdir  /usr/local/share/metainfo               org.geeqie.Geeqie.metainfo.xml
# icondir       /usr/local/share/icons/hicolor/scalable/apps  geeqie.svg icon
# [gq_]helpdir  /usr/local/share/doc/geeqie         *   readme files etc.
# [gq_]htmldir  /usr/local/share/doc/geeqie/html    *   help files
# gq_localedir  /usr/locale/share/locale
# mandir1       /usr/local/share/man/man1               man page
# completionsdir /usr/local/share/bash-completion/completions bash command line completions
# podir         project_root/po

# * See meson_options.txt file

project(
    'geeqie',
    'c',
    'cpp',
    version : run_command(find_program('sh'), './build-aux/version.sh', check : true).stdout().strip(),
    license : ['GPL-2.0-or-later'],
    meson_version : '>=1.3.2',
    default_options : ['cpp_std=c++17', 'warning_level=3', 'buildtype=debugoptimized']
)

# To inhibit warnings from the generated file icons.h
add_global_arguments('-Wno-overlength-strings', language : 'c')

# To enable debug statements in all files
add_project_arguments('-include', 'debug.h', language : 'cpp')

# To inhibit warnings for deprecated GTK stuff
if not get_option('deprecated_warnings') and not get_option('all_deprecated_warnings')
    add_global_arguments('-Wno-deprecated-declarations', language : 'cpp')
endif

# Project requirements
# code_sources is application C/C++ code checked by the analysis suite.
# Unit tests and third-party sources are only added to project_sources.
code_sources = []
# project_sources will include code_sources, as well as auto-generated code,
# unit tests, third-party code, and some other code-like dependencies.
project_sources = []
gnome = import('gnome')
thread_dep = dependency('threads')
cc = meson.get_compiler('cpp')
sh = find_program('sh', required : true)
if host_machine.system() != 'windows'
    add_project_link_arguments(cc.get_supported_link_arguments('-rdynamic'), language : 'cpp')
endif
i18n = import('i18n')
fs = import('fs')
configuration_inc = include_directories('.')

# Main library dependencies
gtk_dep = dependency('gtk4', version : '>=4.18', required : true)
glib_dep = dependency('glib-2.0', version : '>=2.66', required: true)
gio_dep = dependency('gio-2.0', version : '>=2.66', required : true)
gio_unix_dep = []
if host_machine.system() != 'windows'
    gio_unix_dep = dependency('gio-unix-2.0', version : '>=2.66', required : true)
endif
pango_dep = dependency('pango', version : '>=1.46', required: true)

option = get_option('git')
if not option.disabled()
    running_from_git = find_program('git', required: false).found() and fs.is_dir('.git')
else
    running_from_git = false
    summary({'git' : ['disabled - ChangeLog, ChangeLog.html created:', false]}, section : 'Documentation', bool_yn : true)
endif

debug = get_option('debug')
fd_verbose_debug = get_option('fd_verbose_debug')

# Note that main.cc sets prefix to the directory above where the executable is run from.
# This is to allow AppImages to be used

# These gq_* variables are paths relative to /prefix/,
# and are also used in defines in the source as GQ_*
if get_option('gq_appdir') == ''
    gq_appdir = join_paths(get_option('datadir'), 'geeqie')
else
    gq_appdir = get_option('gq_appdir')
endif

# This is not the same as Meson bindir
if get_option('gq_bindir') == ''
    gq_bindir = 'lib/geeqie'
else
    gq_bindir = get_option('gq_bindir')
endif

if get_option('gq_helpdir') == ''
    gq_helpdir = join_paths(get_option('datadir'), 'doc/geeqie')
else
    gq_helpdir = get_option('gq_helpdir')
endif

if get_option('gq_htmldir') == ''
    gq_htmldir = join_paths(get_option('datadir'), 'doc/geeqie/html')
else
    gq_htmldir = get_option('gq_htmldir')
endif

if get_option('gq_localedir') == ''
    gq_localedir = join_paths(get_option('datadir'), 'locale')
else
    gq_localedir = get_option('gq_localedir')
endif


# Set up the absolute directory paths used
prefix = get_option('prefix')
datadir = join_paths(prefix, get_option('datadir'))

# Installation paths are absolute
appdir = join_paths(prefix, gq_appdir)
appstreamdir = join_paths(datadir, 'metainfo')
desktopdir = join_paths(datadir, meson.project_name(), 'applications')
helpdir = join_paths(prefix, gq_helpdir)
htmldir = join_paths(prefix, gq_htmldir)
icondir = join_paths(datadir, 'icons/hicolor/scalable/apps/')
mandir1 = join_paths(datadir, 'man', 'man1')
completionsdir = join_paths(datadir, 'bash-completion', 'completions')

podir = join_paths(meson.project_source_root(), 'po')
buildauxdir = join_paths(meson.project_source_root(), 'build-aux')
packagingdir = join_paths(meson.project_source_root(), 'packaging')

summary({'gq_appdir': gq_appdir,
        'gq_bindir': gq_helpdir,
        'gq_helpdir': gq_helpdir,
        'gq_htmldir': gq_htmldir,
        'gq_localedir': gq_localedir,
        }, section: 'Directories')

# Create the define constants used in the sources. Set via config.h.in
conf_data = configuration_data()
conf_data.set('DEBUG', debug)
conf_data.set('SHOW_ALL_DEPRECATED_WARNINGS', get_option('all_deprecated_warnings'))

conf_data.set('FD_VERBOSE_DEBUG', 0)
if get_option('fd_verbose_debug').allowed()
    conf_data.set('FD_VERBOSE_DEBUG', 1)
    if conf_data.get('DEBUG', false) == false
        message('fd_verbose_debug force-enabling debug')
        conf_data.set('DEBUG', true)
    endif
endif

# Filesystem timestamp precision differs between Unix platforms.
conf_data.set('HAVE_STAT_TIM', (cc.has_member('struct stat', 'st_mtim.tv_nsec', prefix : '#include <sys/stat.h>') and cc.has_member('struct stat', 'st_ctim.tv_nsec', prefix : '#include <sys/stat.h>')) ? 1 : 0)
conf_data.set('HAVE_STAT_TIMESPEC', (cc.has_member('struct stat', 'st_mtimespec.tv_nsec', prefix : '#include <sys/stat.h>') and cc.has_member('struct stat', 'st_ctimespec.tv_nsec', prefix : '#include <sys/stat.h>')) ? 1 : 0)

# Detect if mntent.h is available
conf_data.set('HAVE_MNTENT_H', 0)
if cc.has_header('mntent.h')
    conf_data.set('HAVE_MNTENT_H', 1)
endif

# Required only for seg. fault stacktrace and backtrace debugging
conf_data.set('HAVE_EXECINFO_H', 0)
option = get_option('execinfo')
libexecinfo_dep = []
if not option.disabled()
    result = cc.check_header('execinfo.h')
    if result
        # Include unconditionally dependency for NetBSD.
        libexecinfo_dep = cc.find_library('execinfo', required : false)
        conf_data.set('HAVE_EXECINFO_H', 1)
        summary({'execinfo' : ['stacktrace supported:', true]}, section : 'Debugging', bool_yn : true)
    else
        summary({'execinfo' : ['stacktrace supported:', false]}, section : 'Debugging', bool_yn : true)
    endif
else
    summary({'execinfo' : ['stacktrace supported:', false]}, section : 'Debugging', bool_yn : true)
endif

# For unoptimized debugging, run 'meson setup --buildtype=debug build'.
buildtype = get_option('buildtype')
summary({'buildtype' : buildtype}, section : 'Debugging')

conf_data.set('ENABLE_UNIT_TESTS', 0)
option = get_option('unit_tests')
if not option.disabled()
    conf_data.set('ENABLE_UNIT_TESTS', 1)
    # Summary is handled below, where the test() itself is defined.
endif

conf_data.set('HAVE_ARCHIVE', 0)
libarchive_dep = []
req_version = '>=3.4.0'
option = get_option('archive')
if not option.disabled()
    libarchive_dep = dependency('libarchive', version : req_version, required : get_option('archive'))
    if libarchive_dep.found()
        conf_data.set('HAVE_ARCHIVE', 1)
        summary({'archive' : ['archive files e.g. .zip supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'archive' : ['libarchive ' + req_version + ' not found - archive files e.g. .zip supported::', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'archive' : ['disabled - archive files e.g. .zip supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_LCMS', 0)
lcms_dep = []
req_version = '>=2.0'
option = get_option('cms')
if not option.disabled()
    lcms_dep = dependency('lcms2', version : req_version, required : get_option('cms'))
    if lcms_dep.found()
        conf_data.set('HAVE_LCMS', 1)
        summary({'cms' : ['color management supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'cms' : ['lcms2' + req_version + ' not found - color management supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'cms' : ['disabled - color management supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_DJVU', 0)
ddjvuapi_dep = []
req_version = '>=2.5.27'
option = get_option('djvu')
if not option.disabled()
    ddjvuapi_dep = dependency('ddjvuapi', version : req_version, required : get_option('djvu'))
    if ddjvuapi_dep.found()
        conf_data.set('HAVE_DJVU', 1)
        summary({'djvu' : ['djvu files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'djvu' : ['ddjvuapi ' + req_version + ' not found - djvu files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'djvu' : ['disabled - djvu files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

# Required only for seg. fault stacktrace and backtrace debugging
conf_data.set('HAVE_EXECINFO_H', 0)
option = get_option('execinfo')
if not option.disabled()
    result = cc.check_header('execinfo.h')
    if result
        conf_data.set('HAVE_EXECINFO_H', 1)
        summary({'execinfo' : ['stacktrace supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'execinfo' : ['stacktrace supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'execinfo' : ['stacktrace supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_EXIV2', 0)
exiv2_dep = []
req_version = '>=0.18'
option = get_option('exiv2')
if not option.disabled()
    exiv2_dep = dependency('exiv2', version : req_version, required : get_option('exiv2'))
    if exiv2_dep.found()
        conf_data.set('HAVE_EXIV2', 1)
        summary({'exiv2' : ['image metadata processed by exiv2:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'exiv2' : ['exiv2 ' + req_version + ' not found - image data not processed by exiv2:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'exiv2' : ['disabled - image data processed by exiv2:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_EXR', 0)
exr_dep = []
req_version_exr = '>=3.0.0'
imath_dep = []
req_version_imath = '>=3.0.0'
option = get_option('exr')
if not option.disabled()
    exr_dep = dependency('OpenEXR', version : req_version_exr, required : get_option('exr'))
    if exr_dep.found()
        imath_dep = dependency('Imath', version : req_version_imath, required : get_option('exr'))
        if imath_dep.found()
            conf_data.set('HAVE_EXR', 1)
            summary({'exr' : ['exr files supported:', true]}, section : 'Configuration', bool_yn : true)
        else
            summary({'exr' : ['imath ' + req_version_imath + ' not found - exr files supported:', false]}, section : 'Configuration', bool_yn : true)
        endif
    else
        summary({'exr' : ['exr ' + req_version_exr + ' not found - exr files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'exr' : ['disabled - exr files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_FITS', 0)
fits_dep = []
option = get_option('fits')
if not option.disabled()
    fits_dep = dependency('cfitsio', required: get_option('fits'))
    if fits_dep.found()
		conf_data.set('HAVE_FITS', 1)
		summary({'fits' : ['fits files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'fits' : ['libcfitsio not found - fits files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'fits' : ['disabled - fits files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

shumate_dep = []

conf_data.set('HAVE_LIBSHUMATE', 0)
req_version_shumate = '>=1.5.0'
option = get_option('gps_map')
if not option.disabled()
    shumate_dep = dependency('shumate-1.0', version : req_version_shumate, required : get_option('gps_map'))
    if shumate_dep.found()
        conf_data.set('HAVE_LIBSHUMATE', 1)
        summary({'gps_map' : ['GPS map displayed', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'gps_map' : ['shumate-1.0 ' + req_version_shumate + ' not found - GPS map displayed:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'gps_map' : ['disabled - GPS map displayed:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_HEIF', 0)
libheif_dep = []
req_version = '>=1.3.2'
option = get_option('heif')
if not option.disabled()
    libheif_dep = dependency('libheif', version : req_version, required : get_option('heif'))
    if libheif_dep.found()
        conf_data.set('HAVE_HEIF', 1)
        summary({'heif' : ['heif files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'heif' : ['libheif ' + req_version + ' not found - heif files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'heif' : ['disabled - heif files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_J2K', 0)
libopenjp2_dep = []
req_version = '>=2.3.0'
option = get_option('j2k')
if not option.disabled()
    libopenjp2_dep = dependency('libopenjp2', version : req_version, required : get_option('j2k'))
    if libopenjp2_dep.found()
        conf_data.set('HAVE_J2K', 1)
        summary({'j2k' : ['j2k files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'j2k' : ['libopenjp2 ' + req_version + ' not found - j2k files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'j2k' : ['disabled - j2k files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_JPEG', 0)
libjpeg_dep = []
option = get_option('jpeg')
if not option.disabled()
    libjpeg_dep = dependency('libjpeg', required : get_option('jpeg'))
    if libjpeg_dep.found()
        if cc.has_function('jpeg_destroy_decompress', dependencies : libjpeg_dep)
            conf_data.set('HAVE_JPEG', 1)
            summary({'jpeg' : ['jpeg files supported:', true]}, section : 'Configuration', bool_yn : true)
        else
            summary({'jpeg' : ['jpeg_destroy_decompress not found - jpeg files supported:', false]}, section : 'Configuration', bool_yn : true)
        endif
    else
        summary({'jpeg' : ['libjpeg: not found', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'jpeg' : ['disabled - jpeg files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_JPEGXL', 0)
libjxl_dep = []
req_version = '>=0.3.7'
option = get_option('jpegxl')
if not option.disabled()
    libjxl_dep = dependency('libjxl', version : req_version, required : get_option('jpegxl'))
    if libjxl_dep.found()
        conf_data.set('HAVE_JPEGXL', 1)
        summary({'jpegxl' : ['jpegxl files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'jpegxl' : ['libjxl ' + req_version + ' not found - jpegxl files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'jpegxl' : ['disabled - jpegxl files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_RAW', 0)
libraw_dep = []
req_version = '>=0.20'
option = get_option('libraw')
if not option.disabled()
    libraw_dep = dependency('libraw', version : req_version, required : get_option('libraw'))
    if libraw_dep.found()
        conf_data.set('HAVE_RAW', 1)
        summary({'libraw' : ['.cr3 files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'libraw' : ['libraw ' + req_version + ' not found - .cr3 files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'libraw' : ['disabled - .cr3 files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_LUA', 0)
lua_dep = []
req_version = '>=5.3'
option = get_option('lua')
if not option.disabled()
    lua_dep = dependency('lua', 'lua5.3', 'lua-5.3', 'lua53', version: req_version, required: get_option('lua'))
    if lua_dep.found()
        conf_data.set('HAVE_LUA', 1)
        summary({'lua' : ['lua supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'lua' : ['lua ' + req_version + ' not found - lua supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'lua' : ['disabled - lua supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_NPY', 0)
option = get_option('npy')
if not option.disabled()
    conf_data.set('HAVE_NPY', 1)
    summary({'npy' : ['npy supported:', true]}, section : 'Configuration', bool_yn : true)
else
    summary({'npy' : ['npy supported:', false]}, section : 'Configuration', bool_yn : true)
endif

# Install standard documents
option = get_option('pandoc')
if not option.disabled()
    pandoc = find_program('pandoc', required : false)
    if pandoc.found()
        readme_html = custom_target(
            'README.html',
            input: 'README.md',
            output: 'README.html',
            command: [pandoc, '@INPUT@', '-o', '@OUTPUT@'],
            install: true,
            install_dir: helpdir)

        summary({'README' : ['README.html created:', true]}, section : 'Documentation', bool_yn : true)
    else
        summary({'README' : ['pandoc not found - README.html created:', false]}, section : 'Documentation', bool_yn : true)
    endif
else
    summary({'pandoc' : ['disabled - README.html created:', false]}, section : 'Documentation', bool_yn : true)
endif
install_data('README.md', 'INSTALL.md', 'COPYING', install_dir : helpdir)

conf_data.set('HAVE_PDF', 0)
poppler_glib_dep = []
req_version = '>=0.62'
option = get_option('pdf')
if not option.disabled()
    poppler_glib_dep = dependency('poppler-glib', version : req_version, required : get_option('pdf'))
    if poppler_glib_dep.found()
        conf_data.set('HAVE_PDF', 1)
        summary({'pdf'  : ['pdf files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'pdf' : ['poppler-glib ' + req_version + ' not found - pdf files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'pdf' : ['disabled - pdf files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_SPELL', 0)
spelling_dep = []
option = get_option('spell')
if not option.disabled()
    spelling_dep = dependency('libspelling-1', required: get_option('spell'))
    if spelling_dep.found()
        conf_data.set('HAVE_SPELL', 1)
        summary({'spell' : ['spelling checks enabled', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'spell' : ['libspelling-1 not found - spelling checks enabled', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'spell' : ['disabled - spelling checks enabled', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_TIFF', 0)
tiff_dep = []
option = get_option('tiff')
if not option.disabled()
    tiff_dep = dependency('libtiff-4', required: get_option('tiff'))
    if tiff_dep.found()
        if cc.has_function('TIFFClientOpen', dependencies : tiff_dep)
            conf_data.set('HAVE_TIFF', 1)
            summary({'tiff' : ['tiff files supported:', true]}, section : 'Configuration', bool_yn : true)
        else
            summary({'tiff' : ['TIFFClientOpen not found - tiff files supported:', false]}, section : 'Configuration', bool_yn : true)
        endif
    else
        summary({'tiff' : ['libtiff not found - tiff files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'tiff' : ['disabled - tiff files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_VIDEO_METADATA', 0)
libavformat_dep = []
libavutil_dep = []
option = get_option('videometadata')
if not option.disabled() and conf_data.get('HAVE_EXIV2') == 1
    libavformat_dep = dependency('libavformat', required : option)
    libavutil_dep = dependency('libavutil', required : option)
    if libavformat_dep.found() and libavutil_dep.found()
        conf_data.set('HAVE_VIDEO_METADATA', 1)
    endif
elif option.enabled()
    error('Video metadata requires Exiv2')
endif
summary({'videometadata' : ['video GPS metadata supported:', conf_data.get('HAVE_VIDEO_METADATA') == 1]}, section : 'Configuration', bool_yn : true)

conf_data.set('HAVE_FFMPEGTHUMBNAILER', 0)
conf_data.set('HAVE_FFMPEGTHUMBNAILER_METADATA', 0)
conf_data.set('HAVE_FFMPEGTHUMBNAILER_RGB', 0)
conf_data.set('HAVE_FFMPEGTHUMBNAILER_WH', 0)
libffmpegthumbnailer_dep = []
req_version = '>=2.1.0'
option = get_option('videothumbnailer')
if not option.disabled()
    libffmpegthumbnailer_dep = dependency('libffmpegthumbnailer',
        version : req_version,
        required : get_option('videothumbnailer'))

    if libffmpegthumbnailer_dep.found()
        conf_data.set('HAVE_FFMPEGTHUMBNAILER', 1)
        summary({'videothumbnailer' : ['thumbnails of video files supported:', true]}, section : 'Configuration', bool_yn : true)

        result = cc.has_member('struct video_thumbnailer_struct', 'prefer_embedded_metadata', prefix : '#include <libffmpegthumbnailer/videothumbnailerc.h>')
        if result
            conf_data.set('HAVE_FFMPEGTHUMBNAILER_METADATA', 1)
        endif
        summary({'fmpegthumbnailer_metadata' : ['fmpegthumbnailer_metadata found:', result]}, section : 'Thumbnailer', bool_yn : true)

        result = cc.has_member('struct image_data_struct', 'image_data_width', prefix : '#include <libffmpegthumbnailer/videothumbnailerc.h>' )
        if result
            conf_data.set('HAVE_FFMPEGTHUMBNAILER_RGB', 1)
        endif
        summary({'fmpegthumbnailer_rgb' : ['fmpegthumbnailer_rgb found:', result]}, section : 'Thumbnailer', bool_yn : true)

        result = cc.has_function('video_thumbnailer_set_size', dependencies : libffmpegthumbnailer_dep)
        if result
            conf_data.set('HAVE_FFMPEGTHUMBNAILER_WH', 1)
        endif
        summary({'fmpegthumbnailer_set_size' : ['fmpegthumbnailer_set_size found:', result]}, section : 'Thumbnailer', bool_yn : true)
    else
        summary({'videothumbnailer' : ['libvideothumbnailer ' + req_version + ' not found - thumbnails of video files supported', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'videothumbnailer' : ['disabled -thumbnails of video files supported', false]}, section : 'Configuration', bool_yn : true)
endif

conf_data.set('HAVE_WEBP', 0)
libwebp_dep = []
libwebpdemux_dep = []
req_version = '>=0.6.1'
option = get_option('webp')
if not option.disabled()
    libwebp_dep = dependency('libwebp', version : req_version, required : get_option('webp'))
    libwebpdemux_dep = dependency('libwebpdemux', version : req_version, required : get_option('webp'))
    if libwebp_dep.found() and libwebpdemux_dep.found()
        conf_data.set('HAVE_WEBP', 1)
        summary({'webp' : ['webp files supported:', true]}, section : 'Configuration', bool_yn : true)
    else
        summary({'webp' : ['libwebp or libwebpdemux ' + req_version + ' not found - webp files supported:', false]}, section : 'Configuration', bool_yn : true)
    endif
else
    summary({'webp' : ['disabled - webp files supported:', false]}, section : 'Configuration', bool_yn : true)
endif

# Check for nl_langinfo and _NL_TIME_FIRST_WEEKDAY
conf_data.set('HAVE__NL_TIME_FIRST_WEEKDAY', 0)
code = '''#include <langinfo.h>
#include<stdio.h>
int main (int argc, char ** argv) {
    char *c;
    c =  nl_langinfo(_NL_TIME_FIRST_WEEKDAY);
    return 0;
}'''
if cc.links(code, name : 'nl_langinfo and _NL_TIME_FIRST_WEEKDAY')
    conf_data.set('HAVE__NL_TIME_FIRST_WEEKDAY', 1)
    summary({'nl_langinfo' : ['first weekday depends on locale:', true]}, section : 'Documentation', bool_yn : true)
else
    summary({'nl_langinfo' : ['nl_langinfo not found - first weekday depends on locale:', false, 'first weekday defaults to Monday']}, section : 'Documentation', bool_yn : true)
endif

conf_data.set_quoted('GETTEXT_PACKAGE', meson.project_name())
conf_data.set_quoted('GQ_APPDIR', gq_appdir)
conf_data.set_quoted('GQ_BINDIR', gq_bindir)
conf_data.set_quoted('GQ_HELPDIR', gq_helpdir)
conf_data.set_quoted('GQ_HTMLDIR', gq_htmldir)
conf_data.set_quoted('GQ_LOCALEDIR', gq_localedir)

conf_data.set_quoted('PACKAGE', meson.project_name())
conf_data.set_quoted('PACKAGE_NAME', meson.project_name())
conf_data.set_quoted('PACKAGE_STRING', meson.project_version())
conf_data.set_quoted('PACKAGE_TARNAME', meson.project_name())
conf_data.set_quoted('PACKAGE_VERSION', meson.project_version())
conf_data.set_quoted('VERSION', meson.project_version())
conf_data.set_quoted('GQ_BUILD_TYPE', get_option('buildtype'))

configure_file(input : 'config.h.in',
               output : 'config.h',
               encoding : 'UTF-8',
               configuration : conf_data)

# Process subdirs before the sources
subdir('po')

conditional_unit_test_deps = []
if conf_data.get('ENABLE_UNIT_TESTS', 0) == 1
    system_gtest_dep = dependency('gtest', main : false, required : false)
    system_gmock_dep = dependency('gmock', required : false)
    if system_gtest_dep.found() and system_gmock_dep.found()
        conditional_unit_test_deps += system_gtest_dep
        conditional_unit_test_deps += system_gmock_dep
    else
        # Use the subproject gtest as a fallback.
        gtest_subproj = subproject('gtest')
        conditional_unit_test_deps += gtest_subproj.get_variable('gtest_dep')
        conditional_unit_test_deps += gtest_subproj.get_variable('gmock_dep')
    endif
endif

# Generate css, icons and ui files
subdir('data')
subdir('tools')

if conf_data.get('ENABLE_UNIT_TESTS', 0) == 1
    subdir('tests')
endif

# Generate the executable
subdir('src')

subdir('build-aux')

# Generate the help files
subdir('doc')

geeqie_icon = join_paths(meson.project_source_root(), 'data', 'icons', 'geeqie.svg')
install_data(geeqie_icon, install_dir : icondir)

i18n.merge_file(
    input : 'data/org.geeqie.Geeqie.desktop.in',
    output : 'org.geeqie.Geeqie.desktop',
    type : 'desktop',
    po_dir : podir,
    install : true,
    install_dir : join_paths(datadir, 'applications'))

i18n.merge_file(
    input : 'data/org.geeqie.Geeqie.metainfo.xml.in',
    output : 'org.geeqie.Geeqie.metainfo.xml',
    type : 'xml',
    po_dir : podir,
    install : true,
    install_dir : appstreamdir)

geeqie_spec_in = join_paths(packagingdir, 'rpm', 'geeqie.spec.in')
configure_file(input: geeqie_spec_in, output: 'geeqie.spec', configuration: conf_data)

isolate_test_sh = find_program('isolate-test.sh', dirs : buildauxdir, required : true)

# Basic test of the executable
xvfb = find_program('xvfb-run', required : false)
if xvfb.found()
    test_cmd = [xvfb.full_path(), '--auto-servernum', geeqie_exe.full_path(), '--version']
    test('Basic test', isolate_test_sh, args: test_cmd, timeout: 100, suite: 'functional')
    summary({'xvfb' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'xvfb' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# The tests are run on GitHub with all options disabled, and then
# Image tests use option unit_tests as a flag so that normal users do not
# download the test image database.

# Image checks
unit_tests_enabled = get_option('unit_tests').allowed()
have_xvfb = xvfb.found()
should_run_image_tests = unit_tests_enabled and have_xvfb

# Download test images
if should_run_image_tests
    # Download test images
    get_test_images_sh = find_program('get-test-images.sh', dirs : buildauxdir, required : true)
    image_test_py = find_program('image-test.py', dirs : buildauxdir, required : true)

    test_image_parent_dir = join_paths(meson.current_build_dir(), 'test-images.p')
    test_image_dir = join_paths(test_image_parent_dir, 'images')

    message('Downloading test images')
    _sources_list = run_command(get_test_images_sh, test_image_parent_dir,  'https://github.com/BestImageViewer/geeqie-test-images.git', check: true)
    test_image_sources = _sources_list.stdout().strip().split('\n')
endif

# Run image checks
if should_run_image_tests
    foreach image : test_image_sources
        path_array = image.split('/')
        image_name = path_array[-1]

        should_fail = image_name.startswith('fail')
        test_cmd = [image_test_py.full_path(), geeqie_exe.full_path(), image]
        test('Image_ ' + image_name, isolate_test_sh, args: test_cmd, should_fail : should_fail, timeout: 100, suite: ['functional', 'image'])

    endforeach
    summary({'Image tests' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Image tests' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# FileData refcounting test
if should_run_image_tests and fd_verbose_debug.allowed()
    fd_refcount_test_py = find_program('fd-refcount-test.py', dirs : buildauxdir, required : true)
    test_cmd = [fd_refcount_test_py.full_path(), geeqie_exe.full_path(), test_image_dir]
    test('FileData refcount test', isolate_test_sh, args: test_cmd, timeout: 100, suite: ['functional', 'image', 'filedata'])
    summary({'FileData refcount test' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'FileData refcount test' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Pan-view test
if should_run_image_tests
    trigger_panview_test_py = find_program('trigger-panview-test.py', dirs : buildauxdir, required : true)
    test_cmd = [trigger_panview_test_py.full_path(), geeqie_exe.full_path(), test_image_dir]
    test('Pan-view execution test', isolate_test_sh, args: test_cmd, timeout: 100, suite: ['functional', 'image'])
    summary({'Pan-view execution test' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Pan-view execution test' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Icon naming checks
icon_naming_python = find_program('python3', required : true)
test('Image test harness', icon_naming_python,
     args : [buildauxdir / 'test-image-test.py'],
     timeout : 30, suite : 'functional')
test('Symlink plugin', icon_naming_python,
     args : [buildauxdir / 'test-symlink-plugin.py', meson.project_source_root() / 'data/plugins/symlink/geeqie-symlink'],
     timeout : 30, suite : 'functional')
test('JPEG rotation', icon_naming_python,
     args : [buildauxdir / 'test-jpeg-rotation.py', meson.project_source_root() / 'data/plugins/rotate/geeqie-rotate'],
     timeout : 100, suite : 'functional')
test('Icon naming', icon_naming_python,
     args : [files('build-aux/icon-naming-check.py'), meson.current_source_dir()],
     timeout : 30, suite : 'analysis')

# Code correctness checks
test('GTK compatibility includes', icon_naming_python,
     args : [files('build-aux/check-gtk-compat.py'), meson.project_source_root()],
     timeout : 30, suite : 'analysis')
test('GTK compatibility checker tests', icon_naming_python,
     args : [files('build-aux/test-gtk-compat.py')],
     timeout : 30, suite : 'analysis')
test('Configuration from diagnostic report', icon_naming_python,
     args : [files('build-aux/test-config-from-report.py')],
     timeout : 30, suite : 'functional')
test('Hang report helper', icon_naming_python,
     args : [files('build-aux/test-hang-report.py')],
     timeout : 30, suite : 'functional')
test('Darktable sidebar metadata', icon_naming_python,
     args : [files('build-aux/test-darktable-info.py')],
     timeout : 30, suite : 'functional')
test('RawTherapee sidebar metadata', icon_naming_python,
     args : [files('build-aux/test-rawtherapee-info.py')],
     timeout : 30, suite : 'functional')
test('ART sidebar metadata', icon_naming_python,
     args : [files('build-aux/test-art-info.py')],
     timeout : 30, suite : 'functional')
test('Diagnostic schema consistency', icon_naming_python,
     args : [files('build-aux/check-diagnostic-schema.py'), meson.project_source_root()],
     timeout : 30, suite : 'analysis')
test('Diagnostic schema checker tests', icon_naming_python,
     args : [files('build-aux/test-diagnostic-schema.py')],
     timeout : 30, suite : 'analysis')

clang_tidy_exe = find_program('clang-tidy', required : false)
if running_from_git and clang_tidy_exe.found()
    git_exe = find_program('git', required : true)

    foreach source_file : code_sources
        if fs.name(source_file).endswith('.cc')
            source_file_name = fs.name(source_file)
            config_file = join_paths(meson.project_source_root(), '.clang-tidy')

            test('Code Correctness_ ' + source_file_name, clang_tidy_exe, args : ['-p', './build', '-quiet', '--config-file', config_file,  source_file], timeout : 100, suite : 'analysis')
        endif
    endforeach

    summary({'Code Correctness' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Code Correctness' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Single value enum checks
enum_check_sh = find_program('enum-check.sh', dirs : buildauxdir, required : true)
if enum_check_sh.found()
    foreach source_file : code_sources
        source_file_name = fs.name(source_file)
        test('Single Value enum_ ' + source_file_name, enum_check_sh, args : [source_file], timeout : 100, suite : 'analysis')
    endforeach

    summary({'Single Value enum' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Single Value enum' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Debug statement checks
debug_check_sh = find_program('debug-check.sh', dirs : buildauxdir, required : true)
if debug_check_sh.found()
    foreach source_file : code_sources
        source_file_name = fs.name(source_file)
        if (source_file_name != 'debug.h')
            test('Debug Statements_ ' + source_file_name, debug_check_sh, args : [source_file], timeout : 100, suite : 'analysis')
        endif
    endforeach

    summary({'Debug Statements' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Debug Statements' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Temporary comments checks
tmp_comments_check_sh = find_program('temporary-comments-check.sh', dirs : buildauxdir, required : true)
if tmp_comments_check_sh.found()
    foreach source_file : code_sources
        source_file_name = fs.name(source_file)
        if (source_file_name != 'debug.h')
            test('Temporary Comments_ ' + source_file_name, tmp_comments_check_sh, args : [source_file], timeout : 100, suite : 'analysis')
        endif
    endforeach

    summary({'Temporary Comments' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Temporary Comments' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Boolean comparison checks
boolean_comparison_check_awk = find_program('boolean-comparison-check.awk', dirs : buildauxdir, required : true)
if boolean_comparison_check_awk.found()
    foreach source_file : code_sources
        source_file_name = fs.name(source_file)
        if (source_file_name != 'debug.h')
            test('Boolean Comparison_ ' + source_file_name, boolean_comparison_check_awk, args : [source_file], timeout : 100, suite : 'analysis')
        endif
    endforeach

    summary({'Boolean Comparison' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Boolean Comparison' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Untranslated text checks
untranslated_text_sh = find_program('untranslated-text.sh', dirs : buildauxdir, required : true)
if untranslated_text_sh.found()
    test('Untranslated text checker', icon_naming_python,
         args : [buildauxdir / 'test-untranslated-text.py'], suite : 'analysis')
     foreach source_file : code_sources
        if fs.name(source_file).endswith('.cc')
            source_file_name = fs.name(source_file)
            test('Untranslated Text_ ' + source_file_name, untranslated_text_sh, args : [source_file], timeout : 200, suite : 'analysis')
        endif
    endforeach

    summary({'Untranslated Text' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Untranslated Text' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Lua test
if get_option('lua').allowed() and lua_dep.found() and xvfb.found()
    lua_test_sh = find_program('lua-test.sh', dirs : buildauxdir, required : true)
    test('Lua test', isolate_test_sh, args: [lua_test_sh.full_path(), geeqie_exe.full_path()], timeout: 100, suite : 'analysis')

    summary({'lua' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'lua' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Release preparation test
release_test_python = find_program('python3', required : true)
test('Windows installer help selection', release_test_python,
     args: [join_paths(buildauxdir, 'test-windows-help.py')], suite: 'functional')
test('HTML help replacement recovery', release_test_python,
     args: [join_paths(buildauxdir, 'test-help-recovery.py')], suite: 'functional')
if conf_data.get('HAVE_LUA') == 1 and find_program('yelp-build', required: false).found()
    test('HTML help dependency configuration', release_test_python,
         args: [join_paths(buildauxdir, 'test-help-configuration.py')], timeout: 90, suite: 'functional')
endif
if find_program('yelp-build', required: false).found() and find_program('doxygen', required: false).found()
    test('Installed HTML manuals', release_test_python,
         args: [join_paths(buildauxdir, 'test-help.py')], timeout: 90, suite: 'functional')
    test('Prebuilt HTML manual installation', release_test_python,
         args: [join_paths(buildauxdir, 'test-prebuilt-help.py')], timeout: 90, suite: 'functional')
endif
release_test_git = find_program('git', required : false)
if release_test_git.found()
    test('Release preparation', release_test_python,
         args : [join_paths(buildauxdir, 'new-release-test.py'), meson.current_source_dir()],
         timeout : 100, suite : 'functional')
    test('AppImage release preparation', release_test_python,
         args : [join_paths(buildauxdir, 'new-release-appimages-test.py'), meson.current_source_dir()],
         timeout : 100, suite : 'functional')
    test('Doxygen generation', release_test_python,
         args : [join_paths(buildauxdir, 'test-doxygen.py')],
         timeout : 100, suite : 'functional')
    doxygen_check_exe = find_program('doxygen', required : false)
    if running_from_git and doxygen_check_exe.found()
        test('Doxygen comments', release_test_python,
             args : [join_paths(meson.project_source_root(), 'tools', 'doxygen.py'),
                     '--check', join_paths(meson.project_build_root(), 'doxygen-check')],
             workdir : meson.project_source_root(), timeout : 180, suite : 'analysis')
    endif
endif

# Ancillary files test
test_ancillary_files_sh = find_program('test-ancillary-files.sh', dirs : buildauxdir, required : true)
# The combined validators spawn many tools and need predictable resources.
test('Ancillary files', test_ancillary_files_sh, args: [meson.current_source_dir()],
     is_parallel: false, timeout: 180, suite : 'analysis')

summary({'Ancillary files' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)

# Headless completion export is also available without Xvfb.
test('Bash completion export', release_test_python,
    args: [join_paths(buildauxdir, 'test-bash-completion-export.py'), geeqie_exe.full_path(),
           join_paths(meson.project_source_root(), 'data', 'completions', 'geeqie')],
    timeout: 30, suite: 'functional')

# Bash completions test
if xvfb.found()
    bash_completions_test_sh = find_program('test-bash-completions.sh', dirs : buildauxdir, required : true)
    completions_file = join_paths(meson.project_source_root(), 'data', 'completions', 'geeqie')
    test('Bash completions test', isolate_test_sh, args: [bash_completions_test_sh.full_path(), geeqie_exe.full_path(), completions_file], timeout: 100, suite : 'analysis')

    summary({'Bash completions' : ['Test runs:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'Bash completions' : ['Test runs:', false]}, section : 'Testing', bool_yn : true)
endif

# Unit tests
if unit_tests_enabled
    # Autosave and cancellation tests include real waits; allow time on busy runners.
    test('Unit tests', isolate_test_sh, args: [geeqie_exe.full_path(), '--run-unit-tests'], timeout: 120, suite : 'unit')
    summary({'unit_tests' : ['Tests run:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'unit_tests' : ['Tests run:', false]}, section : 'Testing', bool_yn : true)
endif

# Integration tests (combined with unit test suite, but require X)
if unit_tests_enabled and xvfb.found()
    test_args = [xvfb.full_path(), '--auto-servernum', geeqie_exe.full_path(), '--run-unit-tests']
    # The full GUI suite needs extra time on debug builds and software renderers.
    test('Integration tests', isolate_test_sh, args: test_args, timeout: 900, suite : 'integration')
    zoom_test_filter = '--gtest_filter=RendererTiles.FirstZoomStepFromFitUsesPhysicalScale:RendererTiles.SurfaceScaleNotificationUpdatesRendererAndDisconnectsOnUnrealize:RendererTiles.FillZoomUsesPhysicalScale'
    hidpi_test_args = [xvfb.full_path(), '--auto-servernum', find_program('env').full_path(),
                      'GDK_SCALE=2', geeqie_exe.full_path(), '--run-unit-tests', zoom_test_filter]
    test('HiDPI zoom tests', isolate_test_sh, args: hidpi_test_args, timeout: 30, suite : 'integration')
    osd_hidpi_test_args = [xvfb.full_path(), '--auto-servernum', find_program('env').full_path(),
                          'GDK_SCALE=2', geeqie_exe.full_path(), '--run-unit-tests', '--gtest_filter=OsdWrapping.*']
    test('HiDPI OSD wrapping tests', isolate_test_sh, args: osd_hidpi_test_args, timeout: 60, suite : 'integration')
    summary({'integration_tests' : ['Tests run:', true]}, section : 'Testing', bool_yn : true)
else
    summary({'integration_tests' : ['Tests run:', false]}, section : 'Testing', bool_yn : true)
endif
