# Building FVoyager

Building on Linux from distro packages or in a container, on Windows with
Conan, and how versions are set. Commands are run from the top of the
repository.

## Building on Linux (distro packages)

Requirements: CMake ≥ 3.25, Ninja, a C++20 compiler, and development packages
for Qt 6 (Widgets), Qwt for Qt 6, CFITSIO, HDF5 (C and C++), ZeroMQ and
Protobuf. DIPlib, cppzmq, ExprTk (one header) and CLI11 (headers) are downloaded and built
automatically if they are not installed (see below for choosing where DIPlib
comes from explicitly). Python 3 (≥ 3.10) is needed only for the Python
client and its tests; the C++ build does not use it.

openSUSE Tumbleweed (Ceres Solver, `libceres-devel`, is in the
`science` project's repository, so add that first):

```bash
sudo zypper addrepo --refresh https://download.opensuse.org/repositories/science/openSUSE_Tumbleweed/science.repo
sudo zypper --gpg-auto-import-keys refresh
sudo zypper install cmake ninja gcc-c++ pkg-config qt6-base-devel qwt6-qt6-devel cfitsio-devel libcurl-devel hdf5-devel wcslib-devel tomlplusplus-devel libceres-devel zeromq-devel cppzmq-devel protobuf-devel
```

Fedora (what CI and the `Containerfile` use, Fedora 45; everything is in
the main repositories):

```bash
sudo dnf install cmake ninja-build gcc-c++ pkgconf-pkg-config qt6-qtbase-devel qwt-qt6-devel cfitsio-devel libcurl-devel hdf5-devel wcslib-devel tomlplusplus-devel ceres-solver-devel zeromq-devel cppzmq-devel protobuf-devel
```

Configure, build, test:

```bash
cmake --preset linux-release
```

```bash
cmake --build --preset linux-release
```

```bash
ctest --preset linux-release
```

Python client tests (start the built `fvoyager-test-server` themselves; they
find it under `build/`, or at `$FVOYAGER_TEST_SERVER`, and are skipped when
there is none). CI runs them in both jobs after `ctest`, with the server named
so that a missing one fails the job:

```bash
python3 -m venv .venv && .venv/bin/pip install -e "./python[test]"
```

```bash
.venv/bin/python -m pytest python/tests
```

Run:

```bash
./build/linux-release/bin/fvoyager
```

To have the build on your `PATH` without installing it, link it into a
folder on the `PATH`; FVoyager follows the link to find its plugins and
instrument profiles in the build tree, so each rebuild takes effect at once:

```bash
ln -sf "$PWD/build/linux-release/bin/fvoyager" ~/.local/bin/fvoyager
```

If Qwt is installed somewhere unusual, pass `-DQWT_ROOT=/path/to/qwt`.

On a headless machine, `-DFV_BUILD_VIEWER=OFF` builds only `fvcore`,
`fvoyager-server` and their tests: Qt Core is the only Qt module needed,
and Qwt is not looked for. `fvcore` and DIPlib stay shared libraries;
`-DFV_CORE_STATIC=ON` (which needs the viewer off) makes them static, for
a server built against static dependencies, as the portable build below
does.

### Building in a container (podman)

The `Containerfile` builds, installs and tests FVoyager on Fedora 45 with
the same packages as above, without touching the host:

```bash
podman build -t fvoyager .
```

Add `--build-arg PYTHON_TESTS=1` to run the Python client tests too, or
`--build-arg CMAKE_ARGS=-DFV_WARNINGS_AS_ERRORS=ON` to fail on warnings.
To copy the installed program (`bin/`, `lib64/`) to `./out` instead, for
running on a Fedora 45 host with the same libraries:

```bash
podman build --target artifacts -o out .
```

```bash
./out/bin/fvoyager
```

To run the GUI from the image on a Wayland desktop (use `-e DISPLAY -v
/tmp/.X11-unix:/tmp/.X11-unix` for X11), with the current directory mounted
for files (SELinux labelling is turned off so the container can reach the
display socket):

```bash
podman run --rm -it --userns=keep-id --security-opt label=disable -e WAYLAND_DISPLAY -e XDG_RUNTIME_DIR=/tmp/xdg -v $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY:/tmp/xdg/$WAYLAND_DISPLAY -e QT_QPA_PLATFORM=wayland -v "$PWD":/data -w /data fvoyager fvoyager
```

The Python API inside the container is only reachable from the container
(viewers listen on 127.0.0.1).

### DIPlib: distro package or built from source

`FV_DIPLIB_PROVIDER` controls where DIPlib comes from:

| Value | Behaviour |
|---|---|
| `AUTO` (default) | Use an installed DIPlib ≥ `FV_DIPLIB_MIN_VERSION` (3.5) if found, otherwise build `FV_DIPLIB_GIT_TAG` (3.6.1) from source |
| `SYSTEM` | Installed DIPlib only; configure fails if it is missing |
| `FETCH` | Always build from source, even if DIPlib is installed |

The configure log states which one was used. CI (Fedora) installs no DIPlib
package, so it builds DIPlib from source. To use a distribution's DIPlib
instead, install its development package (on openSUSE, `zypper search
diplib` shows the exact name) and, to make sure it is never silently
rebuilt:

```bash
cmake --fresh --preset linux-release -DFV_DIPLIB_PROVIDER=SYSTEM
```

DIPlib installed outside the standard prefixes is found with
`-DCMAKE_PREFIX_PATH=<prefix>` or `-DDIPlib_DIR=<prefix>/lib64/cmake/DIPlib`.

A DIPlib built from source is installed with FVoyager by `cmake --install`.
Its own install rules put `libDIP.so` in `lib/` whatever the platform's
library folder is, so FVoyager also installs it in its own (`lib64/` on
openSUSE and Fedora), where the installed programs look; the copy in
`lib/` (and DIPlib's headers and CMake files) can be ignored.

The Conan builds (Windows, macOS and the portable server) get DIPlib from
FVoyager's own recipe, since ConanCenter has none: it is in
`conan_dep_recipes/diplib/`, and `conanfile.py` sets `FV_DIPLIB_PROVIDER` to
`SYSTEM` there. See `conan_dep_recipes/README.md` for building it on its own.

### wcslib

wcslib gives world coordinates from FITS headers. It is optional:
`FV_WCSLIB` is `AUTO` (use it if found), `ON` (configure fails without it)
or `OFF`. On Linux it comes from the distro package (`wcslib-devel` or
`wcslib-dev`). ConanCenter has no wcslib either, so the Conan builds take
it from FVoyager's own recipe, `conan_dep_recipes/wcslib/`, which builds
wcslib's C library with CMake (its own autotools build does not work with
MSVC); `conanfile.py` sets `FV_WCSLIB=ON` there.

## Building on Windows (Conan)

Requirements: Visual Studio 2022, CMake ≥ 3.25, Python 3.10+ for Conan and the
Python client, and Conan 2 (`pip install conan`).
All C++ dependencies, including Qt, are built by Conan. The first build of Qt
takes a long time; set `CONAN_HOME` to a short path such as `C:\c` to avoid
path-length failures.

```bash
python packaging/conan/deps.py export
```

```bash
conan install . --build=missing -pr:a packaging/conan/windows-msvc --lockfile=packaging/conan/windows-msvc.lock
```

DIPlib and wcslib come from FVoyager's own recipes, so they are exported
into the Conan cache first (`deps.py export` exports each of our recipes,
at the version its `conandata.yml` lists). The profile pins the compiler (Visual Studio 2022 17.14), C++20
and Release, and the lockfile every dependency's version; with a different
Visual Studio, add e.g. `-s:a compiler.version=193`. See
[packaging/conan/README.md](https://github.com/COO-Detectors/FVoyager/blob/main/packaging/conan/README.md) for both, for
how to update a lockfile, and for the prebuilt dependencies CI uses, which
you can fetch instead of building them (`packaging/conan/deps.py fetch`).

```bash
cmake --preset conan-default
```

(With a Ninja profile, `tools.cmake.cmaketoolchain:generator=Ninja`, the
configure preset is `conan-release` and the build goes to `build\Release`.)

```bash
cmake --build --preset conan-release
```

The build runs `windeployqt` (`cmake/FVDeployQt.cmake`), which copies Qt's
DLLs and plugins next to `fvoyager.exe`, so the app starts from the build tree
even when another Qt (MiKTeX, Anaconda, ...) is on `PATH`. `cmake --install`
does the same in the install prefix, and adds the other DLLs FVoyager needs
([Packages](#windows)). Set `-DFV_DEPLOY_QT=OFF` to skip both.

`fvoyager.exe` is a GUI program, so no console window opens with it. Started
from a terminal it still prints there (`--version`, `--list-plugins`), but the
shell does not wait for it: the prompt comes back first. `start /wait fvoyager
--self-test` in `cmd` waits.

Run tests with the Conan runtime environment so the remaining Conan DLLs are
found. From PowerShell (the script is under `build\generators` or
`build\Release\generators`, depending on the generator):

```powershell
. .\build\Release\generators\conanrun.ps1; ctest --preset conan-release
```

## Building on macOS (Conan)

As on Windows, every dependency, Qt included, is built by Conan; Homebrew is
not used, even where it is installed. Requirements: Xcode or its Command
Line Tools (Apple clang), CMake ≥ 3.25, Python 3.10+ for Conan and the
Python client, and Conan 2 and Ninja (`pip install conan ninja`). Builds are
for Apple silicon (arm64). The first build of Qt takes a long time.

```bash
python3 packaging/conan/deps.py export
```

```bash
conan install . --build=missing -pr:a packaging/conan/macos-armv8 --lockfile=packaging/conan/macos-armv8.lock
```

The profile pins the compiler and SDK to Xcode 16.4's (Apple clang 17, macOS
SDK 15.5), which CI uses; with another Xcode, add its versions, e.g. `-s:a
compiler.version=21 -s:a os.sdk_version=26.5` (`xcrun --show-sdk-version`
gives the SDK's). Use an SDK no newer than the macOS you build on: Conan's
dependencies take what the SDK declares, and can then call functions the
running macOS lacks. It
also sets the deployment target (`os.version=14.0`, the oldest macOS the
build runs on) and the Ninja generator. `conanfile.py` keeps Homebrew's prefixes (`/opt/homebrew`,
`/usr/local`) out of CMake's searches, so nothing of Homebrew's is linked.

```bash
cmake --preset conan-release
```

```bash
cmake --build --preset conan-release
```

```bash
source build/Release/generators/conanrun.sh && ctest --preset conan-release
```

The build tree has the Linux layout (`bin/`, `lib/fvoyager/plugins`); an
install or a package has `FVoyager.app` ([Packages](#macos)). For the Python
client tests, install
the client into a virtual environment of an ordinary Python (not Conan's)
and point `FVOYAGER_TEST_SERVER` at `build/Release/bin/fvoyager-test-server`.

## Skipped tests

Some tests need more than the build does: wcslib, or an installed locale with a
decimal comma (Fedora: `glibc-langpack-de`). Without it they are skipped, and
`ctest` names their executable as *Skipped*, though its other tests did run;
`ctest -V` says which was skipped and why. With `FV_TEST_NO_SKIPS=1` in the
environment, as in CI, a skipped test fails instead.

## Checks

Beside the tests, CI's *Checks* job looks for mistakes in four ways, and
reports API changes. Each can be run here too.

**Sanitizers and coverage.** The `linux-checks` preset builds FVoyager's own
code with AddressSanitizer, UndefinedBehaviorSanitizer and libstdc++'s
assertions, which stop a program at a memory error, undefined behaviour or an
out-of-range index, and counts the lines that run. It is several times slower
than a release build, so use it for testing only:

```bash
cmake --preset linux-checks && cmake --build --preset linux-checks
```

```bash
QT_QPA_PLATFORM=offscreen ctest --preset linux-checks
```

The few sources that use Protobuf directly are built without AddressSanitizer,
which changes how its headers lay out messages. `tests/lsan.supp`, which the
test preset passes on, names the leaks inside libraries that are not ours to
fix.
Building DIPlib is most of the first build; an installed one can be used
instead (above). The coverage report, after the tests (needs `gcovr`):

```bash
mkdir -p coverage && gcovr -f src/ -f plugins/ --html-details coverage/index.html
```

CI shows the totals in the run's summary and keeps the report as the
*coverage* artifact. No minimum is asked for.

After each successful *Checks* job on `main`, `tools/badges.py` turns the
coverage and the [API report](#api-changes) into the README's badges. CI
commits them to the branch `badges`, where shields.io reads them. The API
badge is about the latest change to `main` only.

**clang-tidy** reads the C++ code for likely bugs, with the checks chosen in
`.clang-tidy`. It needs the `linux-checks` build, for the compiler flags and
the generated files. In a pull request CI checks only the sources it changes:

```bash
run-clang-tidy -quiet -p build/linux-checks 'src/core/Trim[.]cpp$'
```

**ruff** does the same for the Python code (settings in
`python/pyproject.toml`):

```bash
.venv/bin/pip install -e "./python[checks]"
```

```bash
.venv/bin/ruff check python
```

### API changes

From version 1.0 on, everything of one major version is meant to work
together. Until then the interfaces may change freely, so this check only
reports. In the *Checks* job, `tools/api_report.sh` compares a pull request
with the branch it goes to (and each commit on `main` with the one before) and
lists the changes in the run's summary, with a warning for each interface that
changed incompatibly:

- **The protocol** between viewer, server and Python client:
  [buf](https://buf.build/docs/breaking/) looks for messages and fields of
  `fvoyager.proto` that were removed, renumbered or retyped (`buf.yaml`).
- **The Python API:** [griffe](https://mkdocstrings.github.io/griffe/) looks
  for public names and parameters of the `fvoyager` package that were removed
  or changed.
- **The plugin API:** `tools/plugin_api.py` has
  [ABI Compliance Checker](https://lvc.github.io/abi-compliance-checker/)
  compare the built libraries, for the headers named in
  `tools/plugin_surface.h`. *Breaking* changes are those a plugin's source may
  have to follow. *Binary only* changes leave the source as it is, but a plugin
  has to be rebuilt. The job on `main` keeps the data of its build in CI's
  cache, and pull requests are compared with that. If a pull request's own base
  is not there yet, the latest one is used, and the summary says so.

They compare declarations, not behaviour: a function that now does something
else under the same name is not found. For plugins, neither are a default
argument that was removed, a field put before others in a struct that is filled
as `Name{a, b}`, or changes to macros, templates and functions that are only
in a header. A class of virtual functions is only seen if the library defines
one of them, which is why `Plugin`'s destructor is in `PluginManager.cpp`: do
the same for new interfaces. A new argument with a default is listed as
breaking, though a plugin's source compiles as before.

To compare two versions here, build each of them with the `linux-checks`
preset (a `linux-release` build will do too, but compare like with like), and
save each one's plugin API. It needs buf, griffe, `abi-dumper` and
`abi-compliance-checker` (packages of those names on Fedora):

```bash
.venv/bin/pip install buf-bin griffe
```

```bash
tools/plugin_api.py dump build/linux-checks build/plugin-api/new
```

With the older version's in `build/plugin-api/old`:

```bash
BUF=.venv/bin/buf GRIFFE=.venv/bin/griffe tools/api_report.sh origin/main build/plugin-api/old build/plugin-api/new
```

## Building the manual

The manual (`docs/`) is written in Markdown and built with Sphinx and MyST;
the C++ API pages come from Doxygen through Breathe, and the Python API
pages from the `fvoyager` package's docstrings. Install the tools, and
doxygen from your distribution (`zypper install doxygen` on openSUSE,
`dnf install doxygen` on Fedora), then build:

```bash
python3 -m venv .venv-docs && .venv-docs/bin/pip install -r docs/requirements.txt
```

```bash
.venv-docs/bin/sphinx-build -b html docs docs/_build/html
```

Open `docs/_build/html/index.html`. Without doxygen the C++ API pages are
empty. From a CMake build configured with `-DFV_BUILD_DOCS=ON`, `cmake
--build <dir> --target docs` does the same into `<dir>/docs/html`. The
*Docs* CI workflow builds it on every push and publishes it to GitHub
Pages from `main` (Settings ▸ Pages ▸ Source: *GitHub Actions*).

### The manual's pictures

The pictures of the viewer in `docs/images/` are made by a script, so that they
can be made again when the window changes. It starts the viewer without a
display for each one, with made-up data and settings of its own, and works it
through the Python API and a small plugin built only for this:

```bash
cmake --build --preset linux-release --target fvoyager_screenshots
```

```bash
.venv/bin/python docs/screenshots/make.py
```

Name some (`make.py histogram fft`) to make only those. Each is a function in
`make.py`; look at the new pictures before committing them.

## Packages

Everything for packaging is in `packaging/`: the CPack setup
(`FVPackaging.cmake`), the AppStream metadata template, the Windows and
macOS icons (`icons/`, made from `data/icons` by `make_platform_icons.py`),
and the recipes for the formats CPack does not make. The application ID is
`io.github.coo_detectors.FVoyager` (`FV_APP_ID`): the desktop entry, icon,
AppStream file and MIME types (`share/mime/packages/`, from
`data/fvoyager-mime.xml`) are installed under that name. On macOS the bundle ID
is `io.github.coo-detectors.FVoyager`, as underscores are not allowed there. The MIME file adds
the types the shared database lacks: NumPy `.npy` (`application/x-npy`, by
name and by its magic bytes), MATLAB MAT-files (`application/x-matlab-data`)
and compressed FITS by name (`*.fits.gz`, `*.fits.fz`, as
`application/fits`); FITS and HDF5 are in the shared database already.
Native packages run `update-mime-database` after installing; Flatpak exports
the file itself.

From a configured build, CPack packs the install tree:

```bash
cmake --build --preset linux-release --target package
```

The defaults are a setup `.exe` (NSIS) and a portable `.zip` on Windows, a
`.dmg` on macOS and a `.tar.gz` on Linux, each with a `.sha256` beside it;
`cpack -G <generator>` in the build folder picks another. `cpack --config
CPackSourceConfig.cmake` makes a source tarball. The Windows and macOS
packages are self-contained (below); the Linux `.tar.gz` uses the
distribution's libraries. An AppImage and a conda package are planned
(`docs/DESIGN.md` §10, "Packaging").

(sboms)=
### SBOMs

Each package has a software bill of materials, a list for programs to read of
the libraries it is made of: `<package>.cdx.json`, CycloneDX 1.6. The *Packages*
workflow writes it with `packaging/sbom.py`, from what the build itself records:

| Package | Listed from |
|---|---|
| Windows, macOS, portable server | `dependencies.json`, which `conanfile.py` writes on `conan install`, and `fetched-libraries.json`, which CMake writes for what it downloads (`cmake/FVFetched.cmake`) |
| Flatpak | its manifest, as `flatpak-builder` leaves it in the package |

For each library it gives the version, supplier, licence, source and its
checksum, what it depends on, and the files it has in the package with their
SHA-256. What is not known is stated as unknown; that goes for the libraries that
others carry in their own sources, as Qt does. Tools that
only take part in the build are not listed.

The job fails if

- a program or library in the package belongs to nothing on the list;
- something in Conan's lockfile is not on the list, as what is built into
  another library leaves no file to notice it by;
- a licence text is missing from the package. `conanfile.py` takes those of
  libraries that are built into another one, such as Qt's OpenSSL, from
  Conan's cache, or else from any build of the same version on ConanCenter.
  `conan install` warns if it finds neither, for example without a network;
- `NOTICES.md` is missing.

For a new dependency, add its supplier to `packaging/sbom-components.json` (the
test `packaging.sbom` asks for it), and call `fv_fetched()` if CMake downloads it.

### Notices and library sources

`packaging/NOTICES.md` is what the LGPL, Qwt's licence and the MPL ask to tell users: which
libraries FVoyager uses under them, where their licences and sources are, and
how to use a changed one. It is in every package, in the viewer under Help ▸
Licences, and in the manual. A new library under such a licence
has to be named there: the release step fails otherwise.

`packaging/library-sources.py` makes the list of where the sources of those
libraries are, which goes with each release: the exact archives or commits
that the SBOMs name, and the Conan recipes, whose patches belong to the source. It
fails if an address does not work. FVoyager has to see that the sources stay available for as long
as its packages do, so if one disappears later, put another address, or a copy, in
the release.

The *Packages* workflow builds the Windows, macOS, Flatpak and portable
server packages and keeps them as artifacts. It runs for release tags,
`vX.Y.Z` and pre-releases such as `vX.Y.Z-alpha.1`, and when started by
hand (Actions ▸ Packages ▸ Run workflow), e.g. to try a change to
`packaging/`.

### Releases

1. Check that CI has passed on the commit, and tag it (see
   [Versions](#versions)):

   ```bash
   git tag -a v0.1.0-alpha.1 -m "FVoyager 0.1.0 alpha 1"
   ```
   ```bash
   git push origin v0.1.0-alpha.1
   ```

2. The *Packages* workflow builds and checks every package, which takes about an hour.
   If all pass, it makes a draft release with the packages, their
   [SBOMs](#sboms), the list of the libraries' sources and `SHA256SUMS`
   (`packaging/release-assets.py`), and the pull requests merged since the
   last release. Tags with a suffix are marked as pre-releases.
3. Read the draft under *Releases* on GitHub, edit its text and publish it.
   Only people who can write to the repository see it before that.

If a package fails, run the failed jobs again; the draft is made once all have
passed. While it is a draft, running the workflow again for the tag replaces its
files. A published release is never changed: fix the problem and tag a new version.

### Windows

After the [Conan build](#building-on-windows-conan), with
[NSIS](https://nsis.sourceforge.io) installed:

```bash
cmake --build --preset conan-release --target package
```

This writes `FVoyager-<version>-windows-x86_64.exe`, an installer (for all
users, with a Start menu entry, an uninstaller and an offer to add FVoyager
to `PATH`; an earlier version is removed first), and the same files as a
`.zip` to unpack anywhere, into `build\`. Both hold `fvoyager.exe`,
`fvoyager-server.exe`, the plugins and the profiles, and every DLL they need
that is not part of Windows 10 or later:

- Qt and its plugins, by `windeployqt` (`cmake/FVDeployQt.cmake`);
- the MSVC runtime, OpenMP's `vcomp140.dll` included, as plain DLLs beside
  the programs, so there is no redistributable to install;
- the rest from Conan's packages: `cmake/FVInstallDlls.cmake` follows each
  file's imports (`dumpbin`), and the install fails if one is not found.

The libraries' licences are in `share\doc\FVoyager\third-party-licenses`, and
`NOTICES.md` beside that folder.

To check a package, unpack or install it and run:

```powershell
packaging\check-windows-package.ps1 <folder>
```

It checks that every DLL needed is in the package or part of Windows, then
runs `--version` and `--self-test` with only Windows on `PATH`, and that
every bundled plugin loads. The packages are not signed, so Windows
SmartScreen warns about them ([Getting
started](manual/getting-started.md#installing)).

### macOS

After the [Conan build](#building-on-macos-conan):

```bash
cmake --build --preset conan-release --target package
```

This writes `build/Release/FVoyager-<version>-macos-arm64.dmg`, holding
`FVoyager.app` for Apple silicon and the macOS version the profile names
(14.0) or later. In `FVoyager.app/Contents`:

| Folder | Holds |
|---|---|
| `MacOS/` | `fvoyager` and `fvoyager-server` |
| `Frameworks/` | `fvcore`, `fvui`, Qt and every other library |
| `PlugIns/fvoyager/` | FVoyager's plugins; Qt's are beside it |
| `Resources/` | the icon, `qt.conf`, the profiles, licences |

`cmake/FVMacBundleInstall.cmake` makes it self-contained on install:
`macdeployqt` brings in Qt and its plugins, and the script itself the
libraries from Conan, which `macdeployqt` does not find. It fails if a
library is missing. Configure with `-DFV_MACOS_BUNDLE=OFF` to install the
Linux layout instead.

```bash
packaging/check-macos-package.sh build/Release/FVoyager-*-macos-arm64.dmg
```

checks that every library named is in the app or part of macOS, that the
signature is intact, that `--version` and `--self-test` run, and that every
bundled plugin loads.

The app is signed *ad hoc*: enough for Apple silicon to run it, but it names
no developer, and it is not notarized. macOS therefore refuses to open a
downloaded copy until the user allows it ([Getting
started](manual/getting-started.md#installing)). Signing with a Developer ID
and notarizing need an Apple Developer account and are not set up.

### Portable fvoyager-server

One static `fvoyager-server` binary to copy onto Linux hosts such as
cluster nodes, with nothing to install there: it runs on Ubuntu 22.04,
Debian 12, RHEL/Rocky 8 and anything newer (x86_64). The *Packages*
workflow builds it (job `portable-server`) and runs it on bare images of
those distributions. To build it yourself, in the same image as CI
(podman, from the repository root):

```bash
podman run --rm -it -v "$PWD":/src:Z -w /src quay.io/pypa/manylinux_2_28_x86_64 bash
```

Then, inside it:

```bash
/opt/python/cp312-cp312/bin/python -m venv /opt/conan && /opt/conan/bin/pip install -r packaging/conan/requirements.txt ninja && export PATH=/opt/conan/bin:$PATH
```

```bash
python packaging/conan/deps.py export && conan install . --build=missing -pr:a packaging/conan/linux-portable-server --lockfile=packaging/conan/linux-portable-server.lock
```

```bash
cmake --preset conan-release && cmake --build --preset conan-release && ctest --preset conan-release
```

The binary is `build/Release/bin/fvoyager-server`; the workflow packs it with
FVoyager's licence, `packaging/NOTICES.md` and the licences of the libraries in it. How it works:

- The image is manylinux_2_28 (AlmaLinux 8, glibc 2.28), so the binary
  needs no newer glibc than that. Its gcc-toolset compiler links the parts
  of libstdc++ newer than the system's into the binary, and the rest comes
  from the host's `libstdc++.so.6`, which every distribution has.
- The profile `packaging/conan/linux-portable-server` builds every Conan
  dependency static, DIPlib and wcslib included, with the recipe's `with_viewer=False`:
  no Qwt, and Qt without GUI or Widgets. The recipe passes
  `FV_BUILD_VIEWER=OFF` to CMake, and, since Qt is static,
  `FV_CORE_STATIC=ON`, which makes `fvcore` static too (every other build
  keeps it and DIPlib shared). It names the image's compiler (gcc-toolset-14)
  and comes with a lockfile, as for Windows and macOS.
- DIPlib is built without OpenMP (`diplib/*:multithreading=False` in the
  profile), since `libgomp` is missing on many hosts; `fvcore` builds its
  tiles on its own threads.
- wcslib (LGPL-3.0) is linked in statically, from FVoyager's own recipe,
  so files on the server give world coordinates from their headers. Qt
  (LGPL-3.0) is static there too.
- Qt is built with `compiler.cppstd=gnu20` (in the profile): on GCC it
  needs `__int128`, which strict `-std=c++20` turns off.

The first build compiles Qt Core and the other libraries and takes a while;
Conan keeps them in its cache (`~/.conan2`, lost with the container unless
you mount it).

#### Building with a changed library

Qt and wcslib are under the LGPL, so anyone may change them and build the server
with their own version. Each is built by a recipe, which can take a patch. Start in
the image as above, up to and including `deps.py export`.

1. Get the recipe. wcslib's is in `conan_dep_recipes/wcslib`. For Qt, fetch the one
   that the lockfile names, and copy its two folders into one of your own:

   ```bash
   conan download "qt/<version>#<revision>" --only-recipe -r conancenter
   ```

   ```bash
   mkdir qt-recipe && cp -r "$(conan cache path "qt/<version>#<revision>")"/. "$(conan cache path "qt/<version>#<revision>" --folder=export_source)"/. qt-recipe/
   ```

2. Point it to your version: change the `url` and `sha256` in `conandata.yml` to
   those of your own source archive. For a small change to Qt, you can instead add
   a patch beside the ones its recipe has.
3. Export it, with the version that `conanfile.py` asks for:

   ```bash
   conan export <recipe folder> --version <version>
   ```

4. Install without the lockfile, which names the recipes as they were
   before, and build as usual:

   ```bash
   conan install . --build=missing -pr:a packaging/conan/linux-portable-server --lockfile=""
   ```

   ```bash
   cmake --preset conan-release && cmake --build --preset conan-release
   ```

The same works on Windows and macOS with their profiles, though there Qt and
wcslib are files of their own, which can also just be replaced.

### Flatpak

`packaging/flatpak/io.github.coo_detectors.FVoyager.yml` builds FVoyager
from this checkout on the KDE runtime, which brings Qt; the other libraries
are built as modules from pinned release tags. With `flatpak-builder`
installed, from the repository root:

```bash
flatpak install --user flathub org.kde.Sdk//6.10 org.kde.Platform//6.10
```

```bash
flatpak-builder --user --install --force-clean build/flatpak packaging/flatpak/io.github.coo_detectors.FVoyager.yml
```

```bash
flatpak run io.github.coo_detectors.FVoyager
```

The first build takes a while (HDF5, Protobuf, Ceres and DIPlib among
others); later ones reuse the modules from `.flatpak-builder/`. The app gets
host file access (opening a file also reads its neighbours), the network
(the Python API and server connections) and the SSH agent. The *Packages*
workflow builds it in CI and keeps the `.flatpak` bundle as an artifact:
`flatpak install --user FVoyager.flatpak` installs it. The job
installs the bundle too, and checks that the programs run and every plugin loads.

## The plugin SDK

For plugins built outside this tree, the headers and a CMake package are
installed as a component of their own, after a plain install:

```bash
cmake --install build/linux-release --prefix <prefix> --component Development
```

No package contains it. [Writing a plugin](developer/plugins.md) and
[Adding a file format](developer/format-plugins.md) have the rest.
The test `sdk.plugin` installs both parts in the build folder and builds
`examples/plugin` and `examples/format` against them; it is not there on macOS when the
viewer is built as an application bundle, the default.

## Crash reports

The released packages can send crash reports to [sentry.io](https://sentry.io)
(what they hold and when they are sent:
[Crash reports](manual/crash-reports.md)). A build sends them only if it is told
where to, with the DSN of a Sentry project; without one, as in every build from
source, the feature is left out and Sentry's library is not even downloaded:

```bash
cmake --preset linux-release -DFV_SENTRY_DSN_VIEWER=https://KEY@HOST/1 -DFV_SENTRY_DSN_SERVER=https://KEY@HOST/2
```

On Linux this needs libcurl's headers (`libcurl-devel`). The library is
[sentry-native](https://github.com/getsentry/sentry-native), at the version
pinned in `cmake/FVSentry.cmake` and, for Flatpak, again in its manifest: change
both together.

**Trying it.** `fvoyager --crash-test` and `fvoyager-server --crash-test`
crash on purpose, if reports are on (`--set reports.send=yes`,
`--send-reports true`). To see reports without sending them anywhere, build with
`FV_SENTRY_DSN_VIEWER=http://viewer@127.0.0.1:8797/1` and
`FV_SENTRY_DSN_SERVER=http://server@127.0.0.1:8797/2`: `ctest` then also runs
`reporting.crashes` (`tests/check_crash_reports.py`), which receives them on this
computer and checks what is in them. CI's Linux job builds this way.

**The packages.** The *Packages* workflow takes these from the repository's
settings (Secrets and variables ▸ Actions). With none set, the packages are
built without crash reports.

| Name | Kind | What |
|---|---|---|
| `SENTRY_DSN_VIEWER`, `SENTRY_DSN_SERVER` | variable | The two projects' DSNs. Not secret: they are in every package |
| `SENTRY_ORG` | variable | The organisation's short name |
| `SENTRY_PROJECT_VIEWER`, `SENTRY_PROJECT_SERVER` | variable | The projects' short names, if not `fvoyager-viewer` and `fvoyager-server` |
| `SENTRY_AUTH_TOKEN` | **secret** | An organisation token, to upload symbols |

**Symbols.** Without the build's debug symbols a report shows addresses instead
of functions. `FV_DEBUG_SYMBOLS=ON` keeps them in an optimised build (Flatpak
does so by itself), and `packaging/upload-symbols.py` sends them to Sentry; they
are not in the packages.

## Versions

Versions come from git tags: tag a release `vX.Y.Z` (`git tag -a v0.2.0
-m "FVoyager 0.2.0"`). The viewer (`cmake/FVGitVersion.cmake`, at
configure time) and the Python package (setuptools-scm, at install time)
then both report `X.Y.Z` on that commit, `X.Y.Z.postN+g<hash>` N commits
after it, with `.dYYYYMMDD` added for uncommitted changes. A pre-release
tag keeps its suffix, in Python's short form: `v0.2.0-alpha.1` gives
`0.2.0a1`, `v0.2.0-beta.1` gives `0.2.0b1` and `v0.2.0-rc.1` gives
`0.2.0rc1`. Only numbers fit in the Windows file version, the macOS bundle
version and the library versions, which stay at `0.2.0`. Before the first
tag the version is `0.0.postN+g<hash>`. A `git archive` tarball keeps its
version in `.git_archival.txt`; `-DFV_VERSION=…` overrides it for
packaging. A shallow clone without tags gets `0.0.post…`: fetch the tags
(`git fetch --tags`, or `fetch-depth: 0` in CI).
