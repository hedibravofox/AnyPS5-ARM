#if defined(__APPLE__) && defined(__aarch64__)
asm(".zerofill __APS5WIN,__window,_aps5_guest_window,0x8c00000000,14\n"
    ".no_dead_strip _aps5_guest_window\n");
#endif
