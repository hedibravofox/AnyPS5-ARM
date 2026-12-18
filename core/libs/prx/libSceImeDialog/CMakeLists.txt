add_library(libSceImeDialog SHARED EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp ${CMAKE_CURRENT_SOURCE_DIR}/src/PadKeyboard.cpp)
target_include_directories(libSceImeDialog PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libSceImeDialog PRIVATE libSceIme)

if(BUILD_TESTING)
    add_test_executable(ime_dialog_pad_keyboard_tests tests/PadKeyboard.cpp src/PadKeyboard.cpp)
    target_include_directories(ime_dialog_pad_keyboard_tests PRIVATE ${LIBS_INCLUDE_DIR})
    add_test(NAME ime_dialog_pad_keyboard COMMAND ime_dialog_pad_keyboard_tests)

    add_test_executable(guest_ime_dialog_tests ${LIBS_INCLUDE_DIR}/tests/GuestImeDialog.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../libSceVideoOut/src/ImeTextInput.cpp)
    target_include_directories(guest_ime_dialog_tests PRIVATE ${LIBS_INCLUDE_DIR} ${ANYPS5_SDL2_INCLUDE_DIR})
    target_link_libraries(guest_ime_dialog_tests PRIVATE libSceImeDialog libSceIme libc SDL2-static)
    add_test(NAME guest_ime_dialog COMMAND guest_ime_dialog_tests)

    add_test_executable(guest_ime_dialog_composition_tests ${LIBS_INCLUDE_DIR}/tests/GuestImeDialogComposition.cpp)
    target_include_directories(guest_ime_dialog_composition_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ime_dialog_composition_tests PRIVATE libSceImeDialog libSceIme libc)
    add_test(NAME guest_ime_dialog_composition COMMAND guest_ime_dialog_composition_tests)

    add_test_executable(guest_ime_dialog_paste_tests ${LIBS_INCLUDE_DIR}/tests/GuestImeDialogPaste.cpp)
    target_include_directories(guest_ime_dialog_paste_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ime_dialog_paste_tests PRIVATE libSceImeDialog libSceIme libc)
    add_test(NAME guest_ime_dialog_paste COMMAND guest_ime_dialog_paste_tests)

    add_test_executable(guest_ime_text_input_tests ${LIBS_INCLUDE_DIR}/tests/GuestImeTextInput.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../libSceVideoOut/src/ImeTextInput.cpp)
    target_include_directories(guest_ime_text_input_tests PRIVATE ${LIBS_INCLUDE_DIR} ${ANYPS5_SDL2_INCLUDE_DIR})
    target_link_libraries(guest_ime_text_input_tests PRIVATE libSceImeDialog libSceIme libc SDL2-static)
    add_test(NAME guest_ime_text_input COMMAND guest_ime_text_input_tests)

    add_test_executable(guest_ime_dialog_init_pointers_tests ${LIBS_INCLUDE_DIR}/tests/GuestImeDialogInitPointers.cpp)
    target_include_directories(guest_ime_dialog_init_pointers_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_ime_dialog_init_pointers_tests PRIVATE libSceImeDialog libSceIme libc)
    add_test(NAME guest_ime_dialog_init_pointers COMMAND guest_ime_dialog_init_pointers_tests)
endif()
