#include "prx/libc/include/exceptions/Runtime.hpp"
#include <cstdlib>

int main(int argc, char** argv) {
    if (argc != 5 && argc != 6) return 2;
    static char errorBuffer[4096];
    if (argc == 6 && std::setvbuf(stderr, errorBuffer, _IOFBF, sizeof(errorBuffer)) != 0) return 4;
    LibcRuntimeAssertion(argv[1], static_cast<int>(std::strtol(argv[2], nullptr, 10)), argv[3], argv[4]);
}
