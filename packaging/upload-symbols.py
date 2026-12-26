#!/usr/bin/env python3
"""Uploads debug symbols to Sentry, so that crash reports name functions
instead of addresses (docs/BUILDING.md, "Crash reports").

    python packaging/upload-symbols.py PROJECT PATH...

PROJECT is the Sentry project; every executable, library, .pdb, .dSYM and
.debug file below the PATHs is looked at. Needs SENTRY_ORG and
SENTRY_AUTH_TOKEN in the environment; without them (a fork, a build by hand)
it says so and does nothing. Fetches sentry-cli, pinned below. Only Python's
standard library.
"""

import hashlib
import os
import platform
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path

VERSION = "3.8.4"
BUILDS = {
    "Linux": ("sentry-cli-Linux-x86_64", "a5adb21837465fad4ac0b12648d2f8b82456cd55f2a80c293f6a342ee8b51374"),
    "Darwin": ("sentry-cli-Darwin-universal", "b13d1efc827ba06b202e539c44e3ba3633b9b3f028e415de3392f320225ed91b"),
    "Windows": ("sentry-cli-Windows-x86_64.exe", "62b1b0a551cdc2d44f02f51c29811e6e00e38978b862a6e050cf3a025fddee73"),
}


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    project, paths = sys.argv[1], sys.argv[2:]
    missing = [name for name in ("SENTRY_ORG", "SENTRY_AUTH_TOKEN") if not os.environ.get(name)]
    if missing:
        print(f"{' and '.join(missing)} not set: symbols are not uploaded, and crash reports of this build will "
              "show addresses only")
        return 0
    for path in paths:
        if not Path(path).exists():
            print(f"{path}: not there", file=sys.stderr)
            return 1
    name, sha256 = BUILDS[platform.system()]
    url = f"https://github.com/getsentry/sentry-cli/releases/download/{VERSION}/{name}"
    with urllib.request.urlopen(url, timeout=120) as reply:
        program = reply.read()
    if hashlib.sha256(program).hexdigest() != sha256:
        print(f"{url}: not the file expected (SHA-256 differs)", file=sys.stderr)
        return 1
    with tempfile.TemporaryDirectory() as folder:
        cli = Path(folder) / name
        cli.write_bytes(program)
        cli.chmod(0o755)
        # The organisation and the token are read from the environment.
        return subprocess.run([str(cli), "debug-files", "upload", "--project", project, *paths]).returncode


if __name__ == "__main__":
    sys.exit(main())
