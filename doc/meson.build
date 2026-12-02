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

destdir = join_paths(meson.current_build_dir(), 'html')
graphicsdir = join_paths(meson.current_source_dir(), 'graphics')
guideindex_ln = join_paths(destdir, 'index.html')

option = get_option('yelp_build')
if not option.disabled()
    gnome_doc_tool = find_program('yelp-build', required : false)
    if gnome_doc_tool.found()
        help_html = custom_target(
            'help-html',
            input: guideindex_xml,
            depend_files: help_sources + help_graphics,
            output: 'help-html.stamp',  # Dummy stamp to track build
            command: [
                'sh', '-c',
                'mkdir -p "$2" && ' +
                gnome_doc_tool.full_path() + ' html "$1" -o "$2" -p "$3" && ln -sf GuideIndex.html "$4" && touch "$5"',
                '_',
                '@INPUT@',
                 destdir,
                 graphicsdir,
                 guideindex_ln,
                '@OUTPUT@'
                ],
            build_by_default: true,
            install: false
            )
        # The target output is a stamp; copy the generated directory at install
        # time so a clean configuration does not snapshot an empty directory.
        meson.add_install_script(
            find_program('../build-aux/install-html-help.sh'),
            destdir,
            htmldir,
            install_tag: 'help'
            )
        summary({'help': ['Help files created:', true]}, section: 'Documentation', bool_yn: true)
    else
        summary({'help' : ['yelp-build not found - Help files created:', false]}, section : 'Documentation', bool_yn : true)
    endif
else
    summary({'help' : ['disabled - Help files created:', false]}, section : 'Documentation', bool_yn : true)
endif

if running_from_git
    option = get_option('doxygen')
    if not option.disabled()
        doxygen = find_program('doxygen', required : false)
        if doxygen.found()
            srcdir = join_paths(meson.project_source_root())
            destdir = join_paths(meson.project_build_root(), 'doc', 'html', 'lua-api')
            run_command(find_program('../build-aux/create-doxygen-lua-api.sh'), srcdir, destdir, check : false)
            summary({'lua-api' : ['lua-api help file created:', true]}, section : 'Documentation', bool_yn : true)
        else
            summary({'lua-api' : ['doxygen not found - lua-api help file created:', false]}, section : 'Documentation', bool_yn : true)
        endif
    else
        summary({'lua-api' : ['disabled - lua-api help file created:', false]}, section : 'Documentation', bool_yn : true)
    endif
endif

# Create the help file in .pdf format with ToC in the pdf viewer sidebar
option = get_option('help_pdf')
if not option.disabled()
    xmldir =  join_paths(meson.current_source_dir(), 'docbook/')

    awk_exe = find_program('awk', required : false)
    fop_exe = find_program('fop', required : false)
    pdfoutline_exe = find_program('pdfoutline', required : false)
    pdftotext_exe = find_program('pdftotext', required : false)
    xsltproc_exe = find_program('xsltproc', required : false)

    pdf_stylesheet = get_option('help_pdf_stylesheet')
    missing_pdf_dependencies = []
    foreach name, program : {'awk': awk_exe, 'fop': fop_exe, 'pdfoutline': pdfoutline_exe, 'pdftotext': pdftotext_exe, 'xsltproc': xsltproc_exe}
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

        intermediate_fo = custom_target(
            'create .fo file',
            input : guideindex_xml,
            depend_files : help_sources + files(pdf_stylesheet),
            output : 'output.fo',
            command : [xsltproc_exe, '--path', xmldir, '--stringparam', 'img.src.path',  graphicsdir, '--output', '@OUTPUT@', '--stringparam', 'paper.type', 'A4', '--xinclude', pdf_stylesheet, '@INPUT@'],
            )

        # Create intermediate .pdf file - no ToC in sidebar',
        help_intermediate_pdf = custom_target(
            'create intermediate pdf',
            input : intermediate_fo,
            depend_files : help_graphics,
            output : 'help_inter.pdf',
            command : ['sh', '-c', '"$1" -fo "$2" -pdf "$3" 2>/dev/null', 'ignored', fop_exe, '@INPUT@', '@OUTPUT@'],
            )

        # Create ToC in text format from intermediate .pdf file
        # -f (first page) and -l (last page) to process unlikely to change
        pdf_as_text = custom_target(
            'create toc as text file',
            input : help_intermediate_pdf,
            output : 'pdf.txt',
            command : [pdftotext_exe, '-f', '3', '-l', '7', '-nopgbrk', '-layout','@INPUT@', '@OUTPUT@'],
            )

        # Convert the text ToC to the format needed by pdfoutline
        toc_awk = files('../build-aux/toc.awk')
        toc_as_text = custom_target(
            'create toc layout as text file',
            input : [toc_awk, pdf_as_text],
            output : 'toc.txt',
            command : [awk_exe, '-v', 'output_file=@OUTPUT@', '-f', '@INPUT0@', '@INPUT1@'],
            )

        # Combine original .pdf with sidebar ToC
        help_pdf = custom_target(
            'create help pdf',
            input : [help_intermediate_pdf, toc_as_text],
            output : 'help.pdf',
            command : [pdfoutline_exe, '@INPUT0@', '@INPUT1@', '@OUTPUT@'],
            install : true,
            install_dir : helpdir,
            )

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
