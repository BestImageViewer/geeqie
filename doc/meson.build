# SPDX-License-Identifier: GPL-2.0-or-later

guideindex_xml = files('docbook/GuideIndex.xml')
# Keep these lists current when adding help chapters or graphics.
# XInclude and image references are not discovered automatically by Ninja.
help_sources = files(
    'docbook/CommandLineOptions.xml',
    'docbook/GuideCollections.xml',
    'docbook/GuideColorManagement.xml',
    'docbook/GuideCredits.xml',
    'docbook/GuideFaq.xml',
    'docbook/GuideGnuFdl.xml',
    'docbook/GuideImageManagement.xml',
    'docbook/GuideImageManagementCopyMove.xml',
    'docbook/GuideImageManagementDelete.xml',
    'docbook/GuideImageManagementPlugins.xml',
    'docbook/GuideImageManagementRename.xml',
    'docbook/GuideImageMarks.xml',
    'docbook/GuideImagePresentation.xml',
    'docbook/GuideImagePresentationFullscreen.xml',
    'docbook/GuideImagePresentationSlideshow.xml',
    'docbook/GuideImageSearch.xml',
    'docbook/GuideImageSearchFindingDuplicates.xml',
    'docbook/GuideImageSearchSearch.xml',
    'docbook/GuideIndex.xml',
    'docbook/GuideIntroduction.xml',
    'docbook/GuideLicence.xml',
    'docbook/GuideMainWindow.xml',
    'docbook/GuideMainWindowFilePane.xml',
    'docbook/GuideMainWindowFolderPane.xml',
    'docbook/GuideMainWindowImagePane.xml',
    'docbook/GuideMainWindowLayout.xml',
    'docbook/GuideMainWindowMenus.xml',
    'docbook/GuideMainWindowNavigation.xml',
    'docbook/GuideMainWindowStatusBar.xml',
    'docbook/GuideOptionsAdditional.xml',
    'docbook/GuideOptionsAdvanced.xml',
    'docbook/GuideOptionsBehavior.xml',
    'docbook/GuideOptionsColor.xml',
    'docbook/GuideOptionsFiltering.xml',
    'docbook/GuideOptionsGeneral.xml',
    'docbook/GuideOptionsHidden.xml',
    'docbook/GuideOptionsImage.xml',
    'docbook/GuideOptionsKeyboard.xml',
    'docbook/GuideOptionsKeywords.xml',
    'docbook/GuideOptionsLayout.xml',
    'docbook/GuideOptionsMain.xml',
    'docbook/GuideOptionsMetadata.xml',
    'docbook/GuideOptionsOSD.xml',
    'docbook/GuideOptionsStereo.xml',
    'docbook/GuideOptionsToolbar.xml',
    'docbook/GuideOptionsWindow.xml',
    'docbook/GuideOtherSoftware.xml',
    'docbook/GuideOtherWindows.xml',
    'docbook/GuideOtherWindowsExif.xml',
    'docbook/GuideOtherWindowsImageWindow.xml',
    'docbook/GuideOtherWindowsPanView.xml',
    'docbook/GuidePluginsConfig.xml',
    'docbook/GuidePrinting.xml',
    'docbook/GuideReference.xml',
    'docbook/GuideReferenceCollectionFiles.xml',
    'docbook/GuideReferenceCommandLine.xml',
    'docbook/GuideReferenceConfig.xml',
    'docbook/GuideReferenceDecodeLatLong.xml',
    'docbook/GuideReferenceFileDates.xml',
    'docbook/GuideReferenceLua.xml',
    'docbook/GuideReferenceLuaAPI.xml',
    'docbook/GuideReferenceManagement.xml',
    'docbook/GuideReferenceMetadata.xml',
    'docbook/GuideReferencePCRE.xml',
    'docbook/GuideReferencePixbufLoaders.xml',
    'docbook/GuideReferenceRemoteKeyboardActions.xml',
    'docbook/GuideReferenceSimilarityAlgorithms.xml',
    'docbook/GuideReferenceStandardPlugins.xml',
    'docbook/GuideReferenceStandards.xml',
    'docbook/GuideReferenceSupportedFormats.xml',
    'docbook/GuideReferenceTags.xml',
    'docbook/GuideReferenceThumbnails.xml',
    'docbook/GuideReferenceUTC.xml',
    'docbook/GuideSidebars.xml',
    'docbook/GuideSidebarsInfo.xml',
    'docbook/GuideSidebarsSortManager.xml',
)
help_graphics = files(
    'graphics/dialog-ok-apply.png',
    'graphics/document-new.png',
    'graphics/document-print.png',
    'graphics/document-save.png',
    'graphics/edit-delete.png',
    'graphics/edit-find.png',
    'graphics/files-pane.png',
    'graphics/folders-pane.png',
    'graphics/geeqie-layout.png',
    'graphics/go-down.png',
    'graphics/go-previous.png',
    'graphics/go-up.png',
    'graphics/gtk-color-picker.png',
    'graphics/gtk-edit.png',
    'graphics/gtk-select-color.png',
    'graphics/help-contents.png',
    'graphics/icon_float.png',
    'graphics/icon_thumb.png',
    'graphics/image-pane.png',
    'graphics/info-sidebar.png',
    'graphics/layout-window.png',
    'graphics/list-add.png',
    'graphics/list-remove.png',
    'graphics/location-bar.png',
    'graphics/main-menu.png',
    'graphics/main-toolbar.png',
    'graphics/media-playback-pause.png',
    'graphics/metadata-flowchart.png',
    'graphics/preferences-desktop-font.png',
    'graphics/preferences-desktop.png',
    'graphics/process-stop.png',
    'graphics/shortcuts-pane.png',
    'graphics/sort-manager.png',
    'graphics/status-bar.png',
    'graphics/status-toolbar.png',
    'graphics/stock_convert_24.png',
    'graphics/title-bar.png',
    'graphics/tools.png',
    'graphics/user-home.png',
    'graphics/view-fullscreen.png',
    'graphics/view-refresh.png',
    'graphics/window-close.png',
    'graphics/zoom-fit-best.png',
    'graphics/zoom-in.png',
    'graphics/zoom-original.png',
    'graphics/zoom-out.png',
)

with_lua = conf_data.get('HAVE_LUA') == 1
html_builder = files('../build-aux/build-help.py')
python_doc = find_program('python3')
graphicsdir = join_paths(meson.current_source_dir(), 'graphics')
variant = with_lua ? 'html' : 'html-no-lua'
prebuilt = join_paths(meson.current_source_dir(), 'prebuilt', variant)
option = get_option('yelp_build')
if not option.disabled()
    if fs.is_file(join_paths(prebuilt, 'index.html'))
        # Release archives carry both manuals, including the generated API.
        html_dir = prebuilt
    elif find_program('yelp-build', required: option).found()
        html_dir = join_paths(meson.current_build_dir(), variant)
        help_args = []
        help_deps = help_sources + help_graphics + html_builder
        if not with_lua
            help_args += ['--no-lua']
        elif find_program('doxygen', required: get_option('doxygen')).found()
            help_deps += files('../src/lua.cc', 'doxygen.conf', '../build-aux/create-doxygen-lua-api.sh')
        else
            help_args += ['--no-api']
        endif
        custom_target('help-html',
            input: guideindex_xml,
            depend_files: help_deps,
            output: 'help-html.stamp',
            command: [python_doc, html_builder, html_dir, '--stamp', '@OUTPUT@'] + help_args,
            build_by_default: true)
    endif
endif
if is_variable('html_dir')
    meson.add_install_script(find_program('../build-aux/install-html-help.sh'),
        html_dir, htmldir, install_tag: 'help')
endif
summary({'HTML help': is_variable('html_dir')}, section: 'Documentation', bool_yn: true)

# Create the help file in .pdf format with ToC in the pdf viewer sidebar
option = get_option('help_pdf')
if not option.disabled()
    xmldir =  join_paths(meson.current_source_dir(), 'docbook/')

    fop_exe = find_program('fop', required : false)
    xsltproc_exe = find_program('xsltproc', required : false)

    pdf_stylesheet = get_option('help_pdf_stylesheet')
    missing_pdf_dependencies = []
    foreach name, program : {'fop': fop_exe, 'xsltproc': xsltproc_exe}
        if not program.found()
            missing_pdf_dependencies += [name]
            message('Missing PDF help dependency:', name)
        endif
    endforeach
    if fs.is_file(pdf_stylesheet)
        message('PDF help DocBook stylesheet:', pdf_stylesheet)
    else
        missing_pdf_dependencies += ['DocBook XSL-FO stylesheet: ' + pdf_stylesheet]
        message('Missing PDF help DocBook stylesheet:', pdf_stylesheet)
    endif

    if missing_pdf_dependencies.length() == 0

        if not with_lua
            xmldir = join_paths(meson.current_build_dir(), 'docbook-no-lua')
            guideindex_xml = custom_target('PDF DocBook without Lua',
                input: guideindex_xml,
                depend_files: help_sources + html_builder,
                output: 'docbook-no-lua.stamp',
                command: [python_doc, html_builder, xmldir, '--docbook-only', '--no-lua', '--stamp', '@OUTPUT@'])
        endif
        intermediate_fo = custom_target(
            'create .fo file',
            input : guideindex_xml,
            depend_files : help_sources + files(pdf_stylesheet),
            output : 'output.fo',
            command : [xsltproc_exe, '--path', xmldir, '--stringparam', 'img.src.path',  graphicsdir, '--output', '@OUTPUT@', '--stringparam', 'paper.type', 'A4', '--stringparam', 'fop1.extensions', '1', '--xinclude', pdf_stylesheet, join_paths(xmldir, 'GuideIndex.xml')],
            )

        # FOP resolves bookmark destinations from the document's section IDs,
        # so front matter and feature-dependent pagination need no offsets.
        help_pdf = custom_target(
            'create help pdf',
            input : intermediate_fo,
            depend_files : help_graphics,
            output : 'help.pdf',
            command : [python_doc, files('../build-aux/run-fop.py'), fop_exe, '@INPUT@', '@OUTPUT@'],
            install : true,
            install_dir : helpdir,
            )

        mutool_exe = find_program('mutool', required: false)
        pdftotext_exe = find_program('pdftotext', required: false)
        if mutool_exe.found() and pdftotext_exe.found()
            test('PDF manual bookmarks', python_doc,
                args: [files('../build-aux/test-pdf-bookmarks.py'), help_pdf, mutool_exe, pdftotext_exe],
                timeout: 30, suite: 'functional')
        endif

        summary({'help_pdf' : ['Help file in pdf created:', true]}, section : 'Documentation', bool_yn : true)
    else
        if option.enabled()
            error('PDF help was explicitly enabled, but dependencies are missing: ' + ', '.join(missing_pdf_dependencies))
        endif
        summary({'help_pdf' : ['Help file in pdf created:', false]}, section : 'Documentation', bool_yn : true)
        summary({'Missing PDF help dependencies': missing_pdf_dependencies}, section : 'Documentation')
    endif
else
    summary({'help-pdf' : ['disabled - Help file in pdf created:', false]}, section : 'Documentation', bool_yn : true)
endif
