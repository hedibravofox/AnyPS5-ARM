add_library(libSceKbEmulate SHARED EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_SOURCE_DIR}/../libSceKeyboard/PadEmulate.cpp
)
target_include_directories(libSceKbEmulate PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_kb_emulate_tests ${LIBS_INCLUDE_DIR}/tests/GuestKbEmulate.cpp)
    target_include_directories(guest_kb_emulate_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_kb_emulate_tests PRIVATE libSceKbEmulate libc)
    add_test(NAME guest_kb_emulate COMMAND guest_kb_emulate_tests)
endif()
