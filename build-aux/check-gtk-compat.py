#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Require direct compatibility includes for APIs newer than the GTK minimum.
##
## Scan application and test sources without needing older GTK headers installed.
## Compatibility definitions belong in compat.h; users must include it directly
## rather than relying on an unrelated header to supply a fallback transitively.

import argparse
from pathlib import Path
import re
import sys


TOKENS = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', re.S)
COMPAT_APIS = ('GDK_ACTION_NONE',)


def missing_compat(source):
    """Return fallback API names used without a direct compat.h include."""
    without_comments = TOKENS.sub(
        lambda match: ' ' if match.group().startswith(('//', '/*')) else match.group(), source)
    if re.search(r'^\s*#\s*include\s*"compat\.h"', without_comments, re.M):
        return []
    code = TOKENS.sub(' ', source)
    return [name for name in COMPAT_APIS if re.search(r'\b' + name + r'\b', code)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source_root', type=Path)
    args = parser.parse_args()
    errors = []
    for directory in ('src', 'tests'):
        for path in sorted((args.source_root / directory).rglob('*')):
            if path.suffix not in ('.cc', '.h') or path == args.source_root / 'src/compat.h':
                continue
            missing = missing_compat(path.read_text(encoding='utf-8'))
            if missing:
                errors.append(f'{path.relative_to(args.source_root)}: include "compat.h" for ' + ', '.join(missing))
    if errors:
        print('\n'.join(errors), file=sys.stderr)
        return 1
    print('GTK compatibility includes are complete')
    return 0


if __name__ == '__main__':
    sys.exit(main())
