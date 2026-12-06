include(ExternalProject)

set(expat_GIT_REPOSITORY "https://github.com/libexpat/libexpat.git")
set(expat_GIT_TAG "R_2_11_0")

set(expat_ARGS
    ${TLRENDER_EXTERNAL_ARGS}
    -DEXPAT_BUILD_TOOLS=OFF
    -DEXPAT_BUILD_EXAMPLES=OFF
    -DEXPAT_BUILD_TESTS=OFF
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5)

ExternalProject_Add(
    expat
    PREFIX ${CMAKE_CURRENT_BINARY_DIR}/expat
    GIT_REPOSITORY ${expat_GIT_REPOSITORY}
    GIT_TAG ${expat_GIT_TAG}
    SOURCE_SUBDIR expat
    LIST_SEPARATOR |
    CMAKE_ARGS ${expat_ARGS})
