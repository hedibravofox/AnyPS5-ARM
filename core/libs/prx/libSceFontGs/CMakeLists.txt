add_library(libSceFontGs SHARED EXCLUDE_FROM_ALL
        ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
)
target_include_directories(libSceFontGs PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libSceFontGs PRIVATE libSceFont libkernel_sys)

if(BUILD_TESTING)
    add_test_executable(guest_font_gs_gnm_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontGsGnm.cpp)
    target_include_directories(guest_font_gs_gnm_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_font_gs_gnm_tests PRIVATE libSceFontGs libSceFont libkernel libc)
    add_test(NAME guest_font_gs_gnm COMMAND guest_font_gs_gnm_tests)
endif()
