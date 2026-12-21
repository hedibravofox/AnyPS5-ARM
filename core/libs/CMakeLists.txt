foreach(runtimeLinkFlag IN ITEMS -static-libgcc -static-libstdc++ -static)
    string(REPLACE "${runtimeLinkFlag}" "" CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS}")
endforeach()
string(STRIP "${CMAKE_EXE_LINKER_FLAGS}" CMAKE_EXE_LINKER_FLAGS)

# The guest unwinder steps through the runtime's own frames, and on macOS it reads them from DWARF
# (__eh_frame); ld64 otherwise folds that into compact unwind info and drops it.
if(APPLE AND NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    add_link_options(LINKER:-no_compact_unwind)
endif()

# A prx finds the others beside itself. The build-tree rpath would point a patched copy at the
# unpatched libraries.
if(APPLE)
    set(PRX_RPATH "@loader_path")
else()
    set(PRX_RPATH "$ORIGIN")
endif()

function(configure_prx_rpath target)
    if(APPLE)
        set_target_properties(${target} PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "@loader_path")
    endif()
endfunction()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(CheckPIESupported)
    check_pie_supported(LANGUAGES C CXX)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()

if(APPLE)
    set(ANYPS5_PRX_RPATH "@loader_path")
else()
    set(ANYPS5_PRX_RPATH "$ORIGIN")
endif()

add_executable(nid_patcher
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/Sha1.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/NidCompute.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/NidResolver.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/ExportExclusions.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/ElfNidPatcher.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/PeNidPatcher.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/MachONidPatcher.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/BinaryPatcherFactory.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/main.cpp
)

target_include_directories(nid_patcher PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
target_compile_features(nid_patcher PRIVATE cxx_std_20)


function(configure_macos_unwind target)
    if(APPLE)
        target_compile_options(${target} PRIVATE -femit-dwarf-unwind=always)
        if(NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
            target_link_options(${target} PRIVATE LINKER:-no_compact_unwind)
        endif()
    endif()
endfunction()


set(LIBC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/prx/libc)
add_library(libc SHARED EXCLUDE_FROM_ALL)
set(LIBS_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
add_subdirectory(${LIBC_DIR} ${CMAKE_CURRENT_BINARY_DIR}/prx/libc)
target_include_directories(libc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
configure_prx_rpath(libc)
configure_macos_unwind(libc)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(libc PRIVATE LINKER:-z,now)
    target_link_options(libc INTERFACE LINKER:--no-as-needed)
endif()

set(UNPATCHED_DIR ${CMAKE_CURRENT_BINARY_DIR}/libs/unpatched)
set(PATCHED_DIR ${CMAKE_CURRENT_BINARY_DIR}/libs)

set_target_properties(libc PROPERTIES
        PREFIX ""
        SUFFIX .prx
        RUNTIME_OUTPUT_DIRECTORY ${UNPATCHED_DIR}
        LIBRARY_OUTPUT_DIRECTORY ${UNPATCHED_DIR}
        BUILD_WITH_INSTALL_RPATH ON
        INSTALL_RPATH "${ANYPS5_PRX_RPATH}"
)

set(LIBC_UNPATCHED ${UNPATCHED_DIR}/libc.prx)
set(LIBC_PATCHED ${PATCHED_DIR}/libc.prx)
set(LIBC_EXPORT_LIST ${CMAKE_CURRENT_BINARY_DIR}/libc.exports)

add_custom_command(
        OUTPUT ${LIBC_EXPORT_LIST}
        COMMAND $<TARGET_FILE:nid_patcher> --write-export-list ${LIBC_UNPATCHED} ${LIBC_EXPORT_LIST}
        DEPENDS nid_patcher libc ${LIBC_UNPATCHED}
        COMMENT "Listing libc exports"
)

set(NID_PATCH_UNSIGN)
set(NID_PATCH_SIGN)
if(APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    set(NID_PATCH_UNSIGN COMMAND codesign --remove-signature ${LIBC_PATCHED})
    set(NID_PATCH_SIGN COMMAND codesign --force --sign - ${LIBC_PATCHED})
endif()

add_custom_command(
        OUTPUT ${LIBC_PATCHED}
        COMMAND ${CMAKE_COMMAND} -E copy ${LIBC_UNPATCHED} ${LIBC_PATCHED}
        ${NID_PATCH_UNSIGN}
        COMMAND $<TARGET_FILE:nid_patcher> libc ${LIBC_PATCHED}
        ${NID_PATCH_SIGN}
        DEPENDS nid_patcher libc ${LIBC_UNPATCHED}
        COMMENT "Patching NIDs for libc"
)

file(GLOB LIBS_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/prx/*)
file(GLOB LIBS_CMAKE_LISTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/prx/*/CMakeLists.txt)
list(REMOVE_ITEM LIBS_DIRS ${LIBC_DIR})

set(PATCHED_OUTPUTS ${LIBC_PATCHED})

foreach(LIB_DIR ${LIBS_DIRS})
    if(IS_DIRECTORY ${LIB_DIR})
        get_filename_component(LIB_NAME ${LIB_DIR} NAME)
        if((ANYPS5_ENABLE_ASAN OR ANYPS5_ENABLE_TSAN) AND LIB_NAME STREQUAL "libSceAddressSanitizer")
            continue()
        endif()

        if(EXISTS ${LIB_DIR}/CMakeLists.txt)
            set(LIBS_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
            add_subdirectory(${LIB_DIR} ${CMAKE_CURRENT_BINARY_DIR}/prx/${LIB_NAME})
        else()
            add_library(${LIB_NAME} SHARED EXCLUDE_FROM_ALL ${LIB_DIR}/Export.cpp)
            target_include_directories(${LIB_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        endif()

        configure_prx_rpath(${LIB_NAME})
        if(LIB_NAME STREQUAL "libkernel")
            target_link_libraries(${LIB_NAME} PUBLIC libc)
        else()
            target_link_libraries(${LIB_NAME} PRIVATE libkernel PUBLIC libc)
        endif()
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            target_link_options(${LIB_NAME} PRIVATE LINKER:-z,now)
        endif()

        set_target_properties(${LIB_NAME} PROPERTIES
                PREFIX ""
                SUFFIX .prx
                RUNTIME_OUTPUT_DIRECTORY ${UNPATCHED_DIR}
                LIBRARY_OUTPUT_DIRECTORY ${UNPATCHED_DIR}
                BUILD_WITH_INSTALL_RPATH ON
                INSTALL_RPATH "${ANYPS5_PRX_RPATH}"
        )

        set(UNPATCHED_FILE ${UNPATCHED_DIR}/${LIB_NAME}.prx)
        set(PATCHED_FILE ${PATCHED_DIR}/${LIB_NAME}.prx)
        set(NID_PATCH_UNSIGN)
        set(NID_PATCH_SIGN)
        if(APPLE AND CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
            set(NID_PATCH_UNSIGN COMMAND codesign --remove-signature ${PATCHED_FILE})
            set(NID_PATCH_SIGN COMMAND codesign --force --sign - ${PATCHED_FILE})
        endif()

        add_custom_command(
                OUTPUT ${PATCHED_FILE}
                COMMAND ${CMAKE_COMMAND} -E copy ${UNPATCHED_FILE} ${PATCHED_FILE}
                ${NID_PATCH_UNSIGN}
                COMMAND $<TARGET_FILE:nid_patcher> ${LIB_NAME} --preserve-export-list "${LIBC_EXPORT_LIST}" "${PATCHED_FILE}"
                ${NID_PATCH_SIGN}
                DEPENDS nid_patcher ${LIB_NAME} ${UNPATCHED_FILE} ${LIBC_EXPORT_LIST}
                COMMENT "Patching NIDs for ${LIB_NAME}"
        )

        list(APPEND PATCHED_OUTPUTS ${PATCHED_FILE})
    endif()
endforeach()


include(prx/libSceFreeType/PostScriptPrivate.cmake)

target_link_libraries(libSceUsbStorageDialog PRIVATE libSceUserService)
target_link_libraries(libSceNpGameIntent PRIVATE libSceNetCtl)
target_link_libraries(libSceNpEntitlementAccess PRIVATE libSceNetCtl)

add_subdirectory(${CMAKE_SOURCE_DIR}/3rdparty/libfvad ${CMAKE_CURRENT_BINARY_DIR}/webrtc-fvad EXCLUDE_FROM_ALL)
set_target_properties(fvad PROPERTIES C_VISIBILITY_PRESET hidden)
target_compile_options(fvad PRIVATE $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-fno-sanitize=shift>)

target_sources(libwebrtc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/prx/libwebrtc/Vad.cpp)
target_include_directories(libwebrtc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/3rdparty/libfvad/src)
target_link_libraries(libwebrtc PRIVATE fvad)

if(NOT EXISTS ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale.cc)
    message(FATAL_ERROR "libyuv: ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale.cc is missing; initialize the submodule with git submodule update --init 3rdparty/libyuv")
endif()
add_library(webrtc_yuv STATIC EXCLUDE_FROM_ALL
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/cpu_id.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/planar_functions.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/row_any.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/row_common.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/row_gcc.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale_any.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale_common.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale_gcc.cc
    ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale_uv.cc)
target_include_directories(webrtc_yuv PUBLIC ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/include)
set_target_properties(webrtc_yuv PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
target_compile_options(webrtc_yuv PRIVATE -w)
set_source_files_properties(${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale_common.cc PROPERTIES COMPILE_OPTIONS -fwrapv)
if(ARCHITECTURE STREQUAL "arm64")
    add_library(webrtc_yuv_neon64 OBJECT EXCLUDE_FROM_ALL
        ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/row_neon64.cc
        ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/scale_neon64.cc)
    add_library(webrtc_yuv_sve OBJECT EXCLUDE_FROM_ALL ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/source/row_sve.cc)
    target_compile_options(webrtc_yuv_neon64 PRIVATE -w -march=armv8-a+dotprod+i8mm)
    target_compile_options(webrtc_yuv_sve PRIVATE -w -march=armv9-a+sve2)
    foreach(part webrtc_yuv_neon64 webrtc_yuv_sve)
        target_include_directories(${part} PRIVATE ${CMAKE_SOURCE_DIR}/3rdparty/libyuv/include)
        set_target_properties(${part} PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
        target_sources(webrtc_yuv PRIVATE $<TARGET_OBJECTS:${part}>)
    endforeach()
endif()
target_link_libraries(libwebrtc PRIVATE webrtc_yuv)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(libwebrtc PRIVATE LINKER:--exclude-libs,ALL)
endif()

if(BUILD_TESTING)
    add_test_executable(guest_system_logger_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestSystemLogger.cpp)
    target_include_directories(guest_system_logger_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_system_logger_tests PRIVATE libSceSystemLogger libc libkernel)
    add_test(NAME guest_system_logger COMMAND guest_system_logger_tests)

    add_test_executable(guest_webrtc_vad_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestWebrtcVad.cpp)
    target_include_directories(guest_webrtc_vad_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_webrtc_vad_tests PRIVATE libwebrtc fvad)
    add_test(NAME guest_webrtc_vad COMMAND guest_webrtc_vad_tests)
    set_tests_properties(guest_webrtc_vad PROPERTIES TIMEOUT 20)

    add_test_executable(guest_wtf_data_log_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestWtfDataLog.cpp)
    target_include_directories(guest_wtf_data_log_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_wtf_data_log_tests PRIVATE libSceNKWebKit libSceJsc libc)
    add_test(NAME guest_wtf_data_log COMMAND guest_wtf_data_log_tests)
    add_test(NAME guest_wtf_data_log_install_first COMMAND guest_wtf_data_log_tests install-first)
    add_test(NAME guest_wtf_data_log_install_null COMMAND guest_wtf_data_log_tests install-null)
    set_tests_properties(guest_wtf_data_log guest_wtf_data_log_install_first guest_wtf_data_log_install_null PROPERTIES TIMEOUT 20)
endif()

if(BUILD_TESTING)
    add_test_executable(guest_abstract_youtube_immediate_returns_tests tests/GuestAbstractYoutubeImmediateReturns.cpp)
    target_include_directories(guest_abstract_youtube_immediate_returns_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_abstract_youtube_immediate_returns_tests PRIVATE libSceAbstractYoutube libc)
    add_test(NAME guest_abstract_youtube_immediate_returns COMMAND guest_abstract_youtube_immediate_returns_tests)

    add_test_executable(guest_playready_profile_tests tests/GuestPlayReadyProfile.cpp)
    target_include_directories(guest_playready_profile_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_playready_profile_tests PRIVATE libScePlayReady4 libc)
    add_test(NAME guest_playready_profile COMMAND guest_playready_profile_tests)
endif()

include(prx/libSceFreeType/PostScriptInfo.cmake)

if(APS5_ENABLE_TRACY)
    set_target_properties(TracyClient PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY ${UNPATCHED_DIR}
            LIBRARY_OUTPUT_DIRECTORY ${UNPATCHED_DIR}
    )
    set(TRACY_CLIENT_COPIED ${CMAKE_CURRENT_BINARY_DIR}/TracyClient.copied)
    add_custom_command(
            OUTPUT ${TRACY_CLIENT_COPIED}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${PATCHED_DIR}
            COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:TracyClient> ${PATCHED_DIR}
            COMMAND ${CMAKE_COMMAND} -E touch ${TRACY_CLIENT_COPIED}
            DEPENDS TracyClient
            COMMENT "Copying the Tracy client next to the patched libraries"
    )
    list(APPEND PATCHED_OUTPUTS ${TRACY_CLIENT_COPIED})
endif()

if(TARGET mimalloc)
    set(MIMALLOC_NAME ${CMAKE_SHARED_LIBRARY_PREFIX}mimalloc${CMAKE_SHARED_LIBRARY_SUFFIX})
    add_custom_command(
            OUTPUT ${PATCHED_DIR}/${MIMALLOC_NAME}
            COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:mimalloc> ${PATCHED_DIR}/${MIMALLOC_NAME}
            DEPENDS mimalloc
            COMMENT "Copying ${MIMALLOC_NAME} beside the libraries"
    )
    list(APPEND PATCHED_OUTPUTS ${PATCHED_DIR}/${MIMALLOC_NAME})
endif()

include(prx/libSceFreeType/BuildInfo.cmake)

include(${CMAKE_SOURCE_DIR}/cmake/PatchedRuntimeTargets.cmake)
add_patched_runtime_targets(libs ${PATCHED_OUTPUTS})
include(prx/libSceLibreSsl/ErrorQueue.cmake)
include(prx/libSceLibreSsl/MemoryBio.cmake)
include(prx/libSceLibreSsl/Cmac.cmake)

include(prx/libSceLibreSsl/ProtocolSelection.cmake)

if(BUILD_TESTING)
    add_test_executable(float_chars_tests tests/FloatChars.cpp)
    target_include_directories(float_chars_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    configure_host_test_executable(float_chars_tests)
    add_test(NAME float_chars COMMAND float_chars_tests)
    set_tests_properties(float_chars PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_paths_tests tests/GuestKernelSysPaths.cpp
        nid/src/NidCompute.cpp nid/src/Sha1.cpp)
    target_include_directories(guest_kernel_sys_paths_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_link_libraries(guest_kernel_sys_paths_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(guest_kernel_sys_paths_libraries DEPENDS
        ${PATCHED_DIR}/libkernel_sys.prx ${PATCHED_DIR}/libkernel.prx ${LIBC_PATCHED})
    add_dependencies(guest_kernel_sys_paths_tests guest_kernel_sys_paths_libraries)
    set(kernelSysPathsCases statfs symlinkat symlinkat_errors futimesat readlink_limits readlinkat_limits)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Mount namespaces exist only on Linux; elsewhere this case can only skip.
        list(APPEND kernelSysPathsCases readlink_remounts)
    endif()
    foreach(case IN LISTS kernelSysPathsCases)
        add_test(NAME guest_kernel_sys_paths_${case} COMMAND guest_kernel_sys_paths_tests ${UNPATCHED_DIR} unpatched ${case})
        add_test(NAME guest_kernel_sys_paths_${case}_patched COMMAND guest_kernel_sys_paths_tests ${PATCHED_DIR} patched ${case})
        set_tests_properties(guest_kernel_sys_paths_${case} guest_kernel_sys_paths_${case}_patched PROPERTIES TIMEOUT 20)
    endforeach()
    set_tests_properties(guest_kernel_sys_paths_symlinkat guest_kernel_sys_paths_symlinkat_patched
        guest_kernel_sys_paths_readlink_limits guest_kernel_sys_paths_readlink_limits_patched
        guest_kernel_sys_paths_readlinkat_limits guest_kernel_sys_paths_readlinkat_limits_patched PROPERTIES SKIP_RETURN_CODE 77)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set_tests_properties(guest_kernel_sys_paths_readlink_remounts guest_kernel_sys_paths_readlink_remounts_patched
            PROPERTIES SKIP_RETURN_CODE 77)
    endif()

    add_test_executable(guest_kernel_mapper_export_parity_tests tests/GuestKernelMapperExportParity.cpp
        nid/src/NidCompute.cpp nid/src/Sha1.cpp)
    target_include_directories(guest_kernel_mapper_export_parity_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_link_libraries(guest_kernel_mapper_export_parity_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(guest_kernel_mapper_export_parity_libraries DEPENDS
        ${PATCHED_DIR}/libkernel_sys.prx ${PATCHED_DIR}/libkernel.prx ${LIBC_PATCHED})
    add_dependencies(guest_kernel_mapper_export_parity_tests guest_kernel_mapper_export_parity_libraries)
    add_test(NAME guest_kernel_mapper_export_parity COMMAND guest_kernel_mapper_export_parity_tests ${UNPATCHED_DIR} unpatched)
    add_test(NAME guest_kernel_mapper_export_parity_patched COMMAND guest_kernel_mapper_export_parity_tests ${PATCHED_DIR} patched)
    set_tests_properties(guest_kernel_mapper_export_parity guest_kernel_mapper_export_parity_patched PROPERTIES TIMEOUT 20)

    add_test_executable(guest_posix_scalar_io_tests tests/GuestPosixScalarIo.cpp)
    target_include_directories(guest_posix_scalar_io_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_posix_scalar_io_tests PRIVATE libkernel libc)
    add_test(NAME guest_posix_scalar_io COMMAND guest_posix_scalar_io_tests)
    add_test_executable(guest_kernel_sys_upd_version_tests tests/GuestKernelSysUpdVersion.cpp)
    target_include_directories(guest_kernel_sys_upd_version_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_upd_version_tests PRIVATE libkernel_sys libkernel libc ${CMAKE_DL_LIBS})
    add_test(NAME guest_kernel_sys_upd_version COMMAND guest_kernel_sys_upd_version_tests)
    add_test_executable(guest_kernel_sys_sdk_version_tests tests/GuestKernelSysSdkVersion.cpp)
    target_include_directories(guest_kernel_sys_sdk_version_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_sdk_version_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_sdk_version COMMAND guest_kernel_sys_sdk_version_tests)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        foreach(fixture IN ITEMS name nid)
            add_library(guest_kernel_sys_cfi_check_${fixture}_fixture SHARED tests/GuestKernelSysCfiCheckFixture.cpp)
            target_include_directories(guest_kernel_sys_cfi_check_${fixture}_fixture PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        endforeach()
        target_compile_definitions(guest_kernel_sys_cfi_check_nid_fixture PRIVATE CFI_FIXTURE_NID)
        add_custom_command(TARGET guest_kernel_sys_cfi_check_nid_fixture POST_BUILD
            COMMAND $<TARGET_FILE:nid_patcher> guest_kernel_sys_cfi_check_nid_fixture $<TARGET_FILE:guest_kernel_sys_cfi_check_nid_fixture>
            VERBATIM)
        add_dependencies(guest_kernel_sys_cfi_check_nid_fixture nid_patcher)
        add_library(guest_kernel_sys_cfi_check_dependent_fixture SHARED tests/GuestKernelSysCfiDependentFixture.cpp)
        target_link_libraries(guest_kernel_sys_cfi_check_dependent_fixture PRIVATE guest_kernel_sys_cfi_check_name_fixture)
        set_target_properties(guest_kernel_sys_cfi_check_dependent_fixture PROPERTIES BUILD_WITH_INSTALL_RPATH ON INSTALL_RPATH "$ORIGIN")
        add_test_executable(guest_kernel_sys_cfi_slowpath_tests tests/GuestKernelSysCfiSlowPath.cpp)
        target_include_directories(guest_kernel_sys_cfi_slowpath_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(guest_kernel_sys_cfi_slowpath_tests PRIVATE libkernel_sys libkernel libc ${CMAKE_DL_LIBS})
        add_dependencies(guest_kernel_sys_cfi_slowpath_tests guest_kernel_sys_cfi_check_name_fixture guest_kernel_sys_cfi_check_nid_fixture
            guest_kernel_sys_cfi_check_dependent_fixture)
        add_test(NAME guest_kernel_sys_cfi_slowpath COMMAND guest_kernel_sys_cfi_slowpath_tests $<TARGET_FILE:guest_kernel_sys_cfi_check_name_fixture>
            $<TARGET_FILE:guest_kernel_sys_cfi_check_nid_fixture> $<TARGET_FILE:guest_kernel_sys_cfi_check_dependent_fixture>)
        set_tests_properties(guest_kernel_sys_cfi_slowpath PROPERTIES TIMEOUT 30)
    endif()

    add_test_executable(guest_kernel_sys_app_category_tests tests/GuestKernelSysAppCategory.cpp)
    target_include_directories(guest_kernel_sys_app_category_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_app_category_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_app_category COMMAND guest_kernel_sys_app_category_tests)
    add_test_executable(guest_kernel_sys_console_identity_tests tests/GuestKernelSysConsoleIdentity.cpp)
    target_include_directories(guest_kernel_sys_console_identity_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_console_identity_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_console_identity COMMAND guest_kernel_sys_console_identity_tests)
    add_test_executable(guest_kernel_sys_cpumode_tests tests/GuestKernelSysCpumode.cpp)
    target_include_directories(guest_kernel_sys_cpumode_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_cpumode_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_cpumode COMMAND guest_kernel_sys_cpumode_tests)
    add_test_executable(guest_kernel_sys_neo_mode_tests tests/GuestKernelSysNeoMode.cpp)
    target_include_directories(guest_kernel_sys_neo_mode_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_neo_mode_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_neo_mode COMMAND guest_kernel_sys_neo_mode_tests)
    set_tests_properties(guest_kernel_sys_neo_mode PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_neo_mode_tests tests/GuestKernelSysNeoMode.cpp)
    target_include_directories(guest_kernel_neo_mode_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_neo_mode_tests PRIVATE libkernel libc)
    add_test(NAME guest_kernel_neo_mode COMMAND guest_kernel_neo_mode_tests)
    set_tests_properties(guest_kernel_neo_mode PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_app_category_tests tests/GuestKernelSysAppCategory.cpp)
    target_include_directories(guest_kernel_app_category_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_app_category_tests PRIVATE libkernel libc)
    add_test(NAME guest_kernel_app_category COMMAND guest_kernel_app_category_tests)


    add_test_executable(guest_kernel_sys_constant_unknowns_tests tests/GuestKernelSysConstantUnknowns.cpp)
    target_include_directories(guest_kernel_sys_constant_unknowns_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_constant_unknowns_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_constant_unknowns COMMAND guest_kernel_sys_constant_unknowns_tests)
    set_tests_properties(guest_kernel_sys_constant_unknowns PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_process_property_tests tests/GuestKernelProcessProperty.cpp)
    target_include_directories(guest_kernel_sys_process_property_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_process_property_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_process_property COMMAND guest_kernel_sys_process_property_tests)
    set_tests_properties(guest_kernel_sys_process_property PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_sys_named_object_tests tests/GuestKernelSysNamedObject.cpp)
    target_include_directories(guest_kernel_sys_named_object_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_named_object_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_named_object COMMAND guest_kernel_sys_named_object_tests)
    set_tests_properties(guest_kernel_sys_named_object PROPERTIES TIMEOUT 20)
    add_test_executable(nid_buffer_validation_tests nid/tests/BufferValidation.cpp)
    target_include_directories(nid_buffer_validation_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_compile_features(nid_buffer_validation_tests PRIVATE cxx_std_20)
    add_test(NAME nid_buffer_validation COMMAND nid_buffer_validation_tests)
    set_tests_properties(nid_buffer_validation PROPERTIES TIMEOUT 10)
    add_test_executable(nid_compute_tests nid/tests/NidComputeTests.cpp
        nid/src/NidCompute.cpp nid/src/Sha1.cpp)
    target_include_directories(nid_compute_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_compile_features(nid_compute_tests PRIVATE cxx_std_20)
    configure_host_test_executable(nid_compute_tests)
    add_test(NAME nid_compute COMMAND nid_compute_tests)
    set_tests_properties(nid_compute PROPERTIES TIMEOUT 10)

    add_test_executable(guest_dinkumware_fetch_tests NO_RUNTIME_DLL_STAGING
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestDinkumwareFetch.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/NidCompute.cpp ${CMAKE_CURRENT_SOURCE_DIR}/nid/src/Sha1.cpp)
    target_include_directories(guest_dinkumware_fetch_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_link_libraries(guest_dinkumware_fetch_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(guest_dinkumware_fetch_libraries DEPENDS ${LIBC_PATCHED})
    add_dependencies(guest_dinkumware_fetch_tests guest_dinkumware_fetch_libraries)
    foreach(operation IN ITEMS and or xor)
        foreach(width IN ITEMS 1 2 4 8)
            add_test(NAME guest_dinkumware_fetch_${operation}_${width} COMMAND guest_dinkumware_fetch_tests
                $<TARGET_FILE_DIR:libc> unpatched ${operation} ${width})
            add_test(NAME guest_dinkumware_fetch_${operation}_${width}_patched COMMAND guest_dinkumware_fetch_tests
                ${PATCHED_DIR} patched ${operation} ${width})
            set_tests_properties(guest_dinkumware_fetch_${operation}_${width}
                guest_dinkumware_fetch_${operation}_${width}_patched PROPERTIES TIMEOUT 20)
        endforeach()
    endforeach()
    add_test(NAME guest_dinkumware_fetch_add_8 COMMAND guest_dinkumware_fetch_tests
        $<TARGET_FILE_DIR:libc> unpatched add 8)
    add_test(NAME guest_dinkumware_fetch_add_8_patched COMMAND guest_dinkumware_fetch_tests
        ${PATCHED_DIR} patched add 8)
    set_tests_properties(guest_dinkumware_fetch_add_8
        guest_dinkumware_fetch_add_8_patched PROPERTIES TIMEOUT 20)
    add_test_executable(pe_import_first_tests allocator/tests/PeImportFirstTests.cpp allocator/PeImportFirst.cpp)
    target_include_directories(pe_import_first_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_features(pe_import_first_tests PRIVATE cxx_std_20)
    add_test(NAME pe_import_first COMMAND pe_import_first_tests)
    set_tests_properties(pe_import_first PROPERTIES TIMEOUT 10)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test_executable(patched_self_imports_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/PatchedSelfImports.cpp)
        target_compile_features(patched_self_imports_tests PRIVATE cxx_std_20)
        add_dependencies(patched_self_imports_tests libs)
        add_test(NAME patched_self_imports COMMAND patched_self_imports_tests ${PATCHED_DIR})
        set_tests_properties(patched_self_imports PROPERTIES TIMEOUT 30)
    endif()

    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        set(public_header_compiler_args)
        if(APPLE)
            foreach(architecture IN LISTS CMAKE_OSX_ARCHITECTURES)
                list(APPEND public_header_compiler_args --compiler-arg=-arch "--compiler-arg=${architecture}")
            endforeach()
            if(CMAKE_OSX_SYSROOT)
                list(APPEND public_header_compiler_args --compiler-arg=-isysroot "--compiler-arg=${CMAKE_OSX_SYSROOT}")
            endif()
        endif()
        set(public_header_manifest "${CMAKE_CURRENT_BINARY_DIR}/public_headers.json")
        add_test(NAME public_headers COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_public_headers.py --audit-only --manifest "${public_header_manifest}")
        set_tests_properties(public_headers PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE FIXTURES_SETUP public_headers_manifest)
        foreach(batch RANGE 0 255)
            add_test(NAME public_headers_compile_${batch} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_public_headers.py --compiler ${CMAKE_CXX_COMPILER} ${public_header_compiler_args}
                --manifest "${public_header_manifest}" --batch-index ${batch} --batch-count 256)
            set_tests_properties(public_headers_compile_${batch} PROPERTIES TIMEOUT 30 FIXTURES_REQUIRED public_headers_manifest)
        endforeach()
        add_test(NAME nid_gnu_hash COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_gnu_hash.py $<TARGET_FILE:nid_patcher>)
        add_test(NAME nid_elf_duplicates COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_elf_duplicates.py $<TARGET_FILE:nid_patcher>)
        add_test(NAME nid_mangled_imports COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_mangled_imports.py $<TARGET_FILE:nid_patcher>)
        add_test(NAME nid_patcher_macho COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_macho_nids.py $<TARGET_FILE:nid_patcher>)
        add_test(NAME nid_patcher_native_paths COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_native_paths.py $<TARGET_FILE:nid_patcher>)
        set_tests_properties(nid_patcher_native_paths PROPERTIES TIMEOUT 30)
        if(CMAKE_GENERATOR MATCHES "^Ninja")
            add_test(NAME nid_patch_dependencies COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_patch_dependencies.py --mode graph
                --build "${CMAKE_BINARY_DIR}" --ninja "${CMAKE_MAKE_PROGRAM}" --config "$<CONFIG>")
            add_test(NAME nid_patch_dependencies_helper COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_patch_dependencies.py --mode helper
                --cmake "${CMAKE_COMMAND}" --ninja "${CMAKE_MAKE_PROGRAM}"
                --generator "${CMAKE_GENERATOR}" --config "$<CONFIG>")
            add_test(NAME nid_patch_module_targets COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_patch_dependencies.py --mode aliases
                --cmake "${CMAKE_COMMAND}" --ninja "${CMAKE_MAKE_PROGRAM}" --config "$<CONFIG>")
            set_tests_properties(nid_patch_dependencies nid_patch_dependencies_helper PROPERTIES TIMEOUT 20)
            set_tests_properties(nid_patch_module_targets PROPERTIES TIMEOUT 30)
        endif()
    endif()
    add_test_executable(patched_libraries_tests tests/PatchedLibraries.cpp)
    add_dependencies(patched_libraries_tests libs)
    if(Python3_Interpreter_FOUND)
        add_test(NAME nid_pe_references COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_pe_references.py $<TARGET_FILE:nid_patcher>)
    endif()
    configure_host_test_executable(patched_libraries_tests)
    add_test(NAME patched_libraries COMMAND patched_libraries_tests ${PATCHED_DIR})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_library(host_libstdcxx_exception_module SHARED tests/HostLibstdcxxExceptionModule.cpp)
        target_link_libraries(host_libstdcxx_exception_module PRIVATE ${PATCHED_DIR}/libc.prx)
        add_dependencies(host_libstdcxx_exception_module libs)
        add_test_executable(host_libstdcxx_exception_tests tests/HostLibstdcxxException.cpp)
        target_link_libraries(host_libstdcxx_exception_tests PRIVATE host_libstdcxx_exception_module ${PATCHED_DIR}/libc.prx)
        add_dependencies(host_libstdcxx_exception_tests libs)
        set_target_properties(host_libstdcxx_exception_module host_libstdcxx_exception_tests PROPERTIES BUILD_RPATH ${PATCHED_DIR})
        add_test(NAME host_libstdcxx_exception COMMAND host_libstdcxx_exception_tests)
        set_tests_properties(host_libstdcxx_exception PROPERTIES TIMEOUT 20)
    endif()
    if(Python3_Interpreter_FOUND)
        add_test(NAME nid_elf_layout COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_elf_layout.py $<TARGET_FILE:nid_patcher>)
    endif()
    add_test_executable(guest_appinstutil_declarations_tests tests/GuestAppInstUtilDeclarations.cpp)
    target_include_directories(guest_appinstutil_declarations_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_appinstutil_declarations_tests PRIVATE libSceAppInstUtil libkernel libc)
    add_test(NAME guest_appinstutil_declarations COMMAND guest_appinstutil_declarations_tests)
    set_tests_properties(guest_appinstutil_declarations PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_pwrite_tests tests/GuestKernelSysPwrite.cpp
        nid/src/NidCompute.cpp nid/src/Sha1.cpp)
    target_include_directories(guest_kernel_sys_pwrite_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_link_libraries(guest_kernel_sys_pwrite_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(guest_kernel_sys_pwrite_libraries DEPENDS
        ${PATCHED_DIR}/libkernel_sys.prx ${PATCHED_DIR}/libkernel.prx ${LIBC_PATCHED})
    add_dependencies(guest_kernel_sys_pwrite_tests guest_kernel_sys_pwrite_libraries)
    add_test(NAME guest_kernel_sys_pwrite COMMAND guest_kernel_sys_pwrite_tests ${UNPATCHED_DIR} unpatched)
    add_test(NAME guest_kernel_sys_pwrite_patched COMMAND guest_kernel_sys_pwrite_tests ${PATCHED_DIR} patched)
    set_tests_properties(guest_kernel_sys_pwrite guest_kernel_sys_pwrite_patched PROPERTIES TIMEOUT 20)
    add_test_executable(guest_media_framework_interface_catalog_exports_tests tests/GuestMediaFrameworkInterfaceCatalogExports.cpp)
    target_include_directories(guest_media_framework_interface_catalog_exports_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_media_framework_interface_catalog_exports_tests PRIVATE libSceMediaFrameworkInterface libkernel libc)
    add_test(NAME guest_media_framework_interface_catalog_exports COMMAND guest_media_framework_interface_catalog_exports_tests)
    set_tests_properties(guest_media_framework_interface_catalog_exports PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_tests tests/GuestKernelSys.cpp)
    target_include_directories(guest_kernel_sys_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_tests PRIVATE libkernel_sys libSceNet libSceAmpr libkernel libc)
    add_test(NAME guest_kernel_sys COMMAND guest_kernel_sys_tests)
    set_tests_properties(guest_kernel_sys PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_vm_map_timestamp_tests tests/GuestKernelSysVmMapTimestamp.cpp)
    target_include_directories(guest_kernel_sys_vm_map_timestamp_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_vm_map_timestamp_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_vm_map_timestamp COMMAND guest_kernel_sys_vm_map_timestamp_tests)
    set_tests_properties(guest_kernel_sys_vm_map_timestamp PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_thread_defaults_tests tests/GuestKernelSysThreadDefaults.cpp)
    target_include_directories(guest_kernel_sys_thread_defaults_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_thread_defaults_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_thread_defaults COMMAND guest_kernel_sys_thread_defaults_tests)
    set_tests_properties(guest_kernel_sys_thread_defaults PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_kld_tests tests/GuestKernelSysKld.cpp)
    target_include_directories(guest_kernel_sys_kld_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_kld_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_kld COMMAND guest_kernel_sys_kld_tests)
    set_tests_properties(guest_kernel_sys_kld PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_barrier_tests tests/GuestKernelSysBarrier.cpp)
    target_include_directories(guest_kernel_sys_barrier_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_barrier_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_barrier COMMAND guest_kernel_sys_barrier_tests)
    set_tests_properties(guest_kernel_sys_barrier PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_execve_tests tests/GuestKernelSysExecve.cpp)
    target_include_directories(guest_kernel_sys_execve_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_execve_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_execve COMMAND guest_kernel_sys_execve_tests)
    set_tests_properties(guest_kernel_sys_execve PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_execvpe_tests tests/GuestKernelSysExecvpe.cpp)
    target_include_directories(guest_kernel_sys_execvpe_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_execvpe_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_execvpe COMMAND guest_kernel_sys_execvpe_tests)
    set_tests_properties(guest_kernel_sys_execvpe PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_nanosleep_tests tests/GuestKernelSysNanosleep.cpp)
    target_include_directories(guest_kernel_sys_nanosleep_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_nanosleep_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_nanosleep COMMAND guest_kernel_sys_nanosleep_tests)
    set_tests_properties(guest_kernel_sys_nanosleep PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_adjtime_tests tests/GuestKernelSysAdjtime.cpp)
    target_include_directories(guest_kernel_sys_adjtime_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_adjtime_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_adjtime COMMAND guest_kernel_sys_adjtime_tests)
    set_tests_properties(guest_kernel_sys_adjtime PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_pthread_tests tests/GuestKernelSysPthread.cpp)
    target_include_directories(guest_kernel_sys_pthread_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_pthread_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_pthread COMMAND guest_kernel_sys_pthread_tests)
    add_test_executable(guest_kernel_sys_constants_tests tests/GuestKernelSysConstants.cpp)
    target_include_directories(guest_kernel_sys_constants_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_constants_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_constants COMMAND guest_kernel_sys_constants_tests)
    set_tests_properties(guest_kernel_sys_constants PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_dup_tests tests/GuestKernelSysDup.cpp)
    target_include_directories(guest_kernel_sys_dup_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_dup_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_dup COMMAND guest_kernel_sys_dup_tests)
    set_tests_properties(guest_kernel_sys_dup PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_normalize_path_tests tests/GuestKernelSysNormalizePath.cpp)
    target_include_directories(guest_kernel_sys_normalize_path_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_normalize_path_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_normalize_path COMMAND guest_kernel_sys_normalize_path_tests)
    set_tests_properties(guest_kernel_sys_normalize_path PROPERTIES TIMEOUT 20)
    add_test_executable(guest_firmware_constant_returns_tests tests/GuestFirmwareConstantReturns.cpp)
    target_include_directories(guest_firmware_constant_returns_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_firmware_constant_returns_tests PRIVATE libSceAvSetting libSceComposite libSceFsInternalForVsh libSceHttpCache libScePlayReady libScePSNowGkp libSceSdma libSceSsl libSceSystemLogger2 libSceVisionManager libmdbg_syscore libkernel libc)
    add_test(NAME guest_firmware_constant_returns COMMAND guest_firmware_constant_returns_tests)
    set_tests_properties(guest_firmware_constant_returns PROPERTIES TIMEOUT 20)
    add_test_executable(guest_bemp2sys_tests tests/GuestBemp2sys.cpp)
    target_include_directories(guest_bemp2sys_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_bemp2sys_tests PRIVATE libSceBemp2sys libkernel libc)
    add_test(NAME guest_bemp2sys COMMAND guest_bemp2sys_tests)
    set_tests_properties(guest_bemp2sys PROPERTIES TIMEOUT 20)
    add_test_executable(guest_playready_tests tests/GuestPlayReady.cpp)
    target_include_directories(guest_playready_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_playready_tests PRIVATE libScePlayReady libkernel libc)
    add_test(NAME guest_playready COMMAND guest_playready_tests)
    set_tests_properties(guest_playready PROPERTIES TIMEOUT 20)
    add_test_executable(guest_sdec_version_tests tests/GuestSdecVersion.cpp)
    target_include_directories(guest_sdec_version_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_sdec_version_tests PRIVATE libSceVdecSavc libSceVdecSavc2 libSceVdecShevc libkernel libc)
    add_test(NAME guest_sdec_version COMMAND guest_sdec_version_tests)
    set_tests_properties(guest_sdec_version PROPERTIES TIMEOUT 20)
    if(Python3_Interpreter_FOUND)
        add_test(NAME nid_verneed COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_verneed.py $<TARGET_FILE:nid_patcher>)
    endif()
    add_test_executable(guest_kernel_sys_threads_tests tests/GuestKernelSysThreads.cpp
        nid/src/NidCompute.cpp nid/src/Sha1.cpp)
    target_include_directories(guest_kernel_sys_threads_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_link_libraries(guest_kernel_sys_threads_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(guest_kernel_sys_threads_libraries DEPENDS
        ${PATCHED_DIR}/libkernel_sys.prx ${PATCHED_DIR}/libkernel.prx ${LIBC_PATCHED})
    add_dependencies(guest_kernel_sys_threads_tests guest_kernel_sys_threads_libraries)
    configure_host_test_executable(guest_kernel_sys_threads_tests)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME guest_kernel_sys_threads_main_late_load COMMAND guest_kernel_sys_threads_tests ${UNPATCHED_DIR} unpatched main_late_load)
        add_test(NAME guest_kernel_sys_threads_main_late_load_patched COMMAND guest_kernel_sys_threads_tests ${PATCHED_DIR} patched main_late_load)
        set_tests_properties(guest_kernel_sys_threads_main_late_load guest_kernel_sys_threads_main_late_load_patched PROPERTIES TIMEOUT 20)
    endif()
    foreach(case IN ITEMS main)
        add_test(NAME guest_kernel_sys_threads_${case} COMMAND guest_kernel_sys_threads_tests ${UNPATCHED_DIR} unpatched ${case})
        add_test(NAME guest_kernel_sys_threads_${case}_patched COMMAND guest_kernel_sys_threads_tests ${PATCHED_DIR} patched ${case})
        set_tests_properties(guest_kernel_sys_threads_${case} guest_kernel_sys_threads_${case}_patched PROPERTIES TIMEOUT 20)
    endforeach()

    add_test_executable(guest_gnm_neo_packets_tests tests/GuestGnmNeoPackets.cpp)
    target_include_directories(guest_gnm_neo_packets_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_gnm_neo_packets_tests PRIVATE libSceGnmDriverForNeoMode libc)
    add_test(NAME guest_gnm_neo_packets COMMAND guest_gnm_neo_packets_tests)
    if(APPLE)
        add_subdirectory(tests/write_watch)
        add_subdirectory(tests/guest_arena)
        add_subdirectory(tests/guest_cpu)
        add_subdirectory(tests/host_arguments)
    endif()
    add_test_executable(guest_kernel_sys_pthread_np_tests tests/GuestKernelSysPthreadNp.cpp)
    target_include_directories(guest_kernel_sys_pthread_np_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_pthread_np_tests PRIVATE libkernel_sys libkernel libc)
    foreach(pthreadNpMode IN ITEMS rwlockattr kind stack attr)
        add_test(NAME guest_kernel_sys_pthread_np_${pthreadNpMode} COMMAND guest_kernel_sys_pthread_np_tests ${pthreadNpMode})
        set_tests_properties(guest_kernel_sys_pthread_np_${pthreadNpMode} PROPERTIES TIMEOUT 20)
    endforeach()
    add_test_executable(guest_kernel_sys_module_internal_tests tests/GuestKernelSysModuleInternal.cpp)
    target_include_directories(guest_kernel_sys_module_internal_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_module_internal_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_module_internal COMMAND guest_kernel_sys_module_internal_tests)
    set_tests_properties(guest_kernel_sys_module_internal PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_login_tests tests/GuestKernelSysLogin.cpp)
    target_include_directories(guest_kernel_sys_login_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_login_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_login COMMAND guest_kernel_sys_login_tests)


    add_test_executable(guest_kernel_sys_uuid_tests tests/GuestKernelSysUuid.cpp)
    target_include_directories(guest_kernel_sys_uuid_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_uuid_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_uuid COMMAND guest_kernel_sys_uuid_tests)
    set_tests_properties(guest_kernel_sys_uuid PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_sys_lwfs_tests tests/GuestKernelSysLwfs.cpp)
    target_include_directories(guest_kernel_sys_lwfs_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_lwfs_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_lwfs COMMAND guest_kernel_sys_lwfs_tests)
    set_tests_properties(guest_kernel_sys_lwfs PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_sys_thread_name_tests tests/GuestKernelSysThreadName.cpp)
    target_include_directories(guest_kernel_sys_thread_name_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_thread_name_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_thread_name COMMAND guest_kernel_sys_thread_name_tests)
    set_tests_properties(guest_kernel_sys_thread_name PROPERTIES TIMEOUT 20)

    add_test_executable(crash_text_tests tests/CrashText.cpp)
    target_include_directories(crash_text_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME crash_text COMMAND crash_text_tests)
    add_test_executable(cache_flush_emulation_tests tests/CacheFlushEmulation.cpp)
    target_include_directories(cache_flush_emulation_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_dependencies(cache_flush_emulation_tests libc)
        target_link_libraries(cache_flush_emulation_tests PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME cache_flush_emulation COMMAND cache_flush_emulation_tests $<TARGET_FILE:libc>)
    else()
        add_test(NAME cache_flush_emulation COMMAND cache_flush_emulation_tests)
    endif()
    set_tests_properties(cache_flush_emulation PROPERTIES TIMEOUT 20)
    add_test_executable(log_repeat_filter_tests tests/LogRepeatFilter.cpp)
    target_include_directories(log_repeat_filter_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME log_repeat_filter COMMAND log_repeat_filter_tests)
    add_test_executable(guest_log_repeats_tests tests/GuestLogRepeats.cpp)
    target_include_directories(guest_log_repeats_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_log_repeats_tests PRIVATE libkernel libc)
    add_test(NAME guest_log_repeats COMMAND guest_log_repeats_tests)
    set_tests_properties(guest_log_repeats PROPERTIES TIMEOUT 20)
    add_test_executable(guest_kernel_sys_pselect_tests tests/GuestKernelSysPselect.cpp)
    target_include_directories(guest_kernel_sys_pselect_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_pselect_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_pselect COMMAND guest_kernel_sys_pselect_tests)
    set_tests_properties(guest_kernel_sys_pselect PROPERTIES TIMEOUT 20)


    add_test_executable(guest_kernel_sys_wait_tests tests/GuestKernelSysWait.cpp
        nid/src/NidCompute.cpp nid/src/Sha1.cpp)
    target_include_directories(guest_kernel_sys_wait_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    target_link_libraries(guest_kernel_sys_wait_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(guest_kernel_sys_wait_libraries DEPENDS
        ${PATCHED_DIR}/libkernel_sys.prx ${PATCHED_DIR}/libkernel.prx ${LIBC_PATCHED})
    add_dependencies(guest_kernel_sys_wait_tests guest_kernel_sys_wait_libraries)
    foreach(case IN ITEMS wait3 wait4 _wait4)
        add_test(NAME guest_kernel_sys_wait_${case} COMMAND guest_kernel_sys_wait_tests ${UNPATCHED_DIR} unpatched ${case})
        add_test(NAME guest_kernel_sys_wait_${case}_patched COMMAND guest_kernel_sys_wait_tests ${PATCHED_DIR} patched ${case})
        set_tests_properties(guest_kernel_sys_wait_${case} guest_kernel_sys_wait_${case}_patched PROPERTIES TIMEOUT 20)
    endforeach()
    add_test_executable(guest_voice_port_attr_tests tests/GuestVoicePortAttr.cpp)
    target_include_directories(guest_voice_port_attr_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_voice_port_attr_tests PRIVATE libSceVoice libc)
    add_test(NAME guest_voice_port_attr COMMAND guest_voice_port_attr_tests)

    add_test_executable(guest_remoteplay_tests tests/GuestRemoteplay.cpp)
    target_include_directories(guest_remoteplay_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_remoteplay_tests PRIVATE libSceRemoteplay libc)
    add_test(NAME guest_remoteplay COMMAND guest_remoteplay_tests)

    add_test_executable(guest_gnm_neo_retail_tests tests/GuestGnmNeoRetail.cpp)
    target_include_directories(guest_gnm_neo_retail_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_gnm_neo_retail_tests PRIVATE libSceGnmDriverForNeoMode libc)
    add_test(NAME guest_gnm_neo_retail COMMAND guest_gnm_neo_retail_tests)

    add_test_executable(guest_abstract_storage_trivial_returns_tests tests/GuestAbstractStorageTrivialReturns.cpp)
    target_include_directories(guest_abstract_storage_trivial_returns_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_abstract_storage_trivial_returns_tests PRIVATE libSceAbstractStorage libc)
    add_test(NAME guest_abstract_storage_trivial_returns COMMAND guest_abstract_storage_trivial_returns_tests)
    add_test_executable(guest_abstract_youtube_trivial_returns_tests tests/GuestAbstractYoutubeTrivialReturns.cpp)
    target_include_directories(guest_abstract_youtube_trivial_returns_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_abstract_youtube_trivial_returns_tests PRIVATE libSceAbstractYoutube libc)
    add_test(NAME guest_abstract_youtube_trivial_returns COMMAND guest_abstract_youtube_trivial_returns_tests)
    add_test_executable(guest_gnm_neo_context_state_internal_tests tests/GuestGnmNeoContextStateInternal.cpp)
    target_include_directories(guest_gnm_neo_context_state_internal_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_gnm_neo_context_state_internal_tests PRIVATE libSceGnmDriverForNeoMode libc)
    add_test(NAME guest_gnm_neo_context_state_internal COMMAND guest_gnm_neo_context_state_internal_tests)

    add_test_executable(guest_vr_tracker_devices_tests tests/GuestVrTrackerDevices.cpp)
    target_include_directories(guest_vr_tracker_devices_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_vr_tracker_devices_tests PRIVATE libSceVrTracker libc)
    add_test(NAME guest_vr_tracker_devices COMMAND guest_vr_tracker_devices_tests)

    add_test_executable(guest_vr_tracker_tests tests/GuestVrTracker.cpp)
    target_include_directories(guest_vr_tracker_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_vr_tracker_tests PRIVATE libSceVrTracker libkernel libc)
    add_test(NAME guest_vr_tracker COMMAND guest_vr_tracker_tests)

    add_test_executable(guest_tts_core_g3_bc_unknown_returns_tests tests/GuestTtsCoreG3BcUnknownReturns.cpp)
    target_include_directories(guest_tts_core_g3_bc_unknown_returns_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_tts_core_g3_bc_unknown_returns_tests PRIVATE libSceTtsCoreG3Bc libc)
    add_test(NAME guest_tts_core_g3_bc_unknown_returns COMMAND guest_tts_core_g3_bc_unknown_returns_tests)
    add_test_executable(guest_move_tests tests/GuestMove.cpp)
    target_include_directories(guest_move_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_move_tests PRIVATE libSceMove libc)
    add_test(NAME guest_move COMMAND guest_move_tests)

    add_test_executable(guest_pthread_create_suspended_tests tests/GuestPthreadCreateSuspended.cpp)
    target_include_directories(guest_pthread_create_suspended_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_pthread_create_suspended_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_pthread_create_suspended COMMAND guest_pthread_create_suspended_tests)
    set_tests_properties(guest_pthread_create_suspended PROPERTIES TIMEOUT 20)

    add_test_executable(guest_np_party_tests tests/GuestNpParty.cpp)
    target_include_directories(guest_np_party_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_party_tests PRIVATE libSceNpParty libc)
    add_test(NAME guest_np_party COMMAND guest_np_party_tests)

    add_test_executable(guest_np_ps4_imports_tests tests/GuestNpPs4Imports.cpp)
    target_include_directories(guest_np_ps4_imports_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_ps4_imports_tests PRIVATE libSceNpMatching2 libSceNpSignaling libSceNpTrophy libc)
    add_test(NAME guest_np_ps4_imports COMMAND guest_np_ps4_imports_tests)

    add_test_executable(guest_np_common_tests tests/GuestNpCommon.cpp)
    target_include_directories(guest_np_common_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_common_tests PRIVATE libSceNpCommon libkernel libc)
    foreach(testCase IN ITEMS ids sync clock wake utf8 alloc jws xml)
        add_test(NAME guest_np_common_${testCase} COMMAND guest_np_common_tests ${testCase})
        set_tests_properties(guest_np_common_${testCase} PROPERTIES TIMEOUT 20)
    endforeach()

    add_test_executable(guest_np_common_runtime_tests tests/GuestNpCommonRuntime.cpp)
    target_include_directories(guest_np_common_runtime_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_common_runtime_tests PRIVATE libSceNpCommon libkernel libc)
    add_test(NAME guest_np_common_runtime COMMAND guest_np_common_runtime_tests)
    set_tests_properties(guest_np_common_runtime PROPERTIES TIMEOUT 20)

    add_test_executable(guest_xml_value_types_tests tests/GuestXmlValueTypes.cpp)
    target_include_directories(guest_xml_value_types_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_xml_value_types_tests PRIVATE libSceXml libkernel libc)
    add_test(NAME guest_xml_value_types COMMAND guest_xml_value_types_tests)
    set_tests_properties(guest_xml_value_types PROPERTIES TIMEOUT 20)

    add_test_executable(guest_fontconfig_current_tests tests/GuestFontconfigCurrent.cpp)
    target_include_directories(guest_fontconfig_current_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_fontconfig_current_tests PRIVATE libfontconfig libkernel libc)
    add_test(NAME guest_fontconfig_current COMMAND guest_fontconfig_current_tests)
    set_tests_properties(guest_fontconfig_current PROPERTIES TIMEOUT 20)

    add_test_executable(guest_xml_initializer_tests tests/GuestXmlInitializer.cpp)
    target_include_directories(guest_xml_initializer_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_xml_initializer_tests PRIVATE libSceXml libkernel libc)
    add_test(NAME guest_xml_initializer COMMAND guest_xml_initializer_tests)
    set_tests_properties(guest_xml_initializer PROPERTIES TIMEOUT 20)

    add_test_executable(guest_offline_imports_tests tests/GuestOfflineImports.cpp)
    target_include_directories(guest_offline_imports_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_offline_imports_tests PRIVATE libSceHttp libSceNpEntitlementAccess libSceRudp libSceVideoRecordingP libc)
    add_test(NAME guest_offline_imports COMMAND guest_offline_imports_tests)
    if(Python3_Interpreter_FOUND)
        add_test(NAME nid_shared_strings COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/nid/tests/test_shared_strings.py $<TARGET_FILE:nid_patcher>)
    endif()

    add_test_executable(guest_content_library_tests tests/GuestContentLibrary.cpp)
    target_include_directories(guest_content_library_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_content_library_tests PRIVATE libSceContentSearch libSceContentDelete libSceVideoRecordingP libc)
    add_test(NAME guest_content_library COMMAND guest_content_library_tests)

    add_test_executable(guest_share_utility_advance_tests tests/GuestShareUtilityAdvance.cpp)
    target_include_directories(guest_share_utility_advance_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_share_utility_advance_tests PRIVATE libSceShareUtility libc)
    add_test(NAME guest_share_utility_advance COMMAND guest_share_utility_advance_tests)
    add_test_executable(guest_entitlements_tests tests/GuestEntitlements.cpp)
    target_include_directories(guest_entitlements_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_entitlements_tests PRIVATE libSceNpEntitlementAccess libc)
    add_test(NAME guest_entitlements COMMAND guest_entitlements_tests)
    add_test(NAME guest_entitlements_missing COMMAND guest_entitlements_tests missing)
    add_test(NAME guest_entitlements_disk COMMAND guest_entitlements_tests disk)

    add_test_executable(guest_signin_dialog_tests tests/GuestSigninDialog.cpp)
    target_include_directories(guest_signin_dialog_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_signin_dialog_tests PRIVATE libSceSigninDialog libc)
    add_test(NAME guest_signin_dialog COMMAND guest_signin_dialog_tests)

    add_test_executable(guest_audiodec_cpu_tests tests/GuestAudiodecCpu.cpp)
    target_include_directories(guest_audiodec_cpu_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_audiodec_cpu_tests PRIVATE libSceAudiodecCpu libc)
    add_test(NAME guest_audiodec_cpu COMMAND guest_audiodec_cpu_tests)

    add_test_executable(guest_usb_storage_dialog_tests tests/GuestUsbStorageDialog.cpp)
    target_include_directories(guest_usb_storage_dialog_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_usb_storage_dialog_tests PRIVATE libSceUsbStorageDialog libSceUserService libc)
    add_test(NAME guest_usb_storage_dialog COMMAND guest_usb_storage_dialog_tests)

    add_test_executable(guest_game_live_streaming_tests tests/GuestGameLiveStreaming.cpp)
    target_include_directories(guest_game_live_streaming_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_game_live_streaming_tests PRIVATE libSceGameLiveStreaming libc)
    add_test(NAME guest_game_live_streaming COMMAND guest_game_live_streaming_tests)

    add_test_executable(guest_kernel_sys_revoke_tests tests/GuestKernelSysRevoke.cpp)
    target_include_directories(guest_kernel_sys_revoke_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_revoke_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_revoke COMMAND guest_kernel_sys_revoke_tests)
    set_tests_properties(guest_kernel_sys_revoke PROPERTIES TIMEOUT 20)

    add_test_executable(guest_netctl_ap_tests tests/GuestNetCtlAp.cpp)
    target_include_directories(guest_netctl_ap_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_netctl_ap_tests PRIVATE libSceNetCtlAp libc)
    add_test(NAME guest_netctl_ap COMMAND guest_netctl_ap_tests)

    add_test_executable(guest_netctl_ap_dialog_tests tests/GuestNetCtlApDialog.cpp)
    target_include_directories(guest_netctl_ap_dialog_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_netctl_ap_dialog_tests PRIVATE libSceNetCtlApDialog libc)
    add_test(NAME guest_netctl_ap_dialog COMMAND guest_netctl_ap_dialog_tests)

    add_test_executable(guest_np_auth_tests tests/GuestNpAuth.cpp)
    target_include_directories(guest_np_auth_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_auth_tests PRIVATE libSceNpAuth libc)
    add_test(NAME guest_np_auth COMMAND guest_np_auth_tests)

    add_test_executable(guest_rudp_status_tests tests/GuestRudpStatus.cpp)
    target_include_directories(guest_rudp_status_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_rudp_status_tests PRIVATE libSceRudp libc)
    add_test(NAME guest_rudp_status COMMAND guest_rudp_status_tests)

    add_test_executable(guest_rudp_context_queries_tests tests/GuestRudpContextQueries.cpp)
    target_include_directories(guest_rudp_context_queries_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_rudp_context_queries_tests PRIVATE libSceRudp libc)
    add_test(NAME guest_rudp_context_queries COMMAND guest_rudp_context_queries_tests)

    add_test_executable(guest_rudp_pump_tests tests/GuestRudpPump.cpp)
    target_include_directories(guest_rudp_pump_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_rudp_pump_tests PRIVATE libSceRudp libc)
    add_test(NAME guest_rudp_pump COMMAND guest_rudp_pump_tests)

    add_test_executable(guest_rudp_context_lifecycle_tests tests/GuestRudpContextLifecycle.cpp)
    target_include_directories(guest_rudp_context_lifecycle_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_rudp_context_lifecycle_tests PRIVATE libSceRudp libc)
    add_test(NAME guest_rudp_context_lifecycle COMMAND guest_rudp_context_lifecycle_tests)

    add_test_executable(guest_rudp_poll_tests tests/GuestRudpPoll.cpp)
    target_include_directories(guest_rudp_poll_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_rudp_poll_tests PRIVATE libSceRudp libc)
    add_test(NAME guest_rudp_poll COMMAND guest_rudp_poll_tests)
    add_test_executable(guest_rudp_poll_drain_tests tests/GuestRudpPollDrain.cpp)
    target_include_directories(guest_rudp_poll_drain_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_rudp_poll_drain_tests PRIVATE libSceRudp libc)
    add_test(NAME guest_rudp_poll_drain COMMAND guest_rudp_poll_drain_tests)
    set_tests_properties(guest_rudp_poll_drain PROPERTIES TIMEOUT 60)

    add_test_executable(guest_memory_pool_stats_tests tests/GuestMemoryPoolStats.cpp)
    target_include_directories(guest_memory_pool_stats_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_memory_pool_stats_tests PRIVATE libSceSsl libSceHttp2 libSceNet libkernel libc)
    add_test(NAME guest_memory_pool_stats COMMAND guest_memory_pool_stats_tests)

    add_test_executable(guest_kernel_sys_ksem_tests tests/GuestKernelSysKsem.cpp)
    target_compile_definitions(guest_kernel_sys_ksem_tests PRIVATE ANYPS5_KSEM_TESTING)
    target_include_directories(guest_kernel_sys_ksem_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_ksem_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_ksem COMMAND guest_kernel_sys_ksem_tests)
    set_tests_properties(guest_kernel_sys_ksem PROPERTIES TIMEOUT 30)

    add_test_executable(guest_system_service_unknown_returns_tests tests/GuestSystemServiceUnknownReturns.cpp)
    target_include_directories(guest_system_service_unknown_returns_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_system_service_unknown_returns_tests PRIVATE libSceSystemService libc)
    add_test(NAME guest_system_service_unknown_returns COMMAND guest_system_service_unknown_returns_tests)
    add_test_executable(guest_system_gesture_tests tests/GuestSystemGesture.cpp)
    target_include_directories(guest_system_gesture_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_system_gesture_tests PRIVATE libSceSystemGesture libc)
    add_test(NAME guest_system_gesture COMMAND guest_system_gesture_tests)

    add_test_executable(guest_share_native_tests tests/GuestShare.cpp)
    target_include_directories(guest_share_native_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(guest_share_native_tests PRIVATE SHARE_NATIVE_BACKEND)
    target_link_libraries(guest_share_native_tests PRIVATE libSceShare.native)
    add_test(NAME guest_share_native COMMAND guest_share_native_tests)

    add_test_executable(guest_signin_ap_dialogs_tests tests/GuestSigninApDialogs.cpp)
    target_include_directories(guest_signin_ap_dialogs_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_signin_ap_dialogs_tests PRIVATE libSceSigninDialog libSceNetCtlApDialog)
    add_test(NAME guest_signin_ap_dialogs COMMAND guest_signin_ap_dialogs_tests)

    if(UNIX AND NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" AND (CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$" OR CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64"))
        add_subdirectory(tests/register_context)
    endif()

    add_test_executable(guest_savedata_progress_tests tests/GuestSaveDataProgress.cpp)
    target_include_directories(guest_savedata_progress_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_savedata_progress_tests PRIVATE libSceSaveData.native)
    add_test(NAME guest_savedata_progress COMMAND guest_savedata_progress_tests)

    add_test_executable(guest_savedata_required_blocks_tests tests/GuestSaveDataRequiredBlocks.cpp)
    target_include_directories(guest_savedata_required_blocks_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_savedata_required_blocks_tests PRIVATE libSceSaveData libc)
    add_test(NAME guest_savedata_required_blocks COMMAND guest_savedata_required_blocks_tests)

    add_test_executable(guest_kernel_sys_mqueue_tests tests/GuestKernelSysMqueue.cpp)
    target_include_directories(guest_kernel_sys_mqueue_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(guest_kernel_sys_mqueue_tests PRIVATE APS5_MQUEUE_TESTING)
    target_link_libraries(guest_kernel_sys_mqueue_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_mqueue COMMAND guest_kernel_sys_mqueue_tests)
    set_tests_properties(guest_kernel_sys_mqueue PROPERTIES TIMEOUT 30)

    add_test_executable(savedata_memory_metadata_tests tests/SaveDataMemoryMetadata.cpp)
    target_include_directories(savedata_memory_metadata_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(savedata_memory_metadata_tests PRIVATE libSceSaveData.native)
    add_test(NAME savedata_memory_metadata COMMAND savedata_memory_metadata_tests)
    add_test_executable(savedata_memory_growth_tests tests/SaveDataMemoryGrowth.cpp)
    target_include_directories(savedata_memory_growth_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(savedata_memory_growth_tests PRIVATE libSceSaveData.native)
    add_test(NAME savedata_memory_growth COMMAND savedata_memory_growth_tests)
    add_test(NAME savedata_memory_growth_read_failure COMMAND savedata_memory_growth_tests read-failure)
    set_tests_properties(savedata_memory_growth_read_failure PROPERTIES SKIP_RETURN_CODE 77)
    add_test_executable(savedata_memory_journal_tests tests/SaveDataMemoryJournal.cpp)
    target_include_directories(savedata_memory_journal_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(savedata_memory_journal_tests PRIVATE libSceSaveData.native)
    add_test(NAME savedata_memory_journal COMMAND savedata_memory_journal_tests)
    add_test_executable(guest_json_reader_equivalence_tests tests/GuestJsonReaderEquivalence.cpp)
    target_include_directories(guest_json_reader_equivalence_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_json_reader_equivalence_tests PRIVATE libSceJson2 libc)
    add_test(NAME guest_json_reader_equivalence COMMAND guest_json_reader_equivalence_tests)
    set_tests_properties(guest_json_reader_equivalence PROPERTIES TIMEOUT 20)

    add_library(host_thread_local_test_library SHARED tests/HostThreadLocalLibrary.cpp)
    set_target_properties(host_thread_local_test_library PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${ANYPS5_TEST_OUTPUT_DIRECTORY}>")
    target_include_directories(host_thread_local_test_library PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test_executable(host_thread_local_tests tests/HostThreadLocal.cpp)
    target_link_libraries(host_thread_local_tests PRIVATE host_thread_local_test_library)
    add_test(NAME host_thread_local COMMAND host_thread_local_tests)
    set_tests_properties(host_thread_local PROPERTIES TIMEOUT 15)
    add_test_executable(host_thread_mxcsr_tests tests/HostThreadMxcsr.cpp)
    target_include_directories(host_thread_mxcsr_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(host_thread_mxcsr_tests PRIVATE libc)
    add_test(NAME host_thread_mxcsr COMMAND host_thread_mxcsr_tests)

    add_test_executable(guest_np_cpp_web_api_catalog_leaderboards_tests tests/GuestNpCppWebApiCatalogLeaderboards.cpp)
    target_include_directories(guest_np_cpp_web_api_catalog_leaderboards_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_cpp_web_api_catalog_leaderboards_tests PRIVATE libSceNpCppWebApi libc)
    add_test(NAME guest_np_cpp_web_api_catalog_leaderboards COMMAND guest_np_cpp_web_api_catalog_leaderboards_tests)

    add_test_executable(guest_np_cpp_web_api_intrusive_ptr_tests tests/GuestNpCppWebApiIntrusivePtr.cpp)
    target_include_directories(guest_np_cpp_web_api_intrusive_ptr_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_cpp_web_api_intrusive_ptr_tests PRIVATE libSceNpCppWebApi libc)
    add_test(NAME guest_np_cpp_web_api_intrusive_ptr COMMAND guest_np_cpp_web_api_intrusive_ptr_tests)

    add_test_executable(guest_np_cpp_web_api_friends_tests tests/GuestNpCppWebApiFriends.cpp)
    target_include_directories(guest_np_cpp_web_api_friends_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_cpp_web_api_friends_tests PRIVATE libSceNpCppWebApi libc)
    add_test(NAME guest_np_cpp_web_api_friends COMMAND guest_np_cpp_web_api_friends_tests)

    add_test_executable(guest_np_cpp_web_api_signed_out_tests tests/GuestNpCppWebApiSignedOut.cpp)
    target_include_directories(guest_np_cpp_web_api_signed_out_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_cpp_web_api_signed_out_tests PRIVATE libSceNpCppWebApi libc)
    add_test(NAME guest_np_cpp_web_api_signed_out COMMAND guest_np_cpp_web_api_signed_out_tests)

    add_test_executable(guest_np_cpp_web_api_offline_tests tests/GuestNpCppWebApiOffline.cpp)
    target_include_directories(guest_np_cpp_web_api_offline_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_cpp_web_api_offline_tests PRIVATE libSceNpCppWebApi libc)
    add_test(NAME guest_np_cpp_web_api_offline COMMAND guest_np_cpp_web_api_offline_tests)

    add_test_executable(guest_np_cpp_web_api_matches_tests tests/GuestNpCppWebApiMatches.cpp)
    target_include_directories(guest_np_cpp_web_api_matches_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_cpp_web_api_matches_tests PRIVATE libSceNpCppWebApi libc)
    add_test(NAME guest_np_cpp_web_api_matches COMMAND guest_np_cpp_web_api_matches_tests)

    add_test_executable(savedata_native_write_replacement_tests tests/SaveDataWriteReplacement.cpp)
    target_include_directories(savedata_native_write_replacement_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(savedata_native_write_replacement_tests PRIVATE libSceSaveData.native)
    add_test(NAME savedata_native_write_replacement COMMAND savedata_native_write_replacement_tests)

    add_test_executable(savedata_replace_file_failure_tests tests/SaveDataFileWriteFailure.cpp)
    target_include_directories(savedata_replace_file_failure_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME savedata_replace_file_failure COMMAND savedata_replace_file_failure_tests)

    add_test_executable(guest_kernel_sys_ktimer_tests tests/GuestKernelSysKtimer.cpp)
    target_include_directories(guest_kernel_sys_ktimer_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_ktimer_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_ktimer COMMAND guest_kernel_sys_ktimer_tests)
    set_tests_properties(guest_kernel_sys_ktimer PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_sys_ktimer_exit_tests tests/GuestKernelSysKtimerExit.cpp)
    target_include_directories(guest_kernel_sys_ktimer_exit_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_ktimer_exit_tests PRIVATE libkernel_sys libkernel libc)
    foreach(mode armed deleted)
        add_test(NAME guest_kernel_sys_ktimer_exit_${mode} COMMAND guest_kernel_sys_ktimer_exit_tests ${mode})
        set_tests_properties(guest_kernel_sys_ktimer_exit_${mode} PROPERTIES TIMEOUT 10)
    endforeach()

    add_test_executable(guest_kernel_timer_gettime_bounds_tests tests/GuestKernelTimerGettimeBounds.cpp)
    target_include_directories(guest_kernel_timer_gettime_bounds_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_timer_gettime_bounds_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_timer_gettime_bounds COMMAND guest_kernel_timer_gettime_bounds_tests)
    set_tests_properties(guest_kernel_timer_gettime_bounds PROPERTIES TIMEOUT 20)

    add_test_executable(guest_crt_tests tests/GuestCrt.cpp)
    target_include_directories(guest_crt_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_crt_tests PRIVATE libSceAmpr libc)
    add_test(NAME guest_crt COMMAND guest_crt_tests)


    add_test_executable(guest_kernel_sys_aio_tests tests/GuestKernelSysAio.cpp)
    target_include_directories(guest_kernel_sys_aio_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_aio_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_aio COMMAND guest_kernel_sys_aio_tests)
    set_tests_properties(guest_kernel_sys_aio PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_sys_cpuset_tests tests/GuestKernelSysCpuset.cpp)
    target_include_directories(guest_kernel_sys_cpuset_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_cpuset_tests PRIVATE libkernel libc)
    add_test(NAME guest_kernel_sys_cpuset COMMAND guest_kernel_sys_cpuset_tests)
    set_tests_properties(guest_kernel_sys_cpuset PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_process_exports_tests NO_RUNTIME_DLL_STAGING tests/GuestKernelProcessExports.cpp)
    target_include_directories(guest_kernel_process_exports_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_process_exports_tests PRIVATE ${CMAKE_DL_LIBS})
    configure_host_test_executable(guest_kernel_process_exports_tests)
    add_custom_target(guest_kernel_process_exports_libraries DEPENDS libkernel ${PATCHED_DIR}/libkernel.prx ${LIBC_PATCHED})
    add_dependencies(guest_kernel_process_exports_tests guest_kernel_process_exports_libraries)
    add_test(NAME guest_kernel_process_exports COMMAND guest_kernel_process_exports_tests ${UNPATCHED_DIR} unpatched)
    add_test(NAME guest_kernel_process_exports_patched COMMAND guest_kernel_process_exports_tests ${PATCHED_DIR} patched)
    set_tests_properties(guest_kernel_process_exports guest_kernel_process_exports_patched PROPERTIES TIMEOUT 20)

    add_test_executable(guest_posix_random_tests tests/GuestPosixRandom.cpp)
    target_include_directories(guest_posix_random_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_posix_random_tests PRIVATE libScePosixForWebKit)
    add_test(NAME guest_posix_random COMMAND guest_posix_random_tests)

    add_subdirectory(tests/floating_prefix)

    add_test_executable(MemoryPoolTest
        tests/MemoryPoolTest.cpp
        prx/libkernel/DirectMemory/MemoryPool.cpp
    )
    target_include_directories(MemoryPoolTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME MemoryPoolTest COMMAND MemoryPoolTest)

    add_test_executable(guest_kernel_sys_swapcontext_tests tests/GuestKernelSysSwapcontext.cpp)
    target_include_directories(guest_kernel_sys_swapcontext_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(guest_kernel_sys_swapcontext_tests PRIVATE -fno-omit-frame-pointer)
    target_link_libraries(guest_kernel_sys_swapcontext_tests PRIVATE libkernel_sys libSceLibcInternal libkernel libc)
    add_test(NAME guest_kernel_sys_swapcontext COMMAND guest_kernel_sys_swapcontext_tests)
    set_tests_properties(guest_kernel_sys_swapcontext PROPERTIES TIMEOUT 20)

    add_test_executable(guest_kernel_sys_development_mode_tests tests/GuestKernelSysDevelopmentMode.cpp)
    target_include_directories(guest_kernel_sys_development_mode_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_kernel_sys_development_mode_tests PRIVATE libkernel_sys libkernel libc)
    add_test(NAME guest_kernel_sys_development_mode COMMAND guest_kernel_sys_development_mode_tests)
    set_tests_properties(guest_kernel_sys_development_mode PROPERTIES TIMEOUT 20)

    add_test_executable(guest_acm_tests tests/GuestAcm.cpp)
    target_include_directories(guest_acm_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_acm_tests PRIVATE libSceAcm libc)
    add_test(NAME guest_acm COMMAND guest_acm_tests)

    add_test_executable(guest_bemp2sys_decoder_release_tests tests/GuestBemp2sysDecoderRelease.cpp)
    target_include_directories(guest_bemp2sys_decoder_release_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_bemp2sys_decoder_release_tests PRIVATE libSceBemp2sys libc)
    add_test(NAME guest_bemp2sys_decoder_release COMMAND guest_bemp2sys_decoder_release_tests)
    add_test_executable(guest_gnm_neo_embedded_tests tests/GuestGnmNeoEmbedded.cpp)
    target_include_directories(guest_gnm_neo_embedded_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_gnm_neo_embedded_tests PRIVATE libSceGnmDriverForNeoMode libc)
    add_test(NAME guest_gnm_neo_embedded COMMAND guest_gnm_neo_embedded_tests)

    add_test_executable(guest_np_game_intent_tests tests/GuestNpGameIntent.cpp)
    target_include_directories(guest_np_game_intent_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_game_intent_tests PRIVATE libSceNpGameIntent libc)
    add_test(NAME guest_np_game_intent COMMAND guest_np_game_intent_tests)

    add_test_executable(guest_sdma_tests tests/GuestSdma.cpp)
    target_include_directories(guest_sdma_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_sdma_tests PRIVATE libSceSdma libc)
    add_test(NAME guest_sdma COMMAND guest_sdma_tests)

    add_test_executable(guest_gnm_neo_shaders_tests tests/GuestGnmNeoShaders.cpp)
    target_include_directories(guest_gnm_neo_shaders_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_gnm_neo_shaders_tests PRIVATE libSceGnmDriverForNeoMode libc)
    add_test(NAME guest_gnm_neo_shaders COMMAND guest_gnm_neo_shaders_tests)

    add_test_executable(guest_agc_driver_unknown_tests tests/GuestAgcDriverUnknown.cpp)
    target_include_directories(guest_agc_driver_unknown_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_agc_driver_unknown_tests PRIVATE libSceAgcDriver libc)
    add_test(NAME guest_agc_driver_unknown COMMAND guest_agc_driver_unknown_tests)

    add_test_executable(guest_gnm_neo_default_state_tests tests/GuestGnmNeoDefaultState.cpp)
    target_include_directories(guest_gnm_neo_default_state_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_gnm_neo_default_state_tests PRIVATE libSceGnmDriverForNeoMode libc)
    add_test(NAME guest_gnm_neo_default_state COMMAND guest_gnm_neo_default_state_tests)
    add_test_executable(guest_division_prx_abi_tests tests/GuestDivisionPrxAbi.cpp nid/src/NidCompute.cpp nid/src/Sha1.cpp)
    target_include_directories(guest_division_prx_abi_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/nid/include)
    configure_host_test_executable(guest_division_prx_abi_tests)
    target_link_libraries(guest_division_prx_abi_tests PRIVATE ${CMAKE_DL_LIBS})
    add_custom_target(guest_division_prx_library DEPENDS ${LIBC_PATCHED})
    add_dependencies(guest_division_prx_abi_tests guest_division_prx_library)
    add_test(NAME guest_division_prx_abi COMMAND guest_division_prx_abi_tests $<TARGET_FILE:libc> ${PATCHED_DIR}/libc.prx)
    set_tests_properties(guest_division_prx_abi PROPERTIES TIMEOUT 20)

endif()

include(prx/libfreetype/NewGlyph.cmake)
include(prx/libSceFreeType/CurveBounds.cmake)
include(prx/libSceFreeType/LibraryObject.cmake)
target_sources(libwebrtc PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/prx/libwebrtc/src/FileWrapper.cpp)

if(BUILD_TESTING)
    add_test_executable(guest_webrtc_file_wrapper_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestWebrtcFileWrapper.cpp)
    target_include_directories(guest_webrtc_file_wrapper_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_webrtc_file_wrapper_tests PRIVATE libwebrtc libc)
    add_test(NAME guest_webrtc_file_wrapper COMMAND guest_webrtc_file_wrapper_tests)
    set_tests_properties(guest_webrtc_file_wrapper PROPERTIES TIMEOUT 20)
    add_test_executable(guest_np_partner_subscription_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestNpPartnerSubscription.cpp)
    target_include_directories(guest_np_partner_subscription_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_np_partner_subscription_tests PRIVATE libSceNpPartnerSubscription libc)
    add_test(NAME guest_np_partner_subscription COMMAND guest_np_partner_subscription_tests)
    set_tests_properties(guest_np_partner_subscription PROPERTIES TIMEOUT 20)

    add_test_executable(guest_front_panel_display_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestFrontPanelDisplay.cpp)
    target_include_directories(guest_front_panel_display_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_front_panel_display_tests PRIVATE libSceFrontPanelDisplay libc)
    add_test(NAME guest_front_panel_display COMMAND guest_front_panel_display_tests)
    set_tests_properties(guest_front_panel_display PROPERTIES TIMEOUT 20)

    add_test_executable(guest_app_checker_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestAppChecker.cpp)
    target_include_directories(guest_app_checker_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_app_checker_tests PRIVATE libSceAppChecker libc)
    add_test(NAME guest_app_checker COMMAND guest_app_checker_tests)
    set_tests_properties(guest_app_checker PROPERTIES TIMEOUT 20)

    add_test_executable(guest_hub_app_util_tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/GuestHubAppUtil.cpp)
    target_include_directories(guest_hub_app_util_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(guest_hub_app_util_tests PRIVATE libSceHubAppUtil libc)
    add_test(NAME guest_hub_app_util COMMAND guest_hub_app_util_tests live)
    set_tests_properties(guest_hub_app_util PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "\\[PPRBUG-22821\\] sceHubAppUtilDeeplinkToLiveDetailView\\(\\) is not available\\.")
    add_test(NAME guest_hub_app_util_ps_subscriptions COMMAND guest_hub_app_util_tests subscriptions)
    set_tests_properties(guest_hub_app_util_ps_subscriptions PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "\\[PPRBUG-22821\\] sceHubAppUtilDeeplinkToPSSubscriptions\\(\\) is not available\\.")
    add_test(NAME guest_hub_app_util_installation_status COMMAND guest_hub_app_util_tests status)
    set_tests_properties(guest_hub_app_util_installation_status PROPERTIES TIMEOUT 20 PASS_REGULAR_EXPRESSION "\\[PPRBUG-22821\\] sceHubAppUtilGetInstallationStatus\\(\\) is not available\\.")
endif()

include(prx/libSceBeisobmf/Tests.cmake)
