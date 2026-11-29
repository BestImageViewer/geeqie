#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later

## @file
## @brief Check headless completion export and independent launcher registrations.

import os
from pathlib import Path
import subprocess
import sys
import tempfile

executable = str(Path(sys.argv[1]).resolve())
source = Path(sys.argv[2]).read_bytes()
with tempfile.TemporaryDirectory(prefix="geeqie-completion-") as directory:
    environment = dict(os.environ, HOME=directory, XDG_CONFIG_HOME=directory,
                       XDG_CACHE_HOME=directory, XDG_DATA_HOME=directory,
                       DISPLAY="", WAYLAND_DISPLAY="", GDK_BACKEND="invalid",
                       DBUS_SESSION_BUS_ADDRESS="unix:path=/nonexistent",
                       GQ_CACHE_MAINTENANCE="yes")

    def export(*arguments):
        return subprocess.run([executable, *arguments], env=environment,
                              capture_output=True, timeout=10, check=False)

    result = export("--bash-completion")
    assert result.returncode == 0, result.stderr
    assert result.stdout == source
    assert not result.stderr
    for arguments in [("--bash-completion=",), ("--bash-completion=a\nb",),
                      ("--bash-completion", "--version")]:
        result = export(*arguments)
        assert result.returncode != 0
        assert not result.stdout
        assert result.stderr

    names = ["geeqie-flatpak", "geeqie-appimage", "wrapper ' ; $(false)"]
    files = []
    for index, name in enumerate(names):
        result = export("--bash-completion=" + name)
        assert result.returncode == 0, result.stderr
        assert not result.stderr
        path = Path(directory) / str(index)
        # Simulate a second version with different available options.
        payload = result.stdout
        if index == 1:
            payload = payload.replace(b"--bash-completion --action=", b"--bash-other-version --action=")
        path.write_bytes(payload)
        files.append(str(path))
    # Only the explicitly written scripts should exist: export creates no configuration.
    assert sorted(p.name for p in Path(directory).iterdir()) == ["0", "1", "2"]
    script = r'''
set -eu
unset SNAP_NAME
options=sentinel actions=sentinel file_types=sentinel
source "$1"
source "$2"
source "$3"
source "$4"
native=$(complete -p geeqie)
first=$(complete -p geeqie-flatpak)
second=$(complete -p geeqie-appimage)
[[ "$first" != "$second" ]]
[[ "$native" == 'complete -F _geeqie geeqie' ]]
complete -p -- "wrapper ' ; \$(false)" >/dev/null
_init_completion() { cur=--bash; prev=geeqie; }
compopt() { :; }
function_name=${first#complete -F }
function_name=${function_name%% *}
"$function_name" || :
[[ "${COMPREPLY[*]}" == --bash-completion ]]
function_name=${second#complete -F }
function_name=${function_name%% *}
"$function_name" || :
[[ "${COMPREPLY[*]}" == --bash-other-version ]]
_geeqie || :
[[ "${COMPREPLY[*]}" == --bash-completion ]]
[[ "$options" == sentinel && "$actions" == sentinel && "$file_types" == sentinel ]]
! complete -p geeqie.x11 2>/dev/null
SNAP_NAME=geeqie source "$1"
complete -p geeqie.x11 >/dev/null
complete -p geeqie.wayland >/dev/null
'''
    subprocess.run(["bash", "--noprofile", "--norc", "-c", script,
                    "test", str(Path(sys.argv[2]).resolve()), *files],
                   check=True, timeout=10)
print("Completion export checks passed")
