#ifndef CORE_LIBS_TESTS_TEMPORARYFILE_HPP
#define CORE_LIBS_TESTS_TEMPORARYFILE_HPP

#include <cstdio>


namespace TemporaryFile {

inline std::FILE* Open() {
    return std::tmpfile();
}

}

#endif
