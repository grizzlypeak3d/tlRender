set(HEADERS
    Audio.h
    AudioInline.h
    AudioResample.h
    Export.h
    Gamut.h
    HDR.h
    HDRInline.h
    ICC.h
    ImageRange.h
    ImageScale.h
    Quantize.h
    Time.h
    TimeInline.h
    URL.h
    Util.h
    Version.h)

set(SOURCE
    Audio.cpp
    AudioResample.cpp
    Gamut.cpp
    HDR.cpp
    ICC.cpp
    ImageRange.cpp
    ImageScale.cpp
    Quantize.cpp
    Time.cpp
    URL.cpp)

add_library(tlCore ${HEADERS} ${SOURCE})

# Private when building, so this library's own API is dllexport here and
# dllimport to everything else. Public when static, which a consumer does
# have to know: the API then carries no declspec at all.
if(BUILD_SHARED_LIBS)
    target_compile_definitions(tlCore PRIVATE TL_CORE_EXPORTS)
else()
    target_compile_definitions(tlCore PUBLIC TL_CORE_STATIC)
endif()
target_compile_definitions(tlCore PUBLIC $<$<CONFIG:Debug>:FTK_ASSERT>)

target_include_directories(tlCore
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>)

target_link_libraries(tlCore
    PUBLIC tlResource ftk::ftkCore OTIO::opentimelineio Imath::Imath)

if(TLRENDER_OCIO)
    # Public because this is not the only library that calls OpenColorIO:
    # tlTimeline names it for the LUT formats, tlGL for the shaders, and DJV's
    # models beyond that. A private link reaches them anyway while everything
    # is static -- a static OpenColorIO is folded into this library and
    # re-exported -- and stops reaching them the moment either becomes shared.
    target_compile_definitions(tlCore PUBLIC TLRENDER_OCIO)
    target_link_libraries(tlCore PUBLIC OpenColorIO::OpenColorIO)
endif()
if(TLRENDER_FFMPEG)
    target_compile_definitions(tlCore PUBLIC TLRENDER_FFMPEG)
    target_link_libraries(tlCore PRIVATE FFmpeg::swscale FFmpeg::swresample FFmpeg::avutil)
endif()

set_target_properties(tlCore PROPERTIES FOLDER lib)
set_target_properties(tlCore PROPERTIES PUBLIC_HEADER "${HEADERS}")

install(
    TARGETS tlCore
    EXPORT tlCoreTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT dev
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION bin
    PUBLIC_HEADER DESTINATION include/tlRender/Core COMPONENT dev)
install(
    EXPORT tlCoreTargets
    FILE tlCoreTargets.cmake
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/tlRender"
    NAMESPACE tlRender::
    COMPONENT dev)
