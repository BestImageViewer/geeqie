#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Retain FOP diagnostics and display them when PDF generation fails."""

from pathlib import Path
import subprocess
import sys


fop, source, output = sys.argv[1:]
log = Path(output).with_name(Path(output).stem + '-fop.log')
with log.open('w', encoding='utf-8') as stream:
    result = subprocess.run([fop, '-fo', source, '-pdf', output],
                            stdout=stream, stderr=subprocess.STDOUT)
if result.returncode:
    sys.stderr.write(log.read_text(encoding='utf-8', errors='replace'))
    print(f'FOP diagnostics saved to {log.resolve()}', file=sys.stderr)
    sys.exit(result.returncode if result.returncode > 0 else 1)
