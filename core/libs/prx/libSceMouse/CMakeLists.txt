add_library(libSceMouse SHARED EXCLUDE_FROM_ALL
    ${CMAKE_CURRENT_SOURCE_DIR}/InventoryExports.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/Export.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/mouse_impl.cpp
)
target_include_directories(libSceMouse PRIVATE ${LIBS_INCLUDE_DIR})
set_target_properties(libSceMouse PROPERTIES CXX_EXTENSIONS OFF)

if(BUILD_TESTING)
    add_test_executable(mouse_absolute_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/MouseAbsolute.cpp)
    target_include_directories(mouse_absolute_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(mouse_absolute_tests PRIVATE libSceMouse libkernel libc ${CMAKE_DL_LIBS})
    add_test(NAME mouse_absolute_position COMMAND mouse_absolute_tests)
    add_test_executable(mouse_query_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/MouseQueries.cpp)
    target_include_directories(mouse_query_tests PRIVATE ${LIBS_INCLUDE_DIR})
    target_link_libraries(mouse_query_tests PRIVATE libSceMouse libkernel libc)
    add_test(NAME mouse_queries COMMAND mouse_query_tests)
endif()

if(BUILD_TESTING)
    add_test_executable(mouse_tests
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/Mouse.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/../libSceVideoOut/src/MouseInput.cpp
    )
    target_include_directories(mouse_tests PRIVATE ${LIBS_INCLUDE_DIR} ${ANYPS5_SDL2_INCLUDE_DIR})
    target_link_libraries(mouse_tests PRIVATE libSceMouse libSceIme libkernel libc SDL2-static)
    add_test(NAME mouse_input COMMAND mouse_tests)
endif()
