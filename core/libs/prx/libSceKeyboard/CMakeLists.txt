add_library(libSceKeyboard SHARED EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/PadEmulate.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/keyboard_impl.cpp
)
target_include_directories(libSceKeyboard PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libSceKeyboard PRIVATE libSceUserService)
set_target_properties(libSceKeyboard PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    add_test_executable(keyboard_tests
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/Keyboard.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../libSceVideoOut/src/KeyboardInput.cpp
    )
    target_include_directories(keyboard_tests PRIVATE ${LIBS_INCLUDE_DIR} ${ANYPS5_SDL2_INCLUDE_DIR})
    target_link_libraries(keyboard_tests PRIVATE libSceKeyboard libSceIme libkernel libc)
    add_test(NAME keyboard_input COMMAND keyboard_tests)
    add_test_executable(keyboard_dbg_alias_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/KeyboardDbgAliases.cpp)
    target_include_directories(keyboard_dbg_alias_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(keyboard_dbg_alias_tests PRIVATE libSceKeyboard libkernel libc)
    add_test(NAME keyboard_dbg_alias COMMAND keyboard_dbg_alias_tests)
    add_test_executable(keyboard_dialog_tests
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/KeyboardDialog.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../libSceVideoOut/src/KeyboardInput.cpp
    )
    target_include_directories(keyboard_dialog_tests PRIVATE ${LIBS_INCLUDE_DIR} ${ANYPS5_SDL2_INCLUDE_DIR})
    target_link_libraries(keyboard_dialog_tests PRIVATE libSceKeyboard libSceIme libkernel libc)
    add_test(NAME keyboard_dialog COMMAND keyboard_dialog_tests)
endif()
