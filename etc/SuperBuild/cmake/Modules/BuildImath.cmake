include(ExternalProject)

set(Imath_GIT_REPOSITORY "https://github.com/AcademySoftwareFoundation/Imath.git")
# 3.2.3 makes Vec2::length() and the normalize functions templates, and the
# OpenTimelineIO Python bindings take their addresses, which then does not
# compile (OpenTimelineIO #2037). Until OpenTimelineIO builds against it.
set(Imath_GIT_TAG "v3.2.1")

set(Imath_ARGS
    ${TLRENDER_EXTERNAL_ARGS}
    -DBUILD_TESTING=OFF)

ExternalProject_Add(
    Imath
    PREFIX ${CMAKE_CURRENT_BINARY_DIR}/Imath
    GIT_REPOSITORY ${Imath_GIT_REPOSITORY}
    GIT_TAG ${Imath_GIT_TAG}
    LIST_SEPARATOR |
    CMAKE_ARGS ${Imath_ARGS})
