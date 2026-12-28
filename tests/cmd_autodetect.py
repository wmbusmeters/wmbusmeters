# Copyright (C) 2026 Solarboaters (gpl-3.0-or-later)
"""Run the real device scan with a simulated dongle, never accessing USB."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

# The same green OK and red ERROR as printOK and printERROR in tests/include.sh.
GREEN = '\033[37;1;42m'
RED = '\033[1;37;41m'
NC = '\033[0m'
failed = False


def print_ok(msg):
    print(GREEN + ' OK ' + NC + ' ' + msg, flush=True)


def print_error(msg):
    global failed
    failed = True
    print(RED + ' ERROR ' + NC + ' [' + os.path.basename(__file__) + '] ' + msg, flush=True)


with tempfile.TemporaryDirectory(prefix="wmbus-autodetect-") as directory:
    root = Path(directory)
    source = root / "dongle.c"
    source.write_text('''
#include <stdint.h>
#include <string.h>
uint32_t rtlsdr_get_device_count(void) { return 1; }
int rtlsdr_get_device_usb_strings(uint32_t index, char *manufacturer,
                                  char *product, char *serial) {
    strcpy(manufacturer, "Test");
    strcpy(product, "Simulated");
    strcpy(serial, "00000001");
    return 0;
}
''')
    library = root / "dongle.so"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) +
                   ["-shared", "-fPIC", str(source), "-o", str(library)], check=True)
    scripts = {
        "rtl_sdr": '''#!/bin/sh
if [ "$#" = 0 ]; then echo RTL2832; exit 0; fi
echo dongle >> "$AUTODETECT_LOG"
exec sleep 20
''',
        "rtl_wmbus": '''#!/bin/sh
if [ "$1" = -h ]; then echo '-f exit'; exit 0; fi
exec cat
''',
        "receiver": '''#!/bin/sh
echo command >> "$AUTODETECT_LOG"
exec sleep 20
''',
    }
    for name, script in scripts.items():
        path = root / name
        path.write_text(script)
        path.chmod(0o755)
    # wmbusmeters looks for rtl_sdr and rtl_wmbus next to its own binary before /usr/bin and
    # the PATH, so run a copy of the binary from here, to use the simulated ones even when
    # rtl-sdr is installed. (A symlink does not work, /proc/self/exe resolves it.)
    program = root / "wmbusmeters"
    shutil.copy2(sys.argv[1], program)
    # An asan build refuses to start when another library is preloaded before the asan runtime,
    # verify_asan_link_order=0 permits the preloaded simulated dongle.
    asan_options = os.environ.get("ASAN_OPTIONS", "")
    asan_options = (asan_options + ":" if asan_options else "") + "verify_asan_link_order=0"
    env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ["PATH"],
               LD_PRELOAD=str(library), AUTODETECT_LOG=str(root / "started"),
               ASAN_OPTIONS=asan_options)
    # A wildcard command, and an explicitly identical id, must both remain
    # independent of the dongle. The last case is the reporter's workaround.
    for device in ("rtlwmbus", "rtlwmbus[00000001]", "rtlwmbus[gateway]"):
        (root / "started").write_text("")
        result = subprocess.run(
            # --donotprobe=all keeps the scan away from the real serial ports of the machine.
            [str(program), "--debug", "--donotprobe=all", "--exitafter=3s", "auto:t1",
             device + ":CMD(" + str(root / "receiver") + ")"],
            env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            text=True, timeout=30)
        started = (root / "started").read_text().splitlines()
        label = "independent command and auto-detected dongle: " + device
        if result.returncode != 0:
            print_error("%s: wmbusmeters returned %d" % (label, result.returncode))
        elif started.count("command") != 1 or started.count("dongle") != 1:
            print_error("%s: expected one command and one dongle, started %s" % (label, started))
        else:
            print_ok(label)
            continue
        print(result.stdout)

sys.exit(1 if failed else 0)
