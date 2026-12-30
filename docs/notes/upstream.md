# Fixes and recipes to send upstream

What FVoyager patches, works around or packages itself because another project does
not (yet) have it. Each entry says what to send, where, and what can be removed here
once it is accepted. Not part of the manual (`docs/conf.py` leaves this folder out).

*Checked against the projects' current code on 2026-12-30.* Add an entry with every new
patch or workaround, and change its state when something is sent or released.

## At a glance

| # | Project | What | State |
|---|---|---|---|
| [1](#1-diplib-fft-of-real-images-with-an-odd-size) | DIPlib | FFT of real images with an odd size is wrong | Report written, not sent |
| [2](#2-diplib-eha-reaches-the-resource-compiler) | DIPlib | `/EHa` breaks the Ninja build on Windows | Patched here, not sent |
| [3](#3-z5-chunks-that-are-cut-off) | z5 | Cut-off chunks give wrong pixels or a crash | Patched here, not sent |
| [4](#4-z5-reading-part-of-a-shard) | z5 | Shards are read whole | Not written |
| [5](#5-cfitsio-cmake-package-does-not-find-curl) | CFITSIO | CMake package does not find CURL | Worked around, not sent |
| [6](#6-cfitsio-fits_convert_hdr2str-depends-on-keyword-order) | CFITSIO | `fits_convert_hdr2str` fails on valid headers | Worked around, not sent |
| [7](#7-wcslib-use-as-a-windows-dll) | wcslib | Use as a Windows DLL | Worked around, not sent |
| [8](#8-ceres-crash-in-the-covariance) | Ceres | Crash in the covariance | Worked around, needs an example |
| [9](#9-cfitsio-thread-safe-builds) | ConanCenter: cfitsio | `threadsafe=True` is not always thread-safe | Worked around, not sent |
| [10](#10-diplib) | ConanCenter: diplib | New recipe | Recipe here; an earlier pull request was closed as stale |
| [11](#11-wcslib) | ConanCenter: wcslib | New recipe | Recipe here; asked for there since 2020 |
| [12](#12-z5) | ConanCenter: z5 | New recipe | Recipe here; wait for a z5 release |

**Suggested order:** 1 and 9 first. Both make results or behaviour wrong without a
message, and both are ready or nearly so. Then 3 and 5, which are small. 10 and 11 are
the most work to get accepted.

## Fixes to libraries

### 1. DIPlib: FFT of real images with an odd size

The highest frequencies come out conjugated, and in 2-D their magnitude is wrong too.

- **Send:** an issue at <https://github.com/DIPlib/diplib/issues>, or a pull request with
  its one-line fix. The text and an example are in
  [diplib-odd-fft-report.md](diplib-odd-fft-report.md).
- **Upstream now:** `ShiftCornerToCenterHalfLine()` in `master` still starts its loop at 1.
  No report found.
- **Before a pull request:** run DIPlib's own tests with the change.
- **Then remove:** `transform()` in `src/core/Fourier.cpp` passing odd sizes as complex data.

### 2. DIPlib: `/EHa` reaches the resource compiler

`tools/compiler_flags.cmake` uses `add_definitions(/EHa)`, which applies to every
language. With the Ninja generator it reaches `rc.exe`, and the bundled libtiff's
version resource fails with RC1106.

- **Send:** a pull request to DIPlib with
  `add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/EHa>)`.
- **Upstream now:** unchanged in `master`. A comment there says the flag is wanted only for
  MATLAB, so the maintainers may prefer to drop it for other builds.
- **Then remove:** `cmake/patches/diplib_eha_cxx_only.cmake`, its `PATCH_COMMAND` in
  `cmake/FVDependencies.cmake`, and `conan_dep_recipes/diplib/patches/`.

### 3. z5: chunks that are cut off

A chunk that is too short, as a failed copy leaves it, is not always refused:
uncompressed and empty Zstandard chunks leave what was in the buffer before, and Blosc
reads past the end of the data (an empty chunk crashes).

- **Send:** a pull request to <https://github.com/constantinpape/z5> with
  `conan_dep_recipes/z5/patches/3.0.2.20261225-0001-short-chunks.patch`.
- **Upstream now:** not in `main` (`b2daf04`, 2026-12-25). No report found.
- **Before a pull request:** run z5's own tests, N5 above all, which shares some of the
  code and was not tested; add a test for each case (`test_package` here has them).
- **Then remove:** the patch, by taking a z5 version that has the fix.

### 4. z5: reading part of a shard

z5 reads a whole shard however little of it is asked for. That is slow for large shards
and hardly usable over a network (`format-plugins-design.md`, "Reading Zarr with z5").

- **Send:** first an issue, to agree on the design: the storage interface would need a
  call that reads a range of bytes, for the shard's index and then the chunks wanted.
- **Wait for:** the Zarr plugin, which will show what it needs.

### 5. CFITSIO: CMake package does not find CURL

Where CFITSIO was built against curl's own CMake package, its exported targets link
`CURL::libcurl_shared`, but its package file never looks for CURL. Configuring a project
that uses it fails with "target was not found" (seen in the Flatpak).

- **Send:** a pull request to <https://github.com/HEASARC/cfitsio>: `find_dependency(CURL)`
  in `cmake/cfitsioConfig.cmake`, when built with curl. Its thread library may need the
  same (not checked).
- **Upstream now:** in `develop` that file still only includes `cfitsioTargets.cmake`.
- **Then remove:** `find_package(CURL QUIET)` before CFITSIO in `cmake/FVDependencies.cmake`,
  once the oldest CFITSIO we support has it.

### 6. CFITSIO: `fits_convert_hdr2str` depends on keyword order

It fails on a valid tile-compressed image whose `BSCALE` and `BZERO` come before
`ZIMAGE`, as in LSST test-stand files: status 252, "1st key not SIMPLE or XTENSION".

- **Send:** an issue to CFITSIO with [cfitsio-hdr2str-order.c](cfitsio-hdr2str-order.c),
  which writes a Rice-compressed unsigned 16-bit image, moves those two cards before
  `ZIMAGE`, and calls the function.
- **Upstream now:** reproduced that way with 4.7.0. 4.8.0 (2026-12-16) not tried. No
  report found.
- **Here:** `uncompressedImageHeader()` translates the header itself. It would probably stay
  even with a fix, as distributions keep old versions for years.

### 7. wcslib: use as a Windows DLL

- **Data in a DLL:** the headers do not mark data such as `wcs_errmsg[]` with
  `__declspec(dllimport)`, so programs cannot reach it.
- **A name clash:** wcslib's `wcsset()` is also an old name in Microsoft's C runtime, so
  `wcs.h` does not compile there without `_CRT_DECLARE_NONSTDC_NAMES=0`.
- **No build for MSVC:** its build is autotools only.

- **Send:** a message to wcslib's author, asking whether these are wanted. wcslib has no
  public issue tracker that we know of. The build could be offered as our
  `conan_dep_recipes/wcslib/CMakeLists.txt`.
- **Here:** the define at the top of `src/core/Wcs.cpp`, and `errorText()` in the same file.

### 8. Ceres: crash in the covariance

`ceres::Covariance` (2.2.0, `DENSE_SVD`) crashed where the model is not finite, found when
fitting a histogram with filled bins very far from the peak.

- **Before sending:** a small example without FVoyager, and a look at whether Ceres
  documents finite values as a requirement. If so, it is not a bug.
- **Here:** `src/core/Fit.cpp` asks for the covariance only where the model is finite. That
  check is right in any case, so it stays.

## Conan recipes

For ConanCenter: <https://github.com/conan-io/conan-center-index>.

### 9. cfitsio: thread-safe builds

The recipe's `fix-cmake-4.6.3.patch` removes `ADD_DEFINITIONS(-D_REENTRANT)` and relies on
`-pthread` to define it. CMake passes no `-pthread` where the C library has the threads
(macOS, glibc 2.34 and newer), nor with MSVC. So with `threadsafe=True` the library is
quietly not thread-safe there.

- **Send:** a pull request that keeps the define in that patch, and in the ones for older
  versions if they drop it too (not checked).
- **Upstream now:** unchanged. No report found.
- **Then remove:** the two `cfitsio/*` lines in each profile in `packaging/conan/`, and the
  section on it in its README. Keep the test `server.cfitsio_threadsafe`.
- **Also useful there:** a newer version. ConanCenter's newest is 4.6.3; CFITSIO is at 4.8.0,
  with fixes for damaged files, but also an open bug with compressed floating-point
  images ([HEASARC/cfitsio#212](https://github.com/HEASARC/cfitsio/issues/212)).

### 10. diplib

`conan_dep_recipes/diplib` (3.6.1). An earlier recipe, for 3.4.0, was offered in
[conan-io/conan-center-index#20452](https://github.com/conan-io/conan-center-index/pull/20452)
(October 2023). Its last builds failed for some configurations, and it was closed as stale in
February 2025.

- **Before sending:**
  - Fix 2 upstream, or carry the patch.
  - Use ConanCenter's libraries (zlib, libtiff, libjpeg, Eigen) instead of the copies
    bundled with DIPlib, which reviewers may ask for. That needs changes to DIPlib's CMake.
  - Settle `llvm-openmp` on macOS, which ConanCenter marks as deprecated.
  - Allow, or refuse with a clear message, the configurations it was not built for: static
    on Windows and macOS, Debug, older compilers.

### 11. wcslib

`conan_dep_recipes/wcslib` (8.10). Asked for in
[conan-io/conan-center-index#1153](https://github.com/conan-io/conan-center-index/issues/1153)
since March 2020.

- **Before sending:** check that a `CMakeLists.txt` of our own is acceptable, as wcslib's
  autotools build does not work with MSVC. Build it on Windows and macOS as a static library too.

### 12. z5

`conan_dep_recipes/z5`. Only built on Linux so far.

- **Wait for** a z5 release with the Zarr v3 fixes made after 3.0.2, and best with fix 3:
  the recipe now takes a commit of `main`.
- **Before sending:** build it on Windows and macOS, and test the options that are off by
  default (lz4, bzip2, xz).

## After one of our recipes is on ConanCenter

Delete its folder in `conan_dep_recipes/`, require the ConanCenter version in
`conanfile.py` instead of `_own_recipe()`, and update the lockfiles
(`python3 packaging/conan/deps.py lock`).

## Not for upstream

Things that look similar but need nothing sent:

- **ExprTk** folds a literal `0 * x` to 0 even where `x` is NaN. This is an optimisation,
  probably intended; `ImageMathKernel` passes numbers as variables instead.
- **DIPlib's install folder** is always `lib/`, so `cmake/FVDependencies.cmake` installs the
  library again in `lib64/` where a system uses that. A small wish at most.
- **Old `cmake_minimum_required`** in libraries bundled with DIPlib, which CMake 4 refuses
  without `CMAKE_POLICY_VERSION_MINIMUM`. It goes away as they are updated.
- **`libffi/3.4.8`** is forced in `conanfile.py`. The reason was not written down; try without
  it at the next dependency update.
