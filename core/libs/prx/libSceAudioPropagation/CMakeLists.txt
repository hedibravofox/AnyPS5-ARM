add_library(libSceAudioPropagation SHARED EXCLUDE_FROM_ALL Export.cpp InventoryExports.cpp)
target_include_directories(libSceAudioPropagation PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_audio_propagation_tests ${LIBS_INCLUDE_DIR}/tests/GuestAudioPropagation.cpp)
    target_include_directories(guest_audio_propagation_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_audio_propagation_tests PRIVATE libSceAudioPropagation libc ${CMAKE_DL_LIBS})
    add_test(NAME guest_audio_propagation COMMAND guest_audio_propagation_tests)
endif()
