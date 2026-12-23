#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALDEVICE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALDEVICE_HPP

#include <stdexcept>
#include <string>

namespace AgcDriver::Metal {

class MetalUnsupported final : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

}

#endif
