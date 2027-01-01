#!/usr/bin/env python3
"""Gathers the packages of one Packages run for a GitHub release.

    release-assets.py <artifacts> <out> [<tag>]

<artifacts> has the run's artifacts, each in its folder, as
actions/download-artifact leaves them, and what library-sources.py added.
Copies the packages to <out>, names the
version in every file name, and writes SHA256SUMS and the release's text
(NOTES.md). Fails if a package is missing, there is one too many, or they are
not all of the same version; with a tag, also if that is not the tag's.
"""

import hashlib
import re
import shutil
import sys
from pathlib import Path

VERSION = r"(?P<version>[0-9][^-/]*)"
# Every package a release has: artifact, file name, what it is for.
PACKAGES = [
    ("FVoyager-windows-x86_64", rf"FVoyager-{VERSION}-windows-x86_64\.exe", "Windows: installer"),
    ("FVoyager-windows-x86_64", rf"FVoyager-{VERSION}-windows-x86_64\.zip", "Windows: no installation, unpack it anywhere"),
    ("FVoyager-macos-arm64", rf"FVoyager-{VERSION}-macos-arm64\.dmg", "macOS 14 or later, Apple silicon"),
    ("FVoyager-x86_64.flatpak", r"FVoyager\.flatpak", "Linux: Flatpak"),
    (
        "fvoyager-server-linux-x86_64",
        rf"fvoyager-server-{VERSION}-linux-x86_64\.tar\.gz",
        "Linux: only the server, for a computer that has the data",
    ),
]
# What each one is made of (packaging/sbom.py).
SBOMS = [
    ("sbom-windows", rf"FVoyager-{VERSION}-windows-x86_64\.cdx\.json"),
    ("sbom-macos", rf"FVoyager-{VERSION}-macos-arm64\.cdx\.json"),
    ("sbom-flatpak", rf"FVoyager-{VERSION}-linux-x86_64\.cdx\.json"),
    ("sbom-server", rf"fvoyager-server-{VERSION}-linux-x86_64\.cdx\.json"),
]

NOTES = """\
| File | For |
|---|---|
{table}

The packages are not signed, so Windows and macOS warn about them: see
[Installing](https://coo-detectors.github.io/FVoyager/manual/getting-started.html#installing).
`SHA256SUMS` has the checksums (`sha256sum -c --ignore-missing SHA256SUMS`).
Each `.cdx.json` file is a software bill of materials (CycloneDX): the libraries
in the package of the same name, for programs that check them.

FVoyager uses Qt, WCSLIB and other libraries under the LGPL and similar licences, and is
based in part on the work of the Qwt project (http://qwt.sf.net). See
[Licences](https://coo-detectors.github.io/FVoyager/manual/licences.html), and `NOTICES.md` in
each package. `{sources}` says where their source is.
"""


def tag_version(tag: str) -> str:
    """The version cmake/FVGitVersion.cmake makes of a release tag."""
    m = re.fullmatch(r"v?(\d+\.\d+\.\d+)(?:[-_.]?(a|alpha|b|beta|c|rc)[-_.]?(\d*))?", tag, re.IGNORECASE)
    if not m:
        raise SystemExit(f"{tag} is not a release tag (vX.Y.Z, vX.Y.Z-alpha.N, -beta.N or -rc.N)")
    if not m[2]:
        return m[1]
    short = {"alpha": "a", "beta": "b", "c": "rc"}.get(m[2].lower(), m[2].lower())
    return f"{m[1]}{short}{int(m[3] or 0)}"


def main() -> None:
    if len(sys.argv) not in (3, 4):
        raise SystemExit(__doc__)
    artifacts, out = Path(sys.argv[1]), Path(sys.argv[2])
    tag = sys.argv[3] if len(sys.argv) == 4 else ""

    found: list[tuple[Path, str]] = []
    versions: dict[str, list[str]] = {}
    for folder, pattern, what in PACKAGES + [(folder, pattern, "") for folder, pattern in SBOMS]:
        files = [f for f in sorted(artifacts.joinpath(folder).rglob("*")) if re.fullmatch(pattern, f.name)]
        if len(files) != 1:
            raise SystemExit(f"{what or 'SBOM'}: expected one file like {pattern} in {folder}, found {len(files)}")
        found.append((files[0], what))
        match = re.fullmatch(pattern, files[0].name)
        if match and "version" in match.groupdict():
            versions.setdefault(match["version"], []).append(files[0].name)
    if len(versions) != 1:
        raise SystemExit(f"the packages are of different versions: {versions}")
    version = next(iter(versions))
    if tag and version != tag_version(tag):
        raise SystemExit(f"the packages are of version {version}, but {tag} is {tag_version(tag)}")

    out.mkdir(parents=True)
    table, sums = [], []
    digests: set[str] = set()   # of the packages, and all that the SBOMs name
    described: set[str] = set()
    for file, what in found:
        # flatpak-builder's bundle is named without its version.
        name = f"FVoyager-{version}-linux-x86_64.flatpak" if file.suffix == ".flatpak" else file.name
        shutil.copy(file, out / name)
        with file.open("rb") as f:
            digest = hashlib.file_digest(f, "sha256").hexdigest()
        # The packager wrote this one beside its package: the copies are whole.
        beside = file.with_name(file.name + ".sha256")
        if beside.exists() and beside.read_text().split()[0].lower() != digest:
            raise SystemExit(f"{file.name} does not match {beside.name}")
        sums.append(f"{digest}  {name}\n")
        if what:
            table.append(f"| `{name}` | {what} |")
            digests.add(digest)
        else:
            described.update(re.findall(r'"content": "([0-9a-f]{64})"', file.read_text(encoding="utf-8")))
    if digests - described:
        raise SystemExit("an SBOM is of another build: not every package's checksum is in one")
    sources = artifacts / "library-sources/library-sources.md"
    if not sources.exists():
        raise SystemExit("the list of the libraries' sources is missing: run library-sources.py first")
    name = f"FVoyager-{version}-library-sources.md"
    shutil.copy(sources, out / name)
    sums.append(f"{hashlib.sha256(sources.read_bytes()).hexdigest()}  {name}\n")
    (out / "SHA256SUMS").write_text("".join(sums), newline="\n")
    out.with_name("NOTES.md").write_text(NOTES.format(table="\n".join(table), sources=name), encoding="utf-8")
    print(version)


if __name__ == "__main__":
    main()
