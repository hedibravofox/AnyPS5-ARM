include(${CMAKE_SOURCE_DIR}/cmake/LibXml2.cmake)

add_library(libScePlayGo SHARED EXCLUDE_FROM_ALL Export.cpp)
target_include_directories(libScePlayGo PRIVATE ${LIBS_INCLUDE_DIR})
target_link_libraries(libScePlayGo PRIVATE LibXml2)

if(BUILD_TESTING)
    add_test_executable(guest_playgo_tests ${LIBS_INCLUDE_DIR}/tests/GuestPlayGo.cpp)
    target_include_directories(guest_playgo_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(guest_playgo_tests PRIVATE libScePlayGo libc)
    add_test(NAME guest_playgo COMMAND guest_playgo_tests)
endif()
