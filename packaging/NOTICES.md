# Licences

FVoyager is Copyright © Dan Weatherill, under the BSD 3-Clause licence: see the
file `LICENSE`. It uses other people's libraries, which keep their own licences.
These ask for a notice of their own:

- **Qt**, Copyright © The Qt Company Ltd. and other contributors, is used under
  the GNU Lesser General Public License (LGPL), version 3. <https://www.qt.io>
- **WCSLIB**, Copyright © Mark Calabretta, is used under the LGPL, version 3 or
  later. <https://www.atnf.csiro.au/computing/software/wcs/>
- **Qwt**, Copyright © 1997 Josef Wilgen, 2002 Uwe Rathmann, is used under the
  Qwt License, which is the LGPL, version 2.1, with exceptions.
  **FVoyager is based in part on the work of the Qwt project
  (<http://qwt.sf.net>).**
- **GLib** (<https://www.gtk.org>), **gettext**'s libintl
  (<https://www.gnu.org/software/gettext/>) and **libiconv**
  (<https://www.gnu.org/software/libiconv/>) are used under the LGPL, version 2.1
  or later. They are built into Qt in the Windows and macOS packages.
- **ZeroMQ** (libzmq, <https://zeromq.org>) and **Eigen**
  (<https://eigen.tuxfamily.org>) are used under the Mozilla Public License,
  version 2.0.

The Flatpak has neither Qt nor WCSLIB in it: Qt comes with the KDE runtime it
runs on. `fvoyager-server` on its own has neither Qwt nor GLib, gettext or libiconv.

## Licence texts

The texts of every library's licence are in the package, in a folder for each
library. The LGPL, version 3, adds to the GNU General Public License (GPL),
version 3, so that text is there too.

| Package | Folder |
|---|---|
| Windows | `share\doc\FVoyager\third-party-licenses` |
| macOS | `FVoyager.app/Contents/Resources/doc/third-party-licenses` |
| Flatpak | `/app/share/licenses/io.github.coo_detectors.FVoyager` |
| Portable `fvoyager-server` | `third-party-licenses` |

They are also at <https://www.gnu.org/licenses/> and <https://www.mozilla.org/MPL/2.0/>.

## Source code

Each release at <https://github.com/COO-Detectors/FVoyager/releases> has, beside
the packages, `FVoyager-<version>-library-sources.md`. It says where to download,
free of charge, the exact source of each library above, and the recipe it was
built with, with any changes this makes to the source. FVoyager's own source
for the release is on the same page.

## Using a changed library

You may change these libraries and use FVoyager with your versions, and take
FVoyager apart to find out how to fix problems with them.

- **Windows and macOS:** Qt and WCSLIB are files of their own. Replace them with
  your build of a compatible version: the DLLs beside `fvoyager.exe`, or what is
  in `FVoyager.app/Contents/Frameworks`. On macOS, sign the app again afterwards:
  `codesign --force --deep --sign - FVoyager.app`.
- **Portable `fvoyager-server`:** Qt and WCSLIB are built into the program, so it
  has to be built again. How is described under *Building with a changed library*
  in the build guide, <https://coo-detectors.github.io/FVoyager/BUILDING.html>.
- **Anything else:** build FVoyager from its source, which the build guide describes.
