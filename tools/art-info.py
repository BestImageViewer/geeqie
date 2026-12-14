#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Read saved ART ARP settings for Geeqie's optional sidebar.
## @details Uses the shared RawTherapee key-file decoder. Reads only image.ext.arp
## beside the image; never starts ART or modifies any files.

"""Read an ART ARP sidecar and emit tab-separated display fields."""

import argparse
import importlib.util
from pathlib import Path

spec = importlib.util.spec_from_file_location('geeqie_profile_info', Path(__file__).with_name('rawtherapee-info.py'))
profile_info = importlib.util.module_from_spec(spec)
spec.loader.exec_module(profile_info)
FIELDS = profile_info.FIELDS


def read_report(image):
    """Return explicit saved ARP values; do not infer editing or export status."""
    return profile_info.read_report(image, extension='.arp', format_name='ARP')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path, help='image whose image.ext.arp sidecar should be read')
    args = parser.parse_args()
    for key, value in read_report(args.image).items():
        print(key + '\t' + profile_info.display_text(value))


if __name__ == '__main__':
    main()
