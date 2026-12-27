#!/usr/bin/env python3
"""Report what changed in the plugin API, from two builds.

    tools/plugin_api.py dump build/linux-checks new
    tools/plugin_api.py compare old new

`dump` saves what the libraries that plugins link to, fvcore and fvui, offer:
ABI Dumper (abi-dumper) reads it from their debug information, for the headers
named in tools/plugin_surface.h and those of ours that they include.

`compare` has ABI Compliance Checker (abi-compliance-checker) compare two such
folders, and shortens its reports to Markdown:

  breaking     what may stop a plugin from compiling
  binary only  what a plugin that is already built may not survive

The exit status is 0 whatever changed, and 1 when something could not be read.
"""

import argparse
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

LIBRARIES = ("fvcore", "fvui")
HERE = Path(__file__).resolve().parent.parent
SURFACE = HERE / "tools/plugin_surface.h"


def surface_headers():
    """The headers of the plugin API, with those of ours that they include."""
    found, todo = {}, [SURFACE]
    while todo:
        for name in re.findall(r'^#include "(fv/[^"]+)"', todo.pop().read_text(), re.MULTILINE):
            for path in HERE.glob(f"src/*/include/{name}"):   # not the generated export.h
                if name not in found:
                    found[name] = path
                    todo.append(path)
    return sorted(found.values())


def dump(build, out):
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as folder:
        headers = Path(folder, "headers")
        headers.write_text("\n".join(map(str, surface_headers())) + "\n")
        running = {}
        for library in LIBRARIES:
            binary = next(iter(sorted(build.glob(f"lib*/lib{library}.so"))), None)
            if binary is None:
                raise RuntimeError(f"No lib{library}.so in {build}")
            running[library] = subprocess.Popen(
                ["abi-dumper", binary.resolve(), "-o", (out / f"{library}.dump").resolve(), "-lver", "1",
                 "-public-headers", headers], cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        for library, process in running.items():
            log = process.communicate()[0]
            if process.returncode:
                raise RuntimeError(f"abi-dumper cannot read {library}:\n{log}")
    commit = subprocess.run(["git", "-C", HERE, "rev-parse", "HEAD"], check=True, capture_output=True, text=True)
    (out / "commit").write_text(commit.stdout)


def report(library, kind, old, new, work):
    """ABI Compliance Checker's report of one library, as XML."""
    listed = re.findall(r"not for plugins: (\S+)", SURFACE.read_text())
    names = "|".join(n.rpartition("::")[2] for n in listed)
    path = work / f"{library}-{kind}.xml"
    done = subprocess.run(
        ["abi-compliance-checker", "-l", library, "-old", (old / f"{library}.dump").resolve(),
         "-new", (new / f"{library}.dump").resolve(), f"-{kind}", "-report-format", "xml", "-report-path", path,
         "-skip-internal-symbols", f"PluginHost[0-9]+({names})", "-skip-internal-types", "PluginHost::Backend"],
        cwd=work, check=False, capture_output=True, text=True)   # status 1: something is incompatible
    if not path.exists():
        raise RuntimeError(f"abi-compliance-checker failed for {library}:\n{done.stdout}{done.stderr}")
    return ET.parse(path).getroot()


def plain(symbols):
    """Symbols as they are written in C++."""
    if not symbols:
        return []
    text = subprocess.run(["c++filt"], input="\n".join(symbols), check=True, capture_output=True, text=True).stdout
    for long, short in (("std::__cxx11::basic_string<char, std::char_traits<char>, std::allocator<char> >", "std::string"),
                        ("std::vector<std::string, std::allocator<std::string > >", "std::vector<std::string>"),
                        ("[abi:cxx11]", "")):
        text = text.replace(long, short)
    return text.split("\n")


def shorten(report):
    """What a report says changed incompatibly, and what was added."""
    removed = [f"`{n}`: removed" for n in plain([n.text for n in report.findall("removed_symbols//name")])]
    changed = []
    for group in ("problems_with_types", "problems_with_symbols"):
        for part in report.findall(group):
            for item in part.iter("type" if group == "problems_with_types" else "symbol"):
                # A field added at the end harms no source. One put before
                # others may, but the report does not tell them apart.
                for problem in item.findall("problem"):
                    if part.get("severity") == "Safe" or (
                            report.get("kind") == "source" and problem.get("id").startswith("Added_Field")):
                        continue
                    change = problem.find("change")
                    text = re.sub(r"@(\w+)", lambda m, c=change: f"`{plain([c.get(m[1], m[1])])[0]}`", change.text)
                    name = re.sub(r"^(struct|class|enum|union) ", "", plain([item.get("name")])[0])
                    changed.append(f"`{name}`: {text}")
    # A function with other parameters is reported as removed as well.
    removed = [r for r in removed if r.replace(": removed", ": Parameters list has been changed.") not in changed]
    return list(dict.fromkeys(removed + changed)), [
        f"`{n}`" for n in plain([n.text for n in report.findall("added_symbols//name")])]


def section(title, items, limit=60):
    if items:
        more = [f"- … and {len(items) - limit} more"] if len(items) > limit else []
        print("\n".join([f"**{title}** ({len(items)})", "", *(f"- {i}" for i in items[:limit]), *more, ""]))


def compare(old, new):
    source, binary, added = [], [], []
    with tempfile.TemporaryDirectory() as folder:
        for library in LIBRARIES:
            changed, more = shorten(report(library, "source", old, new, Path(folder)))
            source += changed
            added += more
            binary += shorten(report(library, "binary", old, new, Path(folder)))[0]
    source, added = list(dict.fromkeys(source)), list(dict.fromkeys(added))
    binary = [i for i in dict.fromkeys(binary) if i not in source]
    if not source and not binary:
        print("Nothing removed or changed incompatibly.\n")
    section("Breaking: plugins that use these may need changes", source)
    section("Binary only: plugins need rebuilding", binary)
    section("Added", added)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    make = commands.add_parser("dump", help="save the plugin API of a build")
    make.add_argument("build", type=Path)
    make.add_argument("out", type=Path)
    two = commands.add_parser("compare", help="compare two saved ones")
    two.add_argument("old", type=Path)
    two.add_argument("new", type=Path)
    options = parser.parse_args()
    try:
        if options.command == "dump":
            dump(options.build, options.out)
        else:
            compare(options.old, options.new)
    except RuntimeError as error:
        sys.exit(str(error))


if __name__ == "__main__":
    main()
