"""Conan recipe for z5, a header-only C++ library that reads and writes Zarr.

z5 is not on ConanCenter. Its headers are copied as they are: its CMakeLists.txt
builds the Python bindings by default, asks `conda` for paths, and would only
install these headers. package_info() repeats the compile definitions that say
which compressions there are. See conan_dep_recipes/README.md.
"""

import os

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get
from conan.tools.layout import basic_layout

required_conan_version = ">=2.0"

# option -> (z5's compile definition, what it needs)
_COMPRESSIONS = {
    "with_blosc": ("WITH_BLOSC", "c-blosc/1.21.5"),
    "with_zlib": ("WITH_ZLIB", "zlib/[>=1.2.11 <2]"),
    "with_zstd": ("WITH_ZSTD", "zstd/[>=1.5 <1.6]"),
    "with_lz4": ("WITH_LZ4", "lz4/[>=1.9.4 <2]"),
    "with_bzip2": ("WITH_BZIP2", "bzip2/1.0.8"),
    "with_xz": ("WITH_XZ", "xz_utils/[>=5.4.5 <6]"),
}


class Z5Conan(ConanFile):
    name = "z5"
    description = "Header-only C++ library for the Zarr and N5 array formats"
    license = "MIT"
    homepage = "https://github.com/constantinpape/z5"
    topics = ("zarr", "n5", "chunked-arrays", "header-only")
    package_type = "header-library"
    settings = "os", "arch", "compiler", "build_type"
    options = {option: [True, False] for option in _COMPRESSIONS}
    # The first three are Zarr's own (v3) and the defaults of zarr-python.
    default_options = {
        "with_blosc": True,
        "with_zlib": True,
        "with_zstd": True,
        "with_lz4": False,
        "with_bzip2": False,
        "with_xz": False,
    }
    no_copy_source = True

    def export_sources(self):
        export_conandata_patches(self)

    def layout(self):
        basic_layout(self, src_folder="src")

    def requirements(self):
        self.requires("nlohmann_json/3.12.0")
        for option, (_, reference) in _COMPRESSIONS.items():
            if self.options.get_safe(option):
                # z5's headers include theirs.
                self.requires(reference, transitive_headers=True, transitive_libs=True)

    def package_id(self):
        # The same headers for every compiler; the options change only
        # package_info(), which is worked out for each consumer.
        self.info.clear()

    def validate(self):
        if self.settings.compiler.get_safe("cppstd"):
            check_min_cppstd(self, 20)

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        apply_conandata_patches(self)

    def package(self):
        copy(self, "LICENSE", self.source_folder, os.path.join(self.package_folder, "licenses"))
        copy(self, "*.hxx", os.path.join(self.source_folder, "include"),
             os.path.join(self.package_folder, "include"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "z5")
        self.cpp_info.set_property("cmake_target_name", "z5::z5")
        self.cpp_info.bindirs = []
        self.cpp_info.libdirs = []
        # Without its definition, z5 cannot read data of that compression, so
        # they have to reach every user.
        self.cpp_info.defines = [definition for option, (definition, _) in _COMPRESSIONS.items()
                                 if self.options.get_safe(option)]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["pthread"]
