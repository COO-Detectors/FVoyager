#!/usr/bin/env python3
"""Writes the software bill of materials (SBOM) of a package, as CycloneDX 1.6
JSON, and checks that the package matches it.

    sbom.py conan --build <build folder> --lockfile <lockfile> [options] <package>...
    sbom.py flatpak [options] <package>...

<package>: the file or files people download, all with the same content.

    --files <folder>        the package, unpacked
    --platform <name>       what it is for, such as windows-x86_64
    --version <version>     by default the one in the first package's name
    --name <name>           FVoyager by default
    --with <name>=<version> a part of the toolchain in the package that no file
                            shows (sbom-components.json, "toolchain")
    --out <file>

Where the list comes from:
  conan    what conanfile.py wrote (generators/dependencies.json), and what
           CMake downloaded (fetched-libraries.json), in the build folder
  flatpak  the manifest flatpak-builder puts in the package, manifest.json

It fails if a program or library in the package belongs to nothing on the
list, if something in Conan's lockfile is not on it, or if the licence text of something on the list is missing. What is not
known is stated as such in the file (docs/BUILDING.md, "SBOMs").
"""

import argparse
import hashlib
import json
import os
import re
import struct
import sys
import uuid
from datetime import datetime, timezone
from fnmatch import fnmatch
from pathlib import Path
from urllib.parse import quote

HERE = Path(__file__).resolve().parent
TABLE = json.loads((HERE / "sbom-components.json").read_text(encoding="utf-8"))
HOMEPAGE = "https://github.com/COO-Detectors/FVoyager"
# The first bytes of programs and libraries: ELF, Windows, macOS (thin, universal).
BINARY = (b"\x7fELF", b"MZ", b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")
# FVoyager's own, by name, and the folders of its plugins.
OWN = ("fvoyager", "fvoyager.exe", "fvoyager-server", "fvoyager-server.exe", "libfvcore.*", "libfvui.*", "fvcore.dll", "fvui.dll")
OWN_FOLDERS = ("bin/plugins", "contents/plugins/fvoyager", "lib/fvoyager/plugins", "lib64/fvoyager/plugins")
LICENSE_FOLDERS = ("third-party-licenses", "licenses")


def sha256(file: Path) -> str:
    with file.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def hashes(digest: str) -> list[dict]:
    return [{"alg": "SHA-256", "content": digest.lower()}]


def pe_version(file: Path) -> str:
    """The version in a Windows file's fixed version information, or ""."""
    data = file.read_bytes()
    at = data.find(b"\xbd\x04\xef\xfe")
    if at < 0 or at + 16 > len(data):
        return ""
    high, low = struct.unpack_from("<II", data, at + 8)
    return f"{high >> 16}.{high & 0xFFFF}.{low >> 16}.{low & 0xFFFF}"


def license_entries(declared: list[str]) -> list[dict]:
    """CycloneDX takes one SPDX expression, or a list of licences."""
    known = set(TABLE["spdx"])
    if len(declared) == 1 and re.search(r" (OR|AND|WITH) ", declared[0]):
        parts = re.split(r" (?:OR|AND) ", declared[0].replace("(", "").replace(")", ""))
        if all(p.split(" WITH ")[0].strip() in known for p in parts):
            return [{"expression": declared[0]}]
    return [{"license": {"id": d} if d in known else {"name": d}} for d in declared]


class Library:
    """One entry of the list, before it is written."""

    def __init__(self, name: str, version: str, **facts):
        self.name = name
        self.version = version
        self.title = facts.get("title", name)
        self.licenses: list[str] = facts.get("licenses") or []
        self.homepage: str = facts.get("homepage") or ""
        self.description: str = facts.get("description") or ""
        self.purl: str = facts.get("purl") or ""
        self.sources: list[dict] = facts.get("sources") or []   # url, and sha256 or commit
        self.requires: list[str] = facts.get("requires") or []
        self.binaries = {b.lower() for b in facts.get("binaries") or []}   # exact names
        self.patterns: list[str] = facts.get("patterns") or []
        self.no_text: str = facts.get("no_text") or ""
        self.shared: bool = facts.get("shared") or False   # not built into anything
        self.optional_text: str = facts.get("optional_text") or ""   # why its licence text may be missing
        self.files: list[Path] = []
        self.has_text = False
        known = TABLE["components"].get(name) or TABLE["toolchain"].get(name) or {}
        self.supplier: str = known.get("supplier", "")
        if "license" in known:
            self.licenses = [known["license"]]
        elif "license_name" in known:
            self.licenses = [known["license_name"]]

    def owns(self, file_name: str) -> bool:
        lower = file_name.lower()
        return lower in self.binaries or any(fnmatch(lower, p) for p in self.patterns)

    @property
    def ref(self) -> str:
        return f"{self.name}@{self.version}"

    def entry(self, root: Path) -> dict:
        e: dict = {"type": "library", "bom-ref": self.ref, "name": self.title}
        if self.version:
            e["version"] = self.version
        if self.supplier:
            e["supplier"] = {"name": self.supplier}
        if self.description:
            e["description"] = self.description
        if self.licenses:
            e["licenses"] = license_entries(self.licenses)
        if self.purl:
            e["purl"] = self.purl
        links = []
        if self.homepage:
            links.append({"type": "website", "url": self.homepage})
        for s in self.sources:
            link: dict = {"type": "source-distribution", "url": s["url"]}
            if s.get("sha256"):
                link["hashes"] = hashes(s["sha256"])
            if s.get("commit"):
                link["comment"] = f"commit {s['commit']}"
            links.append(link)
        if links:
            e["externalReferences"] = links
        notes = [("in-package", "as files" if self.files else "built into other files")]
        notes += [(what, "unknown") for what, value in
                  (("version", self.version), ("supplier", self.supplier), ("license", self.licenses)) if not value]
        if not self.has_text:
            notes.append(("licence-text", "not in the package: " + (self.no_text or self.optional_text)))
        e["properties"] = [{"name": f"fvoyager:{k}", "value": v} for k, v in notes]
        if self.files:
            e["components"] = [file_entry(f, root) for f in self.files]
        return e


def file_entry(file: Path, root: Path) -> dict:
    name = file.relative_to(root).as_posix()
    return {"type": "file", "bom-ref": f"file:{name}", "name": name, "hashes": hashes(sha256(file))}


def toolchain(name: str, version: str) -> Library:
    if name not in TABLE["toolchain"]:
        raise SystemExit(f"--with: {name} is not in sbom-components.json (toolchain)")
    t = TABLE["toolchain"][name]
    return Library(name, version, title=t["title"], patterns=t["files"], no_text=t.get("no_text"))


def from_conan(build: Path) -> list[Library]:
    lists = [p for p in (build / "generators/dependencies.json", build / "Release/generators/dependencies.json")
             if p.exists()]
    if len(lists) != 1:
        raise SystemExit(f"{build}: expected one generators/dependencies.json (conan install), found {len(lists)}")
    libraries = []
    for d in json.loads(lists[0].read_text(encoding="utf-8")):
        purl = f"pkg:conan/{d['name']}@{d['version']}" + (f"?rrev={d['revision']}" if d.get("revision") else "")
        # Without a package folder, Conan did not need it itself: it is
        # already inside a shared library that did.
        skipped = "" if d["installed"] else "already part of another library's binary"
        libraries.append(Library(**{k: d.get(k) for k in ("name", "version", "licenses", "homepage", "description",
                                                          "sources", "requires", "binaries", "shared")},
                                 purl=purl, optional_text=skipped))
    fetched = build / "fetched-libraries.json"
    if not fetched.exists():
        raise SystemExit(f"{fetched} is missing: configure the build first")
    for d in json.loads(fetched.read_text(encoding="utf-8")):
        libraries.append(Library(d["name"], d["version"], purl=source_purl(d["name"], d["version"], d["url"]),
                                 sources=[d], patterns=TABLE["components"].get(d["name"], {}).get("files")))
    return libraries


def source_purl(name: str, version: str, url: str) -> str:
    github = re.match(r"https://github\.com/([^/]+)/([^/]+?)(?:\.git)?(?:/|$)", url)
    if github:
        return f"pkg:github/{github[1].lower()}/{github[2].lower()}@{version}"
    return f"pkg:generic/{name}@{version}"


def from_flatpak(files: Path) -> tuple[list[Library], dict]:
    manifest = json.loads((files / "manifest.json").read_text(encoding="utf-8"))
    # flatpak-builder writes neither the tag of a source, nor always the same
    # commit (that of the tag itself, if it has one): both are in ours.
    ours = next((HERE / "flatpak").glob("*.yml")).read_text(encoding="utf-8")
    pins = {url: (tag, commit) for url, tag, commit in
            re.findall(r"url: (\S+)\s+tag: '?([^'\s]+)'?\s+commit: (\w+)", ours)}
    sources: list[tuple[str, dict]] = []
    for module in manifest["modules"]:
        if module["name"] != "fvoyager":
            sources.append((module["name"], module["sources"][0]))
        elif any(re.fullmatch(r"-DFV_SENTRY_DSN_\w+=.+", o) for o in module.get("config-opts", [])):
            # In the manifest always, but built only if crash reports go somewhere.
            sources += [("sentry-native", s) for s in module["sources"] if "sentry" in s.get("url", "")]
    libraries = []
    for name, s in sources:
        tag, commit = pins.get(s["url"], ("", s.get("commit")))
        numbers = r"\d+(?:\.\d+)+"
        version = re.search(numbers, tag or s["url"].rsplit("/", 1)[-1]) or re.search(numbers, s["url"])
        source = {"url": s["url"], "sha256": s.get("sha256"), "commit": commit}
        libraries.append(Library(name, version[0] if version else "",
                                 purl=source_purl(name, tag or (version[0] if version else ""), s["url"]),
                                 sources=[source], patterns=TABLE["components"].get(name, {}).get("files")))
    return libraries, manifest


def binaries_in(root: Path) -> list[Path]:
    found = []
    for file in sorted(root.rglob("*")):
        # Flatpak's debug symbols are an extension of their own.
        if file.is_symlink() or not file.is_file() or file.relative_to(root).as_posix().startswith("lib/debug/"):
            continue
        with file.open("rb") as f:
            if f.read(4).startswith(BINARY):
                found.append(file)
    return found


def is_own(file: Path, root: Path) -> bool:
    if any(fnmatch(file.name.lower(), p) for p in OWN):
        return True
    parent = "/" + file.relative_to(root).parent.as_posix().lower() + "/"
    return any(f"/{folder}/" in parent for folder in OWN_FOLDERS)


def match(root: Path, libraries: list[Library]) -> tuple[list[Path], list[str]]:
    """Gives every library its files; FVoyager's own, and what is wrong."""
    own, problems = [], []
    for file in binaries_in(root):
        if is_own(file, root):
            own.append(file)
            continue
        owners = [lib for lib in libraries if lib.owns(file.name)]
        if not owners:
            for name, t in TABLE["toolchain"].items():
                if any(fnmatch(file.name.lower(), p) for p in t["files"]):
                    owners = [toolchain(name, pe_version(file))]
                    libraries.append(owners[0])
        where = file.relative_to(root).as_posix()
        if len(owners) == 1:
            owners[0].files.append(file)
        elif owners:
            problems.append(f"{where} could be of {', '.join(o.name for o in owners)}")
        else:
            problems.append(f"{where} belongs to nothing on the list")
    if not own:
        problems.append(f"no program of FVoyager in {root}")
    return own, problems


def check_texts(root: Path, libraries: list[Library]) -> list[str]:
    folders: set[str] = set()
    own = False
    for file in root.rglob("*"):
        if not file.is_file():
            continue
        parts = file.relative_to(root).parts
        folders.update(p.lower() for p in parts[:-1] if any(f in parts for f in LICENSE_FOLDERS))
        # On its own, except in a Flatpak: licenses/<application>/fvoyager/.
        third_party = any(f in parts for f in LICENSE_FOLDERS) and parts[-2] != "fvoyager"
        own = own or (file.name == "LICENSE" and not third_party)
    problems = [] if own else ["FVoyager's own LICENSE is missing"]
    for lib in libraries:
        lib.has_text = lib.name.lower() in folders
        if not lib.has_text and not lib.no_text and not lib.optional_text:
            problems.append(f"the licence text of {lib.name} is missing")
    return problems


def check_lockfile(lockfile: Path, libraries: list[Library]) -> list[str]:
    """What is built into another library leaves no file to notice it by."""
    listed = {f"{lib.name}/{lib.version}" for lib in libraries}
    locked = {r.split("#")[0] for r in json.loads(lockfile.read_text(encoding="utf-8"))["requires"]}
    return [f"{r} is in {lockfile.name}, but not on the list"
            for r in sorted(locked - listed) if not r.endswith("/system")]


def document(args: argparse.Namespace, own: list[Path], libraries: list[Library], manifest: dict | None) -> dict:
    epoch = os.environ.get("SOURCE_DATE_EPOCH")
    when = datetime.fromtimestamp(int(epoch), timezone.utc) if epoch else datetime.now(timezone.utc)
    libraries = sorted(libraries, key=lambda lib: lib.name)
    components = [lib.entry(args.files) for lib in libraries]
    names = {lib.name: lib.ref for lib in libraries}
    needed = {r for lib in libraries for r in lib.requires}
    # What nothing else needs is FVoyager's; the rest it may use as well.
    direct = [lib.ref for lib in libraries if lib.name not in needed]
    root_ref = f"{args.name}@{args.version}"

    if manifest:
        runtime = f"{manifest['runtime']}@{manifest['runtime-version']}"
        entry = {"type": "platform", "bom-ref": runtime, "name": manifest["runtime"],
                 "version": manifest["runtime-version"], "supplier": {"name": "KDE"},
                 "description": "The Flatpak runtime FVoyager runs on, with Qt 6. Installed and updated separately.",
                 "properties": [{"name": "fvoyager:in-package", "value": "no"}]}
        if manifest.get("runtime-commit"):
            entry["properties"].append({"name": "fvoyager:built-with-commit", "value": manifest["runtime-commit"]})
        components.append(entry)
        direct.append(runtime)

    author = {"name": "Dan Weatherill"}
    root = {
        "type": "application", "bom-ref": root_ref, "name": args.name, "version": args.version,
        "supplier": author, "authors": [author], "description": "Viewer for scientific detector images",
        "licenses": [{"license": {"id": "BSD-3-Clause"}}],
        "purl": f"pkg:github/coo-detectors/fvoyager@{quote(args.version)}",
        "externalReferences": [{"type": "vcs", "url": HOMEPAGE}] + [
            {"type": "distribution", "url": p.name, "comment": f"for {args.platform}", "hashes": hashes(sha256(p))}
            for p in args.packages],
        "components": [file_entry(f, args.files) for f in own],
    }
    dependencies = [{"ref": root_ref, "dependsOn": sorted(direct)}]
    dependencies += [{"ref": lib.ref, "dependsOn": sorted({names[r] for r in lib.requires if r in names})}
                     for lib in libraries]
    return {
        "$schema": "http://cyclonedx.org/schema/bom-1.6.schema.json",
        "bomFormat": "CycloneDX", "specVersion": "1.6", "serialNumber": f"urn:uuid:{uuid.uuid4()}", "version": 1,
        "metadata": {
            "timestamp": when.strftime("%Y-%m-%dT%H:%M:%SZ"),
            "lifecycles": [{"phase": "build"}],
            "tools": {"components": [{"type": "application", "name": "FVoyager packaging/sbom.py",
                                      "version": args.version}]},
            "authors": [author],
            "component": root,
        },
        "components": components,
        "dependencies": dependencies,
        # Libraries carry copies of others in their sources, which nobody has
        # listed here: Qt above all.
        "compositions": [
            {"aggregate": "complete", "assemblies": [root_ref]},
            {"aggregate": "unknown", "assemblies": [lib.ref for lib in libraries]},
        ],
    }


def parse(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Writes the SBOM of a package (CycloneDX 1.6) and checks it.")
    parser.add_argument("kind", choices=["conan", "flatpak"])
    parser.add_argument("packages", type=Path, nargs="+")
    parser.add_argument("--build", type=Path)
    parser.add_argument("--lockfile", type=Path)
    parser.add_argument("--files", type=Path, required=True)
    parser.add_argument("--platform", required=True)
    parser.add_argument("--version", default="")
    parser.add_argument("--name", default="FVoyager")
    parser.add_argument("--with", dest="extra", action="append", default=[], metavar="NAME=VERSION")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)
    if args.kind == "conan" and not (args.build and args.lockfile):
        parser.error("conan needs --build and --lockfile")
    if not args.version:
        m = re.search(r"-(\d[^-/]*)-", args.packages[0].name)
        if not m:
            parser.error(f"no version in {args.packages[0].name}: use --version")
        args.version = m[1]
    return args


def main(argv: list[str]) -> int:
    args = parse(argv)
    manifest = None
    if args.kind == "conan":
        libraries = from_conan(args.build)
    else:
        libraries, manifest = from_flatpak(args.files)
    libraries += [toolchain(*e.split("=", 1)) for e in args.extra]

    own, problems = match(args.files, libraries)
    if args.kind == "conan":
        problems += check_lockfile(args.lockfile, libraries)
    # A shared library that nothing in the package loads was left out of it.
    left_out = [lib for lib in libraries if lib.shared and lib.binaries and not lib.files]
    libraries = [lib for lib in libraries if lib not in left_out]
    problems += check_texts(args.files, libraries)
    problems += [f"the version of {lib.name} is not known" for lib in libraries if not lib.version]
    # A header: no file would show that it is missing from the list.
    if not any(lib.name == "exprtk" for lib in libraries):
        problems.append("ExprTk is not on the list; every build has it")

    bom = document(args, own, libraries, manifest)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(bom, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")

    print(f"{args.out.name}: {len(libraries)} libraries, {len(own)} files of FVoyager's own")
    for lib in sorted(libraries, key=lambda lib: lib.name):
        print(f"  {lib.name} {lib.version or '?'}: {len(lib.files) or 'no'} files"
              + ("" if lib.has_text else ", no licence text"))
    if left_out:
        print("  not in the package: " + ", ".join(lib.name for lib in left_out))
    for p in problems:
        print(f"::error::{p}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
