if(NOT DEFINED COMPILER OR NOT DEFINED UPSTREAM OR NOT DEFINED LANGUAGE OR NOT DEFINED FILTER OR NOT DEFINED OUTPUT)
    message(FATAL_ERROR "fsr_msl.cmake requires COMPILER, UPSTREAM, LANGUAGE, FILTER, and OUTPUT")
endif()

file(WRITE "${OUTPUT}.h" "#define A_GPU 1\n#define A_HLSL 1\n#define ${FILTER} 1\n#include \"ffx_a.h\"\n#include \"ffx_fsr1.h\"\n")
execute_process(
        COMMAND "${COMPILER}" -E -P -undef -x c++ "-I${UPSTREAM}" "${OUTPUT}.h"
        OUTPUT_VARIABLE filter
        COMMAND_ERROR_IS_FATAL ANY
)
string(REGEX REPLACE "(^|[(, \n])(in)?out +(float|uint)([234]?) +([A-Za-z0-9_]+)" "\\1thread \\3\\4& \\5" filter "${filter}")
string(REGEX REPLACE "([(,] *)in +(float|uint)" "\\1\\2" filter "${filter}")
string(REGEX REPLACE "[^\n]*AZolZeroPassF[234]\\([^\n]*\n" "" filter "${filter}")
if("${filter}" MATCHES "[(, \n](in|out|inout) +(float|uint|int|bool)")
    message(FATAL_ERROR "a parameter of ${FILTER} was not rewritten for Metal: ${CMAKE_MATCH_0}")
endif()

set(notices "")
foreach(header IN ITEMS ffx_a.h ffx_fsr1.h)
    file(READ "${UPSTREAM}/${header}" text)
    string(FIND "${text}" "// ABOUT" end)
    if(end EQUAL -1)
        message(FATAL_ERROR "the licence notice of ${header} was not found")
    endif()
    string(SUBSTRING "${text}" 0 ${end} notice)
    if(NOT "${notice}" MATCHES "Permission is hereby granted")
        message(FATAL_ERROR "the licence notice of ${header} was not found")
    endif()
    string(APPEND notices "${notice}\n")
endforeach()
file(READ "${LANGUAGE}" language)
file(WRITE "${OUTPUT}" "${notices}${language}\nstruct FsrFilter {\n    constant texture2d<float>& source;\n    constant sampler& nearest;\n    int2 size;\n${filter}};\n")
