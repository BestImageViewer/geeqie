#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check that chapter bookmarks point to pages containing their headings."""

from pathlib import Path
import re
import subprocess
import sys


pdf, mutool, pdftotext = sys.argv[1:]
outline = subprocess.check_output([mutool, 'show', pdf, 'outline'], text=True)
pages = subprocess.check_output([pdftotext, pdf, '-'], text=True).split('\f')
chapters = {}
for line in outline.splitlines():
    match = re.match(r'^[|+-]\s+"(.*?)"\s+#page=(\d+)', line)
    if not match:
        continue
    title = ' '.join(match[1].split())
    chapter = re.match(r'^(?:Chapter )?(\d+)\. (.+)$', title)
    if not chapter:
        continue
    page = int(match[2])
    heading = f'Chapter {chapter[1]}. {chapter[2]}'
    if not 1 <= page <= len(pages) or heading not in ' '.join(pages[page - 1].split()):
        raise AssertionError(f'{Path(pdf).name}: {title} points to the wrong page ({page})')
    chapters[int(chapter[1])] = title
if 1 not in chapters or 2 not in chapters or not any('GNU Free Documentation License' in title for title in chapters.values()):
    raise AssertionError('Chapter bookmarks are incomplete')
print(f'Checked {len(chapters)} chapter bookmark destinations in {Path(pdf).name}')
