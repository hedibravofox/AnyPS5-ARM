add_library(libSceVisionManager SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libSceVisionManager PRIVATE ${LIBS_INCLUDE_DIR})

if(BUILD_TESTING)
    add_test_executable(guest_vision_manager_tests ${LIBS_INCLUDE_DIR}/tests/GuestVisionManager.cpp)
    target_include_directories(guest_vision_manager_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_vision_manager_tests PRIVATE libSceVisionManager libc)
    add_test(NAME guest_vision_manager COMMAND guest_vision_manager_tests)
endif()
