#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_HOSTEXECUTABLE_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_HOSTEXECUTABLE_HPP

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace HostExecutable {

template <typename Fail>
std::string ConvertedName(std::string_view guest, Fail fail) {
    constexpr std::string_view root = "/app0/";
    if (!guest.starts_with(root)) fail("executables outside /app0 (" + std::string(guest) + ")");
    std::string_view relative = guest.substr(root.size());
    std::string name;
    while (true) {
        const std::size_t separator = relative.find('/');
        const std::string_view component = relative.substr(0, separator);
        if (component.empty() || component == "." || component == "..") fail("a path with an empty, . or .. component (" + std::string(guest) + ")");
        name += (name.empty() ? "" : ".") + std::string(component);
        if (separator == std::string_view::npos) return name;
        relative.remove_prefix(separator + 1);
    }
}

inline std::filesystem::path Own(const char* function) {
#if defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> executable(size);
    std::error_code error;
    std::filesystem::path own;
    if (_NSGetExecutablePath(executable.data(), &size) == 0) own = std::filesystem::canonical(executable.data(), error);
    if (own.empty()) throw std::runtime_error(std::string(function) + ": cannot locate the executable");
    return own;
#else
    std::error_code error;
    auto own = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error) throw std::system_error(error, std::string(function) + ": cannot read /proc/self/exe");
    return own;
#endif
}


}

#endif
