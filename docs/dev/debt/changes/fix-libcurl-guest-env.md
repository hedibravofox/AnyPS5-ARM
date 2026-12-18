# libcurl

## change [Environment]

- [Environment](../../../core/libs/prx/libcurl/Export.cpp) - console environment behavior and allocation sequence remain unverified. The exported accessor copies the guest libc value through the active strdup callback, as pinned [curl 7.81.0 getenv.c](https://github.com/curl/curl/blob/801bd5138ce31aa0d906fa4e2eabfc599d74e793/lib/getenv.c) uses strdup on POSIX.
