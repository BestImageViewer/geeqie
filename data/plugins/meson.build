# SPDX-License-Identifier: GPL-2.0-or-later

subdir('camera-import')
subdir('convert-image')
subdir('exif-datetime-to-file')
subdir('export-jpeg')
subdir('geocode-parameters')
subdir('lens')
subdir('open-with')
subdir('random-image')
# The third-party downsize helper requires separate redistribution permission.
if host_machine.system() != 'windows'
    subdir('resize-image')
endif
subdir('rotate')
subdir('symlink')
subdir('tethered-photography')

i18n.merge_file(
    input : 'org.geeqie.template.desktop.in',
    output : 'org.geeqie.template.desktop',
    type : 'desktop',
    po_dir : podir,
    install : true,
    install_dir : appdir)
