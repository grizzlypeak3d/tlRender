set(HEADERS
    Engine.h
    EngineCpp.h
    Export.h)
set(SOURCE
    Bundle.cpp
    Engine.cpp)

# The C interface to the engine, for Swift and any other language that
# speaks C. It draws with the GPU renderer only, and hosts the timeline
# widget.
add_library(tlC ${HEADERS} ${SOURCE})
target_link_libraries(tlC PUBLIC tlGPU tlUI)
if(BUILD_SHARED_LIBS)
    target_compile_definitions(tlC PRIVATE TL_C_EXPORTS)
else()
    target_compile_definitions(tlC PUBLIC TL_C_STATIC)
endif()
set_target_properties(tlC PROPERTIES FOLDER lib)
set_target_properties(tlC PROPERTIES PUBLIC_HEADER "${HEADERS}")

# Development files only, the libraries included: nothing an installed
# application runs links them, so the packages leave them out (the iPad app
# links them in the build).
install(
    TARGETS tlC
    EXPORT tlCTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT dev
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR} COMPONENT dev
    RUNTIME DESTINATION bin COMPONENT dev
    PUBLIC_HEADER DESTINATION include/tlRender/C COMPONENT dev)
install(
    FILES module.modulemap
    DESTINATION include/tlRender/C
    COMPONENT dev)
install(
    EXPORT tlCTargets
    FILE tlCTargets.cmake
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/tlRender"
    NAMESPACE tlRender::
    COMPONENT dev)
