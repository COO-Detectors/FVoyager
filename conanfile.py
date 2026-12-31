"""Conan 2 recipe for FVoyager's third-party dependencies.

Used on Windows and macOS, where every dependency (including Qt) comes from
Conan. On Linux, prefer distro packages and configure with the linux-* CMake
presets; this recipe is needed there only for the portable server (below).

Each build has a profile and a lockfile in packaging/conan/ (see the README
there): the profile pins every setting that picks a binary, and the lockfile
pins every dependency's version and recipe revision. DIPlib and wcslib are
not on ConanCenter: their recipes are in conan_dep_recipes/, exported into
the Conan cache first (packaging/conan/deps.py exports every one).

Windows (Visual Studio generator, multi-config):

    python packaging/conan/deps.py export
    conan install . --build=missing -pr:a packaging/conan/windows-msvc --lockfile=packaging/conan/windows-msvc.lock
    cmake --preset conan-default
    cmake --build --preset conan-release

macOS (Apple silicon, Ninja):

    python3 packaging/conan/deps.py export
    conan install . --build=missing -pr:a packaging/conan/macos-armv8 --lockfile=packaging/conan/macos-armv8.lock
    cmake --preset conan-release
    cmake --build --preset conan-release

Portable fvoyager-server for Linux hosts (no viewer, everything static, built
on an old glibc; see docs/BUILDING.md, "Portable fvoyager-server"):

    python3 packaging/conan/deps.py export
    conan install . --build=missing -pr:a packaging/conan/linux-portable-server --lockfile=packaging/conan/linux-portable-server.lock
    cmake --preset conan-release
    cmake --build --preset conan-release --target fvoyager-server

with_viewer=False leaves out Qwt and Qt's GUI modules and configures CMake
with FV_BUILD_VIEWER=OFF (fvcore and fvoyager-server only). With a static Qt
as well (the profile's *:shared=False), it also sets FV_CORE_STATIC=ON, so
fvcore is static and the server is one file (DIPlib and wcslib follow
*:shared=False); every other build keeps them shared.
"""

import json
import os
import subprocess
import tempfile

import yaml

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import copy, rmdir, save
from conan.tools.scm import Git


class FVoyagerRecipe(ConanFile):
    name = "fvoyager"
    package_type = "application"
    settings = "os", "compiler", "build_type", "arch"
    generators = "VirtualRunEnv"

    # with_viewer: the viewer (fvoyager, fvui, the plugins) and what only it
    # needs (Qwt, Qt's GUI modules). False builds fvcore and fvoyager-server.
    options = {"with_viewer": [True, False]}

    default_options = {
        "with_viewer": True,
        # Qt: shared, widgets only, no SQL drivers.
        "qt/*:shared": True,
        "qt/*:with_pq": False,
        "qt/*:with_odbc": False,
        "qt/*:with_mysql": False,
        "qt/*:with_sqlite3": False,
        # HDF5: C++ API is required.
        "hdf5/*:enable_cxx": True,
        # cfitsio: thread-safe, as files are read on worker threads (with
        # pthreads4w on Windows). Without it, reads take turns. The profiles
        # in packaging/conan add a define the recipe leaves out (README.md there).
        "cfitsio/*:threadsafe": True,
    }

    def set_version(self):
        # The last git tag (vX.Y.Z); CMake works out the full version itself.
        try:
            tag = Git(self, self.recipe_folder).run("describe --tags --abbrev=0 --match *[0-9]*")
            self.version = tag.strip().lstrip("vV") or "0.0.0"
        except Exception:
            self.version = "0.0.0"

    def configure(self):
        if not self.options.with_viewer:
            # fvcore and the server use Qt Core only.
            self.options["qt"].gui = False
            self.options["qt"].widgets = False

    def requirements(self):
        # force=True: Qwt's recipe may default to a different Qt; everything
        # must link the same Qt 6.
        self.requires("qt/6.12.1", force=True)
        if self.options.with_viewer:
            self.requires("qwt/6.2.0")
            self.requires("freetype/2.15.0", force=True)
        self.requires("cfitsio/4.6.3")
        self.requires("hdf5/1.14.5")
        self.requires("zeromq/4.3.5")
        self.requires("cppzmq/4.10.0")
        self.requires("tomlplusplus/3.4.0")
        self.requires("cli11/2.4.2")
        self.requires("ceres-solver/2.2.0")
        self.requires("protobuf/5.27.0")
        # Not on ConanCenter: conan_dep_recipes/diplib, exported beforehand
        # (deps.py export), at the version its conandata.yml lists, so the
        # version is written in one place. cmake/FVDependencies.cmake finds
        # it through the DIPlibConfig.cmake that CMakeDeps writes
        # (FV_DIPLIB_PROVIDER=SYSTEM, set below).
        self.requires(self._own_recipe("diplib"))
        # Not on ConanCenter either: conan_dep_recipes/wcslib, likewise at the
        # version its conandata.yml lists. World coordinates from FITS
        # headers; found through the wcslib-config.cmake CMakeDeps writes
        # (target wcslib::wcslib, FV_WCSLIB=ON below).
        self.requires(self._own_recipe("wcslib"))

        #override
        self.requires("libffi/3.4.8", override=True)

        if self.settings.os == "Windows":
            self.requires("zlib/1.4")

    def _own_recipe(self, name):
        """name/version of one of our recipes in conan_dep_recipes/: the
        last version its conandata.yml lists."""
        path = os.path.join(self.recipe_folder, "conan_dep_recipes", name, "conandata.yml")
        with open(path, encoding="utf-8") as f:
            versions = list(yaml.safe_load(f)["sources"])
        return f"{name}/{versions[-1]}"

    def layout(self):
        cmake_layout(self)

    def generate(self):
        CMakeDeps(self).generate()
        toolchain = CMakeToolchain(self)
        toolchain.cache_variables["FV_BUILD_TESTS"] = True
        toolchain.cache_variables["FV_BUILD_VIEWER"] = bool(self.options.with_viewer)
        # DIPlib comes from Conan (our recipe, above): fail rather than
        # quietly build it from source if CMake does not find it.
        toolchain.cache_variables["FV_DIPLIB_PROVIDER"] = "SYSTEM"
        # wcslib comes from Conan (our recipe, above): fail rather than
        # quietly build without world coordinates if CMake does not find it.
        toolchain.cache_variables["FV_WCSLIB"] = "ON"
        # A static Qt (the portable server's *:shared=False) must be linked
        # once: fvcore is then static too (and DIPlib and wcslib, by the same
        # option).
        # Otherwise they stay shared, as usual.
        qt_static = not self.dependencies["qt"].options.shared
        toolchain.cache_variables["FV_CORE_STATIC"] = bool(qt_static and not self.options.with_viewer)
        if self.settings.os == "Windows" and self.options.with_viewer:
            # cmake/FVDeployQt.cmake copies Qt's DLLs and plugins next to
            # fvoyager.exe, so it never picks up another Qt from PATH.
            qt_bin = os.path.join(self.dependencies["qt"].package_folder, "bin")
            toolchain.cache_variables["FV_WINDEPLOYQT"] = os.path.join(qt_bin, "windeployqt.exe").replace("\\", "/")
        if self.settings.os == "Macos":
            # Everything comes from Conan: keep Homebrew's prefixes out of
            # CMake's searches, or find_package (FindQwt, wcslib...) can
            # quietly pick up its copies, which a bundle would then need.
            toolchain.cache_variables["CMAKE_IGNORE_PREFIX_PATH"] = "/opt/homebrew;/usr/local"
            if self.options.with_viewer:
                # cmake/FVMacBundle.cmake puts Qt's plugins into the app.
                toolchain.cache_variables["FV_MACDEPLOYQT"] = os.path.join(
                    self.dependencies["qt"].package_folder, "bin", "macdeployqt")
        # The packages carry these libraries, so their licences go in as well
        # (packaging/FVPackaging.cmake installs the folder), and the SBOM lists
        # them (packaging/sbom.py).
        toolchain.cache_variables["FV_THIRD_PARTY_LICENSES"] = self._collect_licenses().replace("\\", "/")
        self._list_dependencies()
        toolchain.generate()

    def _bundled(self):
        """Every library that may be in a package, those included that a shared
        one has built in, such as Qt's OpenSSL: self.dependencies hides them."""
        nodes = [n for n in self.subgraph.nodes if n.context == "host" and n.recipe != "Consumer" and not n.test]
        return sorted({n.ref.name: n.conanfile for n in nodes}.values(), key=lambda d: d.ref.name)

    def _skipped_licenses(self, dep, folder):
        """Copies the licence texts of a library that is only needed inside
        another one, whose package Conan therefore doesn't fetch: from the
        cache, or else from ConanCenter. Any build of the same recipe revision
        will do, as the texts are the same."""
        ref = dep.ref.repr_notime()

        def conan(command, home=None):
            env = dict(os.environ, CONAN_HOME=home) if home else None
            done = subprocess.run(["conan", *command], env=env, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, text=True)
            return done.stdout.strip() if done.returncode == 0 else ""

        def copy_from(package):
            return package and copy(self, "*", os.path.join(package, "licenses"), folder)

        if copy_from(conan(["cache", "path", f"{ref}:{dep.pref.package_id}"])):
            return
        # In a Conan home of its own: another build in the usual cache could
        # change the package IDs of what uses this library (deps.py, cmd_build).
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as home:
            found = conan(["list", f"{ref}:*", "-p", f"os={self.settings.os}", "-r", "conancenter",
                           "--format=json"], home)
            revisions = [r for recipe in json.loads(found or "{}").get("conancenter", {}).values()
                         if isinstance(recipe, dict) for r in recipe.get("revisions", {}).values()]
            for package_id in sorted(i for r in revisions for i in r.get("packages", {}))[:3]:
                package = f"{ref}:{package_id}"
                conan(["download", package, "-r", "conancenter"], home)
                if copy_from(conan(["cache", "path", package], home)):
                    return
        self.output.warning(f"no licence text for {ref}: neither Conan's cache nor ConanCenter has a build of it")

    def _collect_licenses(self):
        """Gathers the dependencies' licence files in one folder, with a list
        of them all, and returns its path."""
        folder = os.path.join(self.generators_folder, "third-party-licenses")
        rmdir(self, folder)
        lines = ["FVoyager is built with these libraries. Their licence texts are in the folders",
                 "of the same names.", ""]
        for dep in self._bundled():
            licence = dep.license if isinstance(dep.license, str) else ", ".join(dep.license or [])
            lines.append(f"{dep.ref.name} {dep.ref.version}: {licence or 'see its home page'} ({dep.homepage})")
            if dep.package_folder:
                copy(self, "*", os.path.join(dep.package_folder, "licenses"), os.path.join(folder, dep.ref.name))
            else:
                self._skipped_licenses(dep, os.path.join(folder, dep.ref.name))
        save(self, os.path.join(folder, "LIBRARIES.txt"), "\n".join(lines) + "\n")
        return folder

    def _list_dependencies(self):
        """Writes what packaging/sbom.py needs of every dependency to
        dependencies.json in the generators folder."""
        def sources(data):   # conandata.yml nests them by system or in lists
            if isinstance(data, list):
                return [s for d in data for s in sources(d)]
            if not isinstance(data, dict):
                return []
            if "url" in data:
                url = data["url"][0] if isinstance(data["url"], list) else data["url"]
                return [{"url": url, "sha256": data.get("sha256")}]
            return [s for d in data.values() for s in sources(d)]

        entries = []
        for dep in self._bundled():
            version = str(dep.ref.version)
            if version == "system":   # opengl: a part of macOS, not of the package
                continue
            licence = [dep.license] if isinstance(dep.license, str) else list(dep.license or [])
            entries.append({
                "name": dep.ref.name,
                "version": version,
                "revision": dep.ref.revision,
                "licenses": licence,
                "homepage": dep.homepage,
                "description": dep.description,
                "sources": sources(((dep.conan_data or {}).get("sources") or {}).get(version)),
                "requires": sorted(d.ref.name for r, d in dep.dependencies.host.items() if r.direct),
                "shared": str(dep.options.get_safe("shared")) == "True",
                "binaries": self._shared_libraries(dep.package_folder) if dep.package_folder else [],
            })
        save(self, os.path.join(self.generators_folder, "dependencies.json"), json.dumps(entries, indent=1))

    @staticmethod
    def _shared_libraries(folder):
        """The names of the shared libraries and plugins in a package."""
        names = set()
        for path, _, files in os.walk(folder):
            framework = ".framework" in path
            names.update(f for f in files if framework or f.endswith((".dll", ".dylib", ".so")) or ".so." in f)
        return sorted(names)

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()
