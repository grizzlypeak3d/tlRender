include(ExternalProject)

set(OpenImageIO_GIT_REPOSITORY "https://github.com/AcademySoftwareFoundation/OpenImageIO.git")
set(OpenImageIO_GIT_TAG "v3.2.3.0")

set(OpenImageIO_DEPS)
if(TLRENDER_JPEG)
    list(APPEND OpenImageIO_DEPS libjpeg-turbo)
endif()
if(TLRENDER_TIFF)
    list(APPEND OpenImageIO_DEPS TIFF)
endif()
if(TLRENDER_EXR)
    list(APPEND OpenImageIO_DEPS OpenEXR)
endif()
if(TLRENDER_OCIO)
    list(APPEND OpenImageIO_DEPS OpenColorIO)
endif()
if(TLRENDER_LIBRAW)
    list(APPEND OpenImageIO_DEPS LibRaw)
endif()

set(OpenImageIO_ARGS
    ${TLRENDER_EXTERNAL_ARGS}
    -DOIIO_BUILD_TESTS=OFF
    -DOIIO_BUILD_TOOLS=OFF
    -DOIIO_BUILD_DOCS=OFF
    -DOIIO_INSTALL_DOCS=OFF
    -DOIIO_INSTALL_FONTS=ON
    -DUSE_FREETYPE=ON
    -DUSE_PNG=ON
    -DUSE_JPEG=${TLRENDER_JPEG}
    -DUSE_TIFF=${TLRENDER_TIFF}
    -DUSE_OPENEXR=${TLRENDER_EXR}
    -DUSE_OPENCOLORIO=${TLRENDER_OCIO}
    -DUSE_FFMPEG=OFF
    -DUSE_BZIP2=OFF
    -DUSE_DCMTK=OFF
    -DUSE_GIF=OFF
    -DUSE_JXL=OFF
    -DUSE_LIBHEIF=OFF
    -DUSE_LIBRAW=${TLRENDER_LIBRAW}
    -DUSE_NUKE=OFF
    -DUSE_OPENCV=OFF
    -DUSE_OPENJPEG=OFF
    -DUSE_OPENVDB=OFF
    -DUSE_PTEX=OFF
    -DUSE_PYTHON=OFF
    -DUSE_QT=OFF
    -DUSE_TBB=OFF
    -DUSE_WEBP=OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # OpenImageIO builds the small dependencies it does not find, fmt and
    # robin-map, into its own build tree, and then looks for them again;
    # the cross build looks only under its find root, so that tree is
    # added to the root for OpenImageIO alone.
    list(APPEND OpenImageIO_ARGS
        "-DCMAKE_FIND_ROOT_PATH=${CMAKE_INSTALL_PREFIX}|${CMAKE_CURRENT_BINARY_DIR}/OpenImageIO/src/OpenImageIO-build/deps/dist")
endif()

ExternalProject_Add(
    OpenImageIO
    PREFIX ${CMAKE_CURRENT_BINARY_DIR}/OpenImageIO
    DEPENDS ${OpenImageIO_DEPS}
    GIT_REPOSITORY ${OpenImageIO_GIT_REPOSITORY}
    GIT_TAG ${OpenImageIO_GIT_TAG}
    # robin-map is header only and linked privately, but a static library's
    # installed link interface still names tsl::robin_map, which nothing
    # installs, so a project finding OpenImageIO fails to configure. Kept to
    # the build tree (OpenImageIO-patch/robin_map.patch).
    PATCH_COMMAND ${CMAKE_COMMAND}
        -DGIT_EXECUTABLE=${GIT_EXECUTABLE}
        -DPATCH_SOURCE_DIR=${CMAKE_CURRENT_BINARY_DIR}/OpenImageIO/src/OpenImageIO
        -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/OpenImageIO-patch/robin_map.patch
        -P ${CMAKE_CURRENT_LIST_DIR}/ApplyPatch.cmake
    LIST_SEPARATOR |
    CMAKE_ARGS ${OpenImageIO_ARGS})
