add_library(libSceCamera SHARED EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_SOURCE_DIR}/InventoryExports.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Handles.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Attributes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Config.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Device.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/Camera2.cpp
)
target_include_directories(libSceCamera PRIVATE ${LIBS_INCLUDE_DIR})


if(BUILD_TESTING)
    add_test_executable(guest_camera_tests ${LIBS_INCLUDE_DIR}/tests/GuestCamera.cpp)
    target_include_directories(guest_camera_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_camera_tests PRIVATE libSceCamera libc)
    add_test(NAME guest_camera COMMAND guest_camera_tests)

    add_test_executable(guest_camera2_tests ${LIBS_INCLUDE_DIR}/tests/GuestCamera2.cpp)
    target_include_directories(guest_camera2_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_camera2_tests PRIVATE libSceCamera libc)
    add_test(NAME guest_camera2 COMMAND guest_camera2_tests)

    add_test_executable(guest_camera_settings_tests ${LIBS_INCLUDE_DIR}/tests/GuestCameraSettings.cpp)
    target_include_directories(guest_camera_settings_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_camera_settings_tests PRIVATE libSceCamera libc ${CMAKE_DL_LIBS})
    add_test(NAME guest_camera_settings COMMAND guest_camera_settings_tests)
endif()
