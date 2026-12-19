add_library(libSceAudioSystem SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceAudioSystem PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_audiosystem_value_slots_tests ${LIBS_INCLUDE_DIR}/tests/GuestAudioSystemValueSlots.cpp)
    target_include_directories(guest_audiosystem_value_slots_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_audiosystem_value_slots_tests PRIVATE libSceAudioSystem libc)
    add_test(NAME guest_audiosystem_value_slots COMMAND guest_audiosystem_value_slots_tests)
endif()
