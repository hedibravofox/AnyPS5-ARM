set(fontconfigSource "${PROJECT_SOURCE_DIR}/3rdparty/fontconfig")
set(fontconfigData "${CMAKE_CURRENT_BINARY_DIR}/FontconfigData.hpp")
install(FILES "${fontconfigSource}/COPYING" "${CMAKE_CURRENT_SOURCE_DIR}/Unicode-LICENSE.txt"
    DESTINATION licenses/fontconfig)
add_custom_command(OUTPUT "${fontconfigData}"
    COMMAND ${CMAKE_COMMAND} "-DFONTCONFIG_SOURCE=${fontconfigSource}" "-DOUTPUT=${fontconfigData}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/GenerateData.cmake"
    DEPENDS GenerateData.cmake
        "${fontconfigSource}/fc-case/CaseFolding.txt"
        "${fontconfigSource}/fc-lang/meson.build"
        "${fontconfigSource}/src/fcobjs.h"
        "${fontconfigSource}/fontconfig/fontconfig.h"
    VERBATIM)
add_library(libfontconfig SHARED EXCLUDE_FROM_ALL Export.cpp Config.cpp Sets.cpp Objects.cpp src/PatternFormat.cpp "${fontconfigData}")
target_include_directories(libfontconfig PRIVATE ${LIBS_INCLUDE_DIR} "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(libfontconfig PRIVATE libSceFreeType freetype)

if(BUILD_TESTING)
    add_test_executable(guest_fontconfig_config_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontconfigConfig.cpp Config.cpp)
    configure_host_test_executable(guest_fontconfig_config_tests)
    target_include_directories(guest_fontconfig_config_tests PRIVATE ${LIBS_INCLUDE_DIR})
    add_test(NAME guest_fontconfig_config COMMAND guest_fontconfig_config_tests)
    set_tests_properties(guest_fontconfig_config PROPERTIES TIMEOUT 20)
    if(NOT ANYPS5_USE_SYSTEM_DEPS)
        add_test_executable(guest_fontconfig_char_index_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontconfigCharIndex.cpp)
        target_include_directories(guest_fontconfig_char_index_tests PRIVATE ${LIBS_INCLUDE_DIR})
        target_link_libraries(guest_fontconfig_char_index_tests PRIVATE libfontconfig libSceFreeType freetype)
        add_test(NAME guest_fontconfig_char_index COMMAND guest_fontconfig_char_index_tests)
        set_tests_properties(guest_fontconfig_char_index PROPERTIES TIMEOUT 20)
    endif()
    add_test_executable(guest_fontconfig_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontconfig.cpp)
    target_include_directories(guest_fontconfig_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_fontconfig_tests PRIVATE libfontconfig libc)
    add_test(NAME guest_fontconfig COMMAND guest_fontconfig_tests)
    set_tests_properties(guest_fontconfig PROPERTIES TIMEOUT 20)
    add_test_executable(guest_fontconfig_sets_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontconfigSets.cpp Sets.cpp)
    target_include_directories(guest_fontconfig_sets_tests PRIVATE ${LIBS_INCLUDE_DIR})
    add_test(NAME guest_fontconfig_sets COMMAND guest_fontconfig_sets_tests)
    set_tests_properties(guest_fontconfig_sets PROPERTIES TIMEOUT 20)
    add_test_executable(guest_fontconfig_render_prepare_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontconfigRenderPrepare.cpp)
    target_include_directories(guest_fontconfig_render_prepare_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_fontconfig_render_prepare_tests PRIVATE libfontconfig libc)
    add_test(NAME guest_fontconfig_render_prepare COMMAND guest_fontconfig_render_prepare_tests)
    set_tests_properties(guest_fontconfig_render_prepare PROPERTIES TIMEOUT 20)

    add_test_executable(guest_fontconfig_objects_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontconfigObjects.cpp)
    target_include_directories(guest_fontconfig_objects_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_fontconfig_objects_tests PRIVATE libfontconfig libc)
    add_test(NAME guest_fontconfig_objects COMMAND guest_fontconfig_objects_tests)
    set_tests_properties(guest_fontconfig_objects PROPERTIES TIMEOUT 30)
endif()

if(BUILD_TESTING)
    add_test_executable(guest_fontconfig_format_tests ${LIBS_INCLUDE_DIR}/tests/GuestFontconfigFormat.cpp)
    target_include_directories(guest_fontconfig_format_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_fontconfig_format_tests PRIVATE libfontconfig libc)
    add_test(NAME guest_fontconfig_format COMMAND guest_fontconfig_format_tests)
    set_tests_properties(guest_fontconfig_format PROPERTIES TIMEOUT 30)
endif()
