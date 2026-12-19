add_library(libSceVideodec2 SHARED EXCLUDE_FROM_ALL
        ${CMAKE_CURRENT_SOURCE_DIR}/InventoryExports.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/Unimplemented.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/HevcMetadata.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/AvcMetadata.cpp
)

target_include_directories(libSceVideodec2 PRIVATE ${LIBS_INCLUDE_DIR})

target_link_libraries(libSceVideodec2 PRIVATE ffmpeg)

if(BUILD_TESTING)
    add_test_executable(guest_hevc_metadata_tests ${LIBS_INCLUDE_DIR}/tests/GuestHevcMetadata.cpp)
    target_include_directories(guest_hevc_metadata_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_hevc_metadata_tests PRIVATE libSceVideodec2 libc)
    add_test(NAME guest_hevc_metadata COMMAND guest_hevc_metadata_tests)
    set_tests_properties(guest_hevc_metadata PROPERTIES TIMEOUT 10)

    add_test_executable(guest_videodec2_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideodec2.cpp)
    target_include_directories(guest_videodec2_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_videodec2_tests PRIVATE libSceVideodec2 libc)
    add_test(NAME guest_videodec2 COMMAND guest_videodec2_tests)

    add_test_executable(guest_videodec2_hevc_aliases_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideodec2HevcAliases.cpp)
    target_include_directories(guest_videodec2_hevc_aliases_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_videodec2_hevc_aliases_tests PRIVATE libSceVideodec2 libc)
    add_test(NAME guest_videodec2_hevc_aliases COMMAND guest_videodec2_hevc_aliases_tests)
    set_tests_properties(guest_videodec2_hevc_aliases PROPERTIES TIMEOUT 10)

    add_test_executable(guest_videodec2_unimplemented_tests ${LIBS_INCLUDE_DIR}/tests/GuestVideodec2Unimplemented.cpp)
    target_include_directories(guest_videodec2_unimplemented_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_videodec2_unimplemented_tests PRIVATE libSceVideodec2 libc)
    add_test(NAME guest_videodec2_unimplemented COMMAND guest_videodec2_unimplemented_tests)
endif()
