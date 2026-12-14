# SPDX-License-Identifier: GPL-2.0-or-later

# Display scripts use the existing system-wide Lua lookup in gq_bindir.
sidebar_python = find_program('python3', required : false)
if conf_data.get('HAVE_LUA', 0) == 1 and sidebar_python.found()
    install_data('darktable-status.lua', 'darktable-info.py', 'darktable-sidebar.xml',
                 install_dir : gq_bindir)
    foreach field : ['rating', 'labels', 'tags', 'hierarchical-tags', 'modules',
                     'history-length', 'version', 'imported', 'changed', 'exported', 'printed']
        install_symlink('darktable-' + field + '.lua',
                        pointing_to : 'darktable-status.lua', install_dir : gq_bindir)
    endforeach
    install_data('rawtherapee-status.lua', 'rawtherapee-info.py', 'rawtherapee-sidebar.xml',
                 install_dir : gq_bindir)
    foreach field : ['rating', 'label', 'trash', 'tags', 'version', 'exposure',
                     'white-balance', 'crop', 'resize', 'tools', 'modified']
        install_symlink('rawtherapee-' + field + '.lua',
                        pointing_to : 'rawtherapee-status.lua', install_dir : gq_bindir)
    endforeach
    install_data('art-status.lua', 'art-info.py', 'art-sidebar.xml',
                 install_dir : gq_bindir)
    foreach field : ['rating', 'label', 'trash', 'tags', 'version', 'exposure',
                     'white-balance', 'crop', 'resize', 'tools', 'modified']
        install_symlink('art-' + field + '.lua',
                        pointing_to : 'art-status.lua', install_dir : gq_bindir)
    endforeach
endif
