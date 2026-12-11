include(ExternalProject)

find_package(Git REQUIRED)

# The HTJ2K codec behind OpenEXR's HTJ2K compression. OpenEXR carries a
# vendored copy and falls back to it silently when it cannot find an
# installed one, so this is built into the prefix ahead of OpenEXR and
# found there -- one copy, at a version written down here.
set(OpenJPH_VERSION "0.33.0")
set(OpenJPH_URL "https://github.com/aous72/OpenJPH/archive/refs/tags/${OpenJPH_VERSION}.tar.gz")
set(OpenJPH_HASH "SHA256=3437f296ff8531b35558650b0ed7fde45cad39394329eef4064a3d4900cf101f")

set(OpenJPH_ARGS
    ${TLRENDER_EXTERNAL_ARGS}
    -DOJPH_BUILD_EXECUTABLES=OFF
    -DOJPH_BUILD_TESTS=OFF
    # The codec does not read or write TIFF; only the command line tools
    # above do, and they are not built.
    -DOJPH_ENABLE_TIFF_SUPPORT=OFF)

# 0.33.0 adds "-Wl,--no-as-needed" to the library's link interface on Linux,
# to keep libpthread, and does not restore it: every library linked after it
# in a program is then recorded as needed whether it is used or not, and a
# package can name a library the system it was built on has and its users do
# not. Scoped to libpthread, in one linker argument so that CMake cannot move
# the library out from between the two (OpenJPH-patch/as-needed.patch).
ExternalProject_Add(
    OpenJPH
    PREFIX ${CMAKE_CURRENT_BINARY_DIR}/OpenJPH
    URL ${OpenJPH_URL}
    URL_HASH ${OpenJPH_HASH}
    PATCH_COMMAND ${CMAKE_COMMAND}
        -DGIT_EXECUTABLE=${GIT_EXECUTABLE}
        -DPATCH_SOURCE_DIR=${CMAKE_CURRENT_BINARY_DIR}/OpenJPH/src/OpenJPH
        -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/OpenJPH-patch/as-needed.patch
        -P ${CMAKE_CURRENT_LIST_DIR}/ApplyPatch.cmake
    LIST_SEPARATOR |
    CMAKE_ARGS ${OpenJPH_ARGS})
