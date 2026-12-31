#!/usr/bin/env python3
"""Lists where the source is of the libraries whose licences ask for it.

    library-sources.py <artifacts> [<tag or commit of FVoyager>]

<artifacts> has the artifacts of one Packages run (release-assets.py). Takes
every library under the LGPL, GPL or MPL that an SBOM lists, and writes
<artifacts>/library-sources/library-sources.md: for each one the address of the
exact source it was built from, and the Conan recipe that built it, whose
patches are a part of that. Fails if an address does not work, or if NOTICES.md
does not name a library.
"""

import json
import re
import sys
import time
import urllib.request
from pathlib import Path
from urllib.parse import quote

REPO = Path(__file__).resolve().parent.parent
HOMEPAGE = "https://github.com/COO-Detectors/FVoyager"

TEXT = """\
# Sources of the libraries

FVoyager's packages have these libraries in them, under licences that ask for
their source to be available (see `NOTICES.md` in each package). This is
the exact source of each one, from the projects themselves.

{entries}
A recipe is what built the library with [Conan](https://conan.io): it has the
settings, and any patches to the source. FVoyager's own source has the options
(`conanfile.py`, `packaging/conan/`), and how to build with a changed
library (`docs/BUILDING.md`).

If an address no longer works, please tell us: {homepage}/issues
"""


def wants_source(component: dict) -> bool:
    """Whether a licence asks for the source. Of a choice (A OR B), all have to."""
    texts = [e.get("expression") or e["license"].get("id") or e["license"].get("name", "")
             for e in component.get("licenses", [])]
    # What GCC links into every program is free of the GPL's conditions.
    return any(all(re.search(r"GPL|MPL", part) for part in text.split(" OR ")) and "GCC-exception" not in text
               for text in texts)


def wanted(artifacts: Path) -> list[dict]:
    """The libraries of all SBOMs whose source is needed, each once."""
    found: dict[str, dict] = {}
    for file in sorted(artifacts.rglob("*.cdx.json")):
        for c in json.loads(file.read_text(encoding="utf-8")).get("components", []):
            if c["type"] == "library" and wants_source(c):
                found[c["purl"]] = c
    return [found[purl] for purl in sorted(found, key=lambda p: (found[p]["name"], p))]


def works(url: str) -> bool:
    # Some servers refuse HEAD, so this asks for the file and hardly reads it.
    # A web page is not a source: SourceForge shows browsers one.
    for wait in (0, 5, 20):
        time.sleep(wait)
        try:
            request = urllib.request.Request(url, headers={"User-Agent": "release-check/1.0"})
            with urllib.request.urlopen(request, timeout=30) as r:
                if r.read(1) and r.headers.get_content_type() != "text/html":
                    return True
                problem = f"a {r.headers.get_content_type()}"
        except OSError as e:
            problem = str(e)
        print(f"{url}: {problem}", file=sys.stderr, flush=True)
    return False


def source(name: str, reference: dict) -> str:
    url = reference["url"]
    # The file itself, not the page about it.
    url = re.sub(r"^https://sourceforge\.net/projects/([^/]+)/files/(.+?)(?:/download)?$",
                 r"https://downloads.sourceforge.net/project/\1/\2", url)
    commit = re.fullmatch(r"commit (\w+)", reference.get("comment", ""))
    if reference.get("hashes"):
        # Qt moves its releases to the second of these after a while.
        urls = [url.replace("/official_releases/", "/archive/"), url]
        check = f"SHA-256 `{reference['hashes'][0]['content']}`"
    elif commit:
        sha = commit[1]
        host, project = re.fullmatch(r"(https://[^/]+)/(.+?)(?:\.git)?", url).groups()
        # GitLab's pages for a commit turn programs away; its API does not.
        gitlab = f"{host}/api/v4/projects/{quote(project, safe='')}/repository/archive.tar.gz?sha={sha}"
        urls = [gitlab if "gitlab" in host else f"{host}/{project}/archive/{sha}.tar.gz"]
        check = f"commit `{sha}`"
    else:
        raise SystemExit(f"{name}: the SBOM has neither a checksum nor a commit for {url}")
    for u in urls:
        if works(u):
            return f"- Source: <{u}>, {check}\n"
    raise LookupError(f"{name}: its source is not at {urls[-1]}")


def recipe(purl: str, revision: str) -> str:
    conan = re.fullmatch(r"pkg:conan/([^@]+)@([^?]+)\?rrev=(\w+)", purl)
    if not conan:
        return ""   # the Flatpak's, from its manifest: built without changes
    name, version, rrev = conan.groups()
    if (REPO / "conan_dep_recipes" / name).is_dir():
        return f"- Recipe: <{HOMEPAGE}/tree/{revision}/conan_dep_recipes/{name}>\n"
    return f"- Recipe: `conan download {name}/{version}#{rrev} --only-recipe -r conancenter`\n"


def main(artifacts: Path, revision: str = "main") -> None:
    components = wanted(artifacts)
    if not components:
        raise SystemExit(f"no SBOM in {artifacts} lists a library whose source is needed")
    notices = (REPO / "packaging/NOTICES.md").read_text(encoding="utf-8").lower()
    entries, problems = [], []
    for c in components:
        name = c["name"]
        if not any(re.search(rf"\b{re.escape(n)}\b", notices) for n in (name, name.removeprefix("lib"))):
            raise SystemExit(f"NOTICES.md does not name {name}, whose licence asks for a notice")
        sources = [r for r in c.get("externalReferences", []) if r["type"] == "source-distribution"]
        if not sources:
            raise SystemExit(f"{name}: the SBOM has no address of its source")
        flatpak = "" if c["purl"].startswith("pkg:conan/") else " (Flatpak)"
        try:
            entries.append(f"## {name} {c['version']}{flatpak}\n\n" + "".join(source(name, s) for s in sources)
                           + recipe(c["purl"], revision))
        except LookupError as e:
            problems.append(str(e))
        print(f"{name} {c['version']}{flatpak}", flush=True)
    if problems:
        raise SystemExit("\n".join(problems))
    out = artifacts / "library-sources/library-sources.md"
    out.parent.mkdir()
    out.write_text(TEXT.format(entries="\n".join(entries), homepage=HOMEPAGE), encoding="utf-8")


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        raise SystemExit(__doc__)
    main(Path(sys.argv[1]), *sys.argv[2:])
