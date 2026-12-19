add_library(libSceFontGs.native SHARED EXCLUDE_FROM_ALL
        ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/Surface.cpp
)
target_include_directories(libSceFontGs.native PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libSceFontGs.native PRIVATE libSceFont)
target_sources(libSceFontGs.native PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/AgcBackend.cpp)

if(BUILD_TESTING)
    add_test_executable(guest_font_gs_agc_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontGsAgc.cpp)
    target_include_directories(guest_font_gs_agc_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_font_gs_agc_tests PRIVATE libSceFontGs.native libSceFont libkernel libc)
    add_test(NAME guest_font_gs_agc COMMAND guest_font_gs_agc_tests)
    add_test_executable(guest_font_gs_agc_backend_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontGsAgcBackend.cpp)
    target_include_directories(guest_font_gs_agc_backend_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_font_gs_agc_backend_tests PRIVATE libSceFontGs.native libSceFont libkernel libc)
    add_test(NAME guest_font_gs_agc_backend COMMAND guest_font_gs_agc_backend_tests)
endif()
