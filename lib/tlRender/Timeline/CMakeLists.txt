set(HEADERS
    Audio.h
    AudioSystem.h
    BackgroundOptions.h
    Bundle.h
    ColorOptions.h
    CompareOptions.h
    DetectCuts.h
    DisplayOptions.h
    Export.h
    ForegroundOptions.h
    IRender.h
    Init.h
    Player.h
    PlayerOptions.h
    System.h
    MediaTimeMap.h
    TimeUnits.h
    Timeline.h
    TimelineOptions.h
    Scope.h
    Transition.h
    OTIOCompat.h
    OTIOVersion.h
    Util.h
    UtilInline.h
    Video.h)
set(PRIVATE_HEADERS
    AudioSDLPrivate.h
    ColorShaders.h
    CPUColor.h
    PlayerPrivate.h
    RenderPrivate.h
    RenderPrivateInline.h
    TimelinePrivate.h
    ZipPrivate.h)

set(SOURCE
    Audio.cpp
    AudioSystem.cpp
    BackgroundOptions.cpp
    Bundle.cpp
    ColorOptions.cpp
    CompareOptions.cpp
    DetectCuts.cpp
    DisplayOptions.cpp
    ForegroundOptions.cpp
    IRender.cpp
    OTIOCompat.cpp
    Init.cpp
    Player.cpp
    PlayerAudio.cpp
    PlayerOptions.cpp
    PlayerPrivate.cpp
    ColorShaders.cpp
    CPUColor.cpp
    RenderPrivate.cpp
    Scope.cpp
    System.cpp
    MediaTimeMap.cpp
    TimeUnits.cpp
    Timeline.cpp
    TimelineInit.cpp
    TimelineMedia.cpp
    TimelineRequests.cpp
    TimelineRead.cpp
    TimelineCanvas.cpp
    TimelineOptions.cpp
    Transition.cpp
    Util.cpp
    Video.cpp
    Zip.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    # The audio session's output latency, for the player's audio offset.
    list(APPEND SOURCE PlayerAudioIOS.mm)
    set_source_files_properties(PlayerAudioIOS.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
elseif(APPLE)
    # The output device's latency, from CoreAudio.
    list(APPEND SOURCE PlayerAudioMacOS.cpp)
endif()

add_library(tlTimeline ${HEADERS} ${PRIVATE_HEADERS} ${SOURCE})
# Private when building, so this library's own API is dllexport here and
# dllimport to everything else. Public when static, which a consumer does
# have to know: the API then carries no declspec at all.
if(BUILD_SHARED_LIBS)
    target_compile_definitions(tlTimeline PRIVATE TL_TIMELINE_EXPORTS)
else()
    target_compile_definitions(tlTimeline PUBLIC TL_TIMELINE_STATIC)
endif()

target_include_directories(tlTimeline
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib>
        $<INSTALL_INTERFACE:include>)

target_link_libraries(tlTimeline tlIO MINIZIP::minizip-ng)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    target_link_libraries(tlTimeline "-framework AVFoundation")
elseif(APPLE)
    target_link_libraries(tlTimeline "-framework CoreAudio")
endif()

set_target_properties(tlTimeline PROPERTIES FOLDER lib)
set_target_properties(tlTimeline PROPERTIES PUBLIC_HEADER "${HEADERS}")

install(
    TARGETS tlTimeline
    EXPORT tlTimelineTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT dev
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION bin
    PUBLIC_HEADER DESTINATION include/tlRender/Timeline COMPONENT dev)
install(
    EXPORT tlTimelineTargets
    FILE tlTimelineTargets.cmake
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/tlRender"
    NAMESPACE tlRender::
    COMPONENT dev)
