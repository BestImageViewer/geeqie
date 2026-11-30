#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Check that GTK compatibility validation distinguishes code from documentation.

import importlib.util
from pathlib import Path
import sys
import unittest


sys.dont_write_bytecode = True
SPEC = importlib.util.spec_from_file_location('gtk_compat', Path(__file__).with_name('check-gtk-compat.py'))
CHECK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CHECK)


class GtkCompat(unittest.TestCase):
    def test_missing_direct_include(self):
        self.assertEqual(CHECK.missing_compat('#include "other.h"\nreturn GDK_ACTION_NONE;'), ['GDK_ACTION_NONE'])

    def test_direct_include(self):
        self.assertEqual(CHECK.missing_compat('  # include "compat.h"\nreturn GDK_ACTION_NONE;'), [])

    def test_mentions_in_comments_and_strings_are_not_uses(self):
        self.assertEqual(CHECK.missing_compat('''// GDK_ACTION_NONE
/* GDK_ACTION_NONE */
const char *message = "GDK_ACTION_NONE";
'''), [])

    def test_commented_include_does_not_supply_a_fallback(self):
        self.assertEqual(CHECK.missing_compat('''/*
#include "compat.h"
*/
return GDK_ACTION_NONE;
'''), ['GDK_ACTION_NONE'])


if __name__ == '__main__':
    unittest.main()
