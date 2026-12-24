#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GENERAL_EXPORTMACROS_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GENERAL_EXPORTMACROS_HPP

    #define APS5_EXPORT(exportName, funcName) \
    __asm__(".globl \"_" exportName "_nid_no_patch_cut\"\n\t" \
    ".set \"_" exportName "_nid_no_patch_cut\", _" #funcName)

#endif
