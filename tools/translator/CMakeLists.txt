cmake_minimum_required(VERSION 3.20)
project(Aps5Translator C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(LLVM REQUIRED CONFIG)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(CAPSTONE_ARCHITECTURE_DEFAULT OFF CACHE BOOL "" FORCE)
set(CAPSTONE_X86_SUPPORT ON CACHE BOOL "" FORCE)
set(CAPSTONE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CAPSTONE_BUILD_CSTOOL OFF CACHE BOOL "" FORCE)
set(CAPSTONE_BUILD_CSTEST OFF CACHE BOOL "" FORCE)
set(CAPSTONE_INSTALL OFF CACHE BOOL "" FORCE)
set(CAPSTONE_BUILD_MACOS_THIN ON CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../3rdparty/capstone ${CMAKE_CURRENT_BINARY_DIR}/capstone EXCLUDE_FROM_ALL)

llvm_map_components_to_libnames(translatorLlvmLibraries core support passes target transformutils aarch64codegen aarch64desc aarch64info)

add_executable(aps5-translator src/Main.cpp src/Lifter.cpp src/LiftVector.cpp src/LiftFloat.cpp src/LiftBits.cpp src/LiftExtra.cpp src/LiftX87.cpp src/LiftMmx.cpp src/LiftStringCompare.cpp src/SwitchTables.cpp src/RoutineTables.cpp src/StateAddresses.cpp src/Elf.cpp)
target_include_directories(aps5-translator SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_definitions(aps5-translator PRIVATE ${LLVM_DEFINITIONS})
target_link_libraries(aps5-translator PRIVATE ${translatorLlvmLibraries} capstone_static)

add_executable(state-addresses-test tests/state_addresses.cpp src/StateAddresses.cpp)
target_include_directories(state-addresses-test PRIVATE src)
target_include_directories(state-addresses-test SYSTEM PRIVATE ${LLVM_INCLUDE_DIRS})
target_compile_definitions(state-addresses-test PRIVATE ${LLVM_DEFINITIONS})
target_link_libraries(state-addresses-test PRIVATE ${translatorLlvmLibraries})

add_library(aps5-translator-runtime STATIC runtime/Runtime.cpp runtime/HostBridge.S)
set_target_properties(aps5-translator-runtime PROPERTIES OSX_ARCHITECTURES arm64)
