#!/usr/bin/env python3
"""Tests packaging/sbom.py on made-up packages, that its table covers every
library of the real builds, and that packaging/release-assets.py wants an SBOM
for each package.

    test_sbom.py [<fetched-libraries.json of the build>]
"""

import contextlib
import hashlib
import importlib.util
import io
import json
import re
import struct
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
FETCHED = Path(sys.argv.pop(1)) if len(sys.argv) > 1 and sys.argv[1].endswith(".json") else None


def load(name: str):
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), REPO / "packaging" / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


sbom = load("sbom")
assets = load("release-assets")
sources = load("library-sources")
ELF = b"\x7fELF rest"


def write(path: Path, data: bytes | str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data.encode() if isinstance(data, str) else data)
    return path


def dependency(name: str, version: str = "1.0", **facts) -> dict:
    return {"name": name, "version": version, "revision": "abc", "licenses": ["MIT"], "homepage": f"https://{name}.org",
            "description": name, "sources": [], "requires": [], "shared": False, "binaries": []} | facts


class Case(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name)

    def run_tool(self, *args) -> tuple[int, str]:
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = sbom.main([str(a) for a in args])
        return code, out.getvalue()


class Conan(Case):
    def setUp(self):
        super().setUp()
        self.build = self.dir / "build"
        self.locked: list[str] = []
        self.files = self.dir / "FVoyager"
        self.dependencies = [
            dependency("qt", "6.12.1", shared=True, binaries=["Qt6Core.dll", "qwindows.dll"], requires=["zlib"],
                       licenses=["LGPL-3.0-only"],
                       sources=[{"url": "https://qt.io/qt.tar.xz", "sha256": "AB" * 32}]),
            dependency("zlib", "1.4", licenses=["Zlib"]),
            dependency("glib", "2.90", shared=True, binaries=["glib-2.0.dll"]),
            # Built in, though its package has a module of its own.
            dependency("openssl", "3.6", binaries=["legacy.dll"], licenses=["Apache-2.0"]),
        ]
        self.fetched = [{"name": "exprtk", "version": "0.0.3", "url": "https://github.com/ArashPartow/exprtk.git",
                         "commit": "a4b1"}]
        write(self.files / "bin/fvoyager.exe", b"MZ viewer")
        write(self.files / "bin/plugins/fft.dll", b"MZ plugin")
        write(self.files / "bin/Qt6Core.dll", b"MZ core")
        write(self.files / "bin/platforms/qwindows.dll", b"MZ platform")
        write(self.files / "bin/VCRUNTIME140.dll",
              b"MZ" + struct.pack("<IIII", 0xFEEF04BD, 0x10000, (14 << 16) | 44, 35211 << 16))
        write(self.files / "share/doc/FVoyager/LICENSE", "BSD")
        write(self.files / "share/doc/FVoyager/NOTICES.md", "Qt")
        for name in ("qt", "zlib", "openssl", "exprtk"):
            write(self.files / f"share/doc/FVoyager/third-party-licenses/{name}/LICENSE", name)
        self.zip = write(self.dir / "FVoyager-0.1.0a1-windows-x86_64.zip", "the package")

    def make(self, *extra) -> tuple[int, str, dict]:
        write(self.build / "generators/dependencies.json", json.dumps(self.dependencies))
        write(self.build / "fetched-libraries.json", json.dumps(self.fetched))
        locked = self.locked or [f"{d['name']}/{d['version']}" for d in self.dependencies]
        lock = write(self.dir / "x.lock", json.dumps({"requires": [f"{r}#rev%1.0" for r in locked + ["opengl/system"]]}))
        out = self.dir / "out/x.cdx.json"
        code, text = self.run_tool("conan", "--build", self.build, "--lockfile", lock, "--files", self.files,
                                   "--platform", "windows-x86_64", "--out", out, *extra, self.zip)
        return code, text, json.loads(out.read_text(encoding="utf-8"))

    def test_lists_what_is_in_the_package(self):
        code, text, bom = self.make()
        self.assertEqual(code, 0, text)
        self.assertEqual((bom["bomFormat"], bom["specVersion"]), ("CycloneDX", "1.6"))
        parts = {c["bom-ref"]: c for c in bom["components"]}
        # Not glib: a shared library that was left out of the package.
        self.assertEqual(set(parts), {"qt@6.12.1", "zlib@1.4", "openssl@3.6", "exprtk@0.0.3",
                                      "msvc-runtime@14.44.35211.0"})
        qt = parts["qt@6.12.1"]
        self.assertEqual({f["name"]: f["hashes"][0]["content"] for f in qt["components"]},
                         {"bin/Qt6Core.dll": hashlib.sha256(b"MZ core").hexdigest(),
                          "bin/platforms/qwindows.dll": hashlib.sha256(b"MZ platform").hexdigest()})
        self.assertEqual(qt["supplier"]["name"], "The Qt Company")
        self.assertEqual(qt["licenses"], [{"license": {"id": "LGPL-3.0-only"}}])
        self.assertEqual(qt["purl"], "pkg:conan/qt@6.12.1?rrev=abc")
        self.assertIn({"type": "source-distribution", "url": "https://qt.io/qt.tar.xz",
                       "hashes": [{"alg": "SHA-256", "content": "ab" * 32}]}, qt["externalReferences"])
        self.assertEqual(parts["exprtk@0.0.3"]["purl"], "pkg:github/arashpartow/exprtk@0.0.3")

        root = bom["metadata"]["component"]
        self.assertEqual(root["version"], "0.1.0a1")
        self.assertEqual([f["name"] for f in root["components"]], ["bin/fvoyager.exe", "bin/plugins/fft.dll"])
        package = [r for r in root["externalReferences"] if r["type"] == "distribution"]
        self.assertEqual([(p["url"], p["hashes"][0]["content"]) for p in package],
                         [(self.zip.name, hashlib.sha256(b"the package").hexdigest())])

        needs = {d["ref"]: d["dependsOn"] for d in bom["dependencies"]}
        self.assertEqual(needs["qt@6.12.1"], ["zlib@1.4"])
        self.assertIn("qt@6.12.1", needs[root["bom-ref"]])
        self.assertNotIn("zlib@1.4", needs[root["bom-ref"]])
        # Every reference leads somewhere, and no two parts share one.
        refs = [c["bom-ref"] for c in bom["components"]] + [root["bom-ref"]]
        self.assertEqual(len(refs), len(set(refs)))
        self.assertEqual(set(needs), set(refs))

    def test_says_what_is_not_known(self):
        self.dependencies.append(dependency("newlib", "2", licenses=[]))
        write(self.files / "share/doc/FVoyager/third-party-licenses/newlib/COPYING", "x")
        code, _, bom = self.make()
        self.assertEqual(code, 0)
        new = next(c for c in bom["components"] if c["name"] == "newlib")
        notes = {p["name"]: p["value"] for p in new["properties"]}
        self.assertEqual((notes["fvoyager:supplier"], notes["fvoyager:license"]), ("unknown", "unknown"))
        msvc = next(c for c in bom["components"] if c["bom-ref"].startswith("msvc"))
        self.assertIn("Visual Studio", {p["name"]: p["value"] for p in msvc["properties"]}["fvoyager:licence-text"])

    def test_fails_for_a_library_not_on_the_list(self):
        write(self.files / "bin/surprise.dll", b"MZ")
        code, text, _ = self.make()
        self.assertEqual(code, 1)
        self.assertIn("bin/surprise.dll belongs to nothing", text)

    def test_fails_for_a_file_of_two_libraries(self):
        self.dependencies[3]["binaries"].append("qt6core.dll")
        code, text, _ = self.make()
        self.assertEqual(code, 1)
        self.assertIn("could be of qt, openssl", text)

    def test_fails_without_a_licence_text(self):
        (self.files / "share/doc/FVoyager/third-party-licenses/openssl/LICENSE").unlink()
        code, text, _ = self.make()
        self.assertEqual(code, 1)
        self.assertIn("the licence text of openssl is missing", text)
        self.assertNotIn("text of zlib", text)

    def test_fails_without_its_own_licence_or_program(self):
        (self.files / "share/doc/FVoyager/LICENSE").unlink()
        (self.files / "share/doc/FVoyager/NOTICES.md").unlink()
        code, text, _ = self.make()
        self.assertEqual(code, 1)
        self.assertIn("FVoyager's own LICENSE", text)
        self.assertIn("NOTICES.md is missing", text)

    def test_fails_without_something_locked(self):
        self.locked = ["qt/6.12.1", "zlib/1.5", "md4c/0.5"]
        code, text, _ = self.make()
        self.assertEqual(code, 1)
        self.assertIn("md4c/0.5 is in x.lock, but not on the list", text)
        self.assertIn("zlib/1.5 is in x.lock", text)
        self.assertNotIn("opengl", text)

    def test_fails_without_exprtk(self):
        self.fetched = []
        code, text, _ = self.make()
        self.assertEqual(code, 1)
        self.assertIn("ExprTk", text)

    def test_version_of_an_untagged_build(self):
        self.zip = write(self.dir / "FVoyager-0.0.post303+gc8a9ac3-windows-x86_64.zip", "x")
        _, _, bom = self.make()
        self.assertEqual(bom["metadata"]["component"]["version"], "0.0.post303+gc8a9ac3")
        self.assertTrue(bom["metadata"]["component"]["purl"].endswith("@0.0.post303%2Bgc8a9ac3"))

    def test_static_program(self):
        """The portable server: one file, with everything built in."""
        server = self.dir / "fvoyager-server-0.1.0-linux-x86_64"
        write(server / "fvoyager-server", ELF)
        write(server / "LICENSE", "BSD")
        write(server / "NOTICES.md", "Qt")
        self.dependencies = [dependency("qt", "6.12.1"), dependency("zlib", "1.4")]
        for name in ("qt", "zlib", "exprtk"):
            write(server / f"third-party-licenses/{name}/LICENSE", name)
        self.files = server
        code, text, bom = self.make("--with", "gcc-runtime=14.2.1", "--name", "fvoyager-server")
        self.assertEqual(code, 0, text)
        gcc = next(c for c in bom["components"] if c["bom-ref"] == "gcc-runtime@14.2.1")
        self.assertEqual(gcc["licenses"], [{"expression": "GPL-3.0-or-later WITH GCC-exception-3.1"}])
        self.assertEqual(bom["metadata"]["component"]["name"], "fvoyager-server")


class Flatpak(Case):
    HDF5 = "https://github.com/HDFGroup/hdf5.git"

    def make(self, dsn: str, hdf5: str = HDF5) -> tuple[int, str, dict]:
        files = self.dir / "files"
        sentry = {"type": "archive", "sha256": "cd" * 32,
                  "url": "https://github.com/getsentry/sentry-native/releases/download/0.17.8/sentry-native.zip"}
        write(files / "manifest.json", json.dumps({
            "id": "x", "runtime": "org.kde.Platform", "runtime-version": "6.10", "runtime-commit": "beef",
            "modules": [
                {"name": "exprtk", "sources": [{"type": "git", "tag": "0.0.3", "commit": "a4",
                                                "url": "https://github.com/ArashPartow/exprtk.git"}]},
                {"name": "hdf5", "sources": [{"type": "git", "commit": "0f",
                                              "url": hdf5}]},
                {"name": "fvoyager", "config-opts": [f"-DFV_SENTRY_DSN_VIEWER={dsn}"],
                 "sources": [sentry, {"type": "dir", "path": "/src"}]}]}))
        write(files / "bin/fvoyager", ELF)
        write(files / "bin/a-script", "#!/bin/sh")
        write(files / "lib/libhdf5.so.310", ELF)
        write(files / "lib/debug/bin/other.debug", ELF)
        write(files / "share/licenses/x/fvoyager/NOTICES.md", "Qt")
        for name in ("exprtk", "hdf5", "fvoyager", "sentry-native"):
            write(files / f"share/licenses/x/{name}/LICENSE", name)
        out = self.dir / "x.cdx.json"
        code, text = self.run_tool("flatpak", "--files", files, "--platform", "linux", "--version", "0.1.0", "--out", out,
                                   write(self.dir / "FVoyager.flatpak", "bundle"))
        return code, text, json.loads(out.read_text(encoding="utf-8"))

    def test_from_the_manifest(self):
        code, text, bom = self.make("")
        self.assertEqual(code, 0, text)
        parts = {c["bom-ref"]: c for c in bom["components"]}
        self.assertEqual(set(parts), {"exprtk@0.0.3", "hdf5@1.14.5", "org.kde.Platform@6.10"})
        self.assertEqual([f["name"] for f in parts["hdf5@1.14.5"]["components"]], ["lib/libhdf5.so.310"])
        # The tag and commit of our manifest, which flatpak-builder does not keep.
        self.assertEqual(parts["hdf5@1.14.5"]["purl"], "pkg:github/hdfgroup/hdf5@hdf5_1.14.5")
        self.assertEqual(parts["hdf5@1.14.5"]["externalReferences"][0]["comment"],
                         "commit 0fe0459fc24d71be13d5f266513c2832b525671b")
        self.assertEqual(parts["org.kde.Platform@6.10"]["type"], "platform")

    def test_fails_without_a_version(self):
        code, text, _ = self.make("", hdf5="https://github.com/fork/hdf5.git")
        self.assertEqual(code, 1)
        self.assertIn("the version of hdf5 is not known", text)

    def test_crash_reports_only_if_built_in(self):
        _, _, bom = self.make("https://key@sentry.io/1")
        self.assertIn("sentry-native@0.17.8", [c["bom-ref"] for c in bom["components"]])


class Table(unittest.TestCase):
    """Every library of the real builds has an entry with a supplier."""

    def check(self, names, what):
        self.assertTrue(names, what)
        missing = sorted(set(names) - set(sbom.TABLE["components"]))
        self.assertEqual(missing, [], f"add to packaging/sbom-components.json ({what})")

    def test_conan_lockfiles(self):
        locks = sorted((REPO / "packaging/conan").glob("*.lock"))
        self.assertEqual(len(locks), 3)
        for lock in locks:
            refs = [r.split("#")[0] for r in json.loads(lock.read_text())["requires"]]
            self.check([r.split("/")[0] for r in refs if not r.endswith("/system")], lock.name)

    def test_flatpak_manifest(self):
        text = next((REPO / "packaging/flatpak").glob("*.yml")).read_text(encoding="utf-8")
        names = re.findall(r"^  - name: (\S+)", text, re.MULTILINE)
        self.assertIn("fvoyager", names)
        names.remove("fvoyager")
        self.check(names, "Flatpak")
        self.assertNotIn("cleanup: ['*']\n    ", text)   # it would remove a licence
        for name in names:
            self.assertTrue(sbom.TABLE["components"][name].get("license") or name == "hdf5", name)

    def test_cmake_downloads(self):
        text = "".join(p.read_text(encoding="utf-8") for p in (REPO / "cmake").glob("*.cmake"))
        self.check(re.findall(r"^\s*fv_fetched\((\S+)", text, re.MULTILINE), "CMake")
        self.assertEqual(len(re.findall(r"^\s*FetchContent_MakeAvailable\(", text, re.MULTILINE)),
                         len(re.findall(r"^\s*fv_fetched\(", text, re.MULTILINE)), "a download without fv_fetched()")

    @unittest.skipUnless(FETCHED, "not run from a build")
    def test_this_build(self):
        for entry in json.loads(FETCHED.read_text(encoding="utf-8")):
            self.check([entry["name"]], "this build")
            self.assertTrue(entry["version"] and entry["url"].startswith("https://"))
            self.assertTrue(any((FETCHED.parent / "fetched-licenses" / entry["name"]).iterdir()))


class Release(Case):
    def gather(self, spoil=None) -> Path:
        names = {
            "FVoyager-windows-x86_64": ["FVoyager-0.1.0-windows-x86_64.exe", "FVoyager-0.1.0-windows-x86_64.zip"],
            "FVoyager-macos-arm64": ["FVoyager-0.1.0-macos-arm64.dmg"],
            "FVoyager-x86_64.flatpak": ["FVoyager.flatpak"],
            "fvoyager-server-linux-x86_64": ["fvoyager-server-0.1.0-linux-x86_64.tar.gz"],
        }
        lists = {"sbom-windows": "FVoyager-0.1.0-windows-x86_64", "sbom-macos": "FVoyager-0.1.0-macos-arm64",
                 "sbom-flatpak": "FVoyager-0.1.0-linux-x86_64", "sbom-server": "fvoyager-server-0.1.0-linux-x86_64"}
        for (folder, files), (list_folder, name) in zip(names.items(), lists.items(), strict=True):
            digests = [hashlib.sha256(write(self.dir / "a" / folder / f, f).read_bytes()).hexdigest() for f in files]
            write(self.dir / "a" / list_folder / f"{name}.cdx.json", json.dumps([{"content": d} for d in digests]))
        write(self.dir / "a/library-sources/library-sources.md", "sources")
        if spoil:
            spoil(self.dir / "a")
        sys.argv = ["release-assets.py", str(self.dir / "a"), str(self.dir / "out"), "v0.1.0"]
        with contextlib.redirect_stdout(io.StringIO()):
            assets.main()
        return self.dir / "out"

    def test_every_package_with_its_sbom(self):
        out = self.gather()
        self.assertEqual(len(list(out.glob("*.cdx.json"))), 4)
        self.assertEqual(len((out / "SHA256SUMS").read_text().splitlines()), 10)
        self.assertIn("`FVoyager-0.1.0-library-sources.md` says", (self.dir / "NOTES.md").read_text())
        self.assertNotIn("cdx.json` |", (self.dir / "NOTES.md").read_text())

    def test_fails_without_an_sbom(self):
        with self.assertRaisesRegex(SystemExit, "SBOM: expected one"):
            self.gather(lambda a: next((a / "sbom-server").iterdir()).unlink())

    def test_fails_with_the_sbom_of_another_build(self):
        with self.assertRaisesRegex(SystemExit, "another build"):
            self.gather(lambda a: write(a / "FVoyager-macos-arm64/FVoyager-0.1.0-macos-arm64.dmg", "rebuilt"))

    def test_fails_without_the_library_sources(self):
        with self.assertRaisesRegex(SystemExit, "sources is missing"):
            self.gather(lambda a: (a / "library-sources/library-sources.md").unlink())


class Sources(Case):
    """packaging/library-sources.py, with a made-up network."""

    def setUp(self):
        super().setUp()
        self.gone: list[str] = []
        patch = unittest.mock.patch.object(sources, "works", lambda url: not any(g in url for g in self.gone))
        patch.start()
        self.addCleanup(patch.stop)

    def component(self, name: str, licenses: list[str], **facts) -> dict:
        return {"type": "library", "name": name, "version": "1.0", "licenses": sbom.license_entries(licenses),
                "purl": f"pkg:conan/{name}@1.0?rrev=abc",
                "externalReferences": [{"type": "source-distribution", "url": f"https://{name}.org/{name}.tar.xz",
                                        "hashes": sbom.hashes("AB" * 32)}]} | facts

    def gather(self, *components) -> str:
        write(self.dir / "a/sbom/x.cdx.json", json.dumps({"components": components}))
        with contextlib.redirect_stdout(io.StringIO()):
            sources.main(self.dir / "a", "v0.1.0")
        return (self.dir / "a/library-sources/library-sources.md").read_text(encoding="utf-8")

    def test_only_what_the_licences_ask_for(self):
        text = self.gather(
            self.component("wcslib", ["LGPL-3.0-or-later"]),
            self.component("eigen", ["MPL-2.0"]),
            self.component("qwt", ["LGPL-2.1-only WITH Qwt-exception-1.0"]),
            self.component("freetype", ["FTL OR GPL-2.0-or-later"]),
            self.component("zlib", ["Zlib"]),
            self.component("gcc", ["GPL-3.0-or-later WITH GCC-exception-3.1"]))
        self.assertEqual(re.findall(r"^## (.*)$", text, re.M), ["eigen 1.0", "qwt 1.0", "wcslib 1.0"])
        self.assertIn(f"<https://eigen.org/eigen.tar.xz>, SHA-256 `{'ab' * 32}`", text)

    def test_the_recipes(self):
        text = self.gather(self.component("wcslib", ["LGPL-3.0-or-later"]), self.component("qt", ["LGPL-3.0-only"]))
        self.assertIn("/COO-Detectors/FVoyager/tree/v0.1.0/conan_dep_recipes/wcslib>", text)
        self.assertIn("`conan download qt/1.0#abc --only-recipe", text)

    def test_a_commit(self):
        for host, page in (("github.com", "/z/libzmq/archive/62fa.tar.gz"),
                           ("gitlab.com", "/api/v4/projects/z%2Flibzmq/repository/archive.tar.gz?sha=62fa")):
            with self.subTest(host):
                (self.dir / "a/library-sources/library-sources.md").unlink(missing_ok=True)
                if (self.dir / "a/library-sources").exists():
                    (self.dir / "a/library-sources").rmdir()
                text = self.gather(self.component("libzmq", ["MPL-2.0"], purl="pkg:github/zeromq/libzmq@v1", externalReferences=[
                    {"type": "source-distribution", "url": f"https://{host}/z/libzmq.git", "comment": "commit 62fa"}]))
                self.assertIn("## libzmq 1.0 (Flatpak)", text)
                self.assertIn(f"<https://{host}{page}>, commit `62fa`", text)
                self.assertNotIn("- Recipe:", text)

    def test_qt_is_taken_from_where_it_stays(self):
        url = "https://download.qt.io/official_releases/qt/6/qt.tar.xz"
        qt = self.component("qt", ["LGPL-3.0-only"], externalReferences=[
            {"type": "source-distribution", "url": url, "hashes": sbom.hashes("ab" * 32)}])
        self.assertIn("/archive/qt/6/qt.tar.xz>", self.gather(qt))

    def test_sourceforge_gives_the_file_not_its_page(self):
        for end in ("", "/download"):
            text = sources.source("qwt", {"url": f"https://sourceforge.net/projects/qwt/files/qwt/6/qwt-6.zip{end}",
                                          "hashes": sbom.hashes("ab" * 32)})
            self.assertIn("<https://downloads.sourceforge.net/project/qwt/qwt/6/qwt-6.zip>", text)

    def test_fails_if_a_source_is_gone_or_unknown(self):
        self.gone = ["wcslib", "qwt"]
        with self.assertRaisesRegex(SystemExit, "qwt: its source is not at .*\nwcslib: its source is not at"):
            self.gather(self.component("wcslib", ["LGPL-3.0-or-later"]), self.component("qwt", ["LGPL-2.1-only"]))
        with self.assertRaisesRegex(SystemExit, "no address"):
            self.gather(self.component("wcslib", ["LGPL-3.0-or-later"], externalReferences=[]))

    def test_fails_for_a_library_the_notices_do_not_name(self):
        with self.assertRaisesRegex(SystemExit, "NOTICES.md does not name libnew"):
            self.gather(self.component("libnew", ["LGPL-2.1-or-later"]))

    def test_the_notices_name_every_such_library(self):
        text = (REPO / "packaging/NOTICES.md").read_text(encoding="utf-8").lower()
        for name in ("qt", "wcslib", "qwt", "glib", "gettext", "libiconv", "zeromq", "eigen"):
            self.assertIn(f"**{name}**", text)
        self.assertIn("based in part on the work of the qwt project", " ".join(text.split()))


if __name__ == "__main__":
    unittest.main()
