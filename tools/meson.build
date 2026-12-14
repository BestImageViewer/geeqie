# SPDX-License-Identifier: GPL-2.0-or-later

# Display scripts use the existing system-wide Lua lookup in gq_bindir.
darktable_python = find_program('python3', required : false)
if conf_data.get('HAVE_LUA', 0) == 1 and darktable_python.found()
    install_data('darktable-status.lua', 'darktable-info.py', 'darktable-sidebar.xml',
                 install_dir : gq_bindir)
    foreach field : ['rating', 'labels', 'tags', 'hierarchical-tags', 'modules',
                     'history-length', 'version', 'imported', 'changed', 'exported', 'printed']
        install_symlink('darktable-' + field + '.lua',
                        pointing_to : 'darktable-status.lua', install_dir : gq_bindir)
    endforeach
endif
