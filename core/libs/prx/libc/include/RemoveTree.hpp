#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_REMOVETREE_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_REMOVETREE_HPP

#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>

namespace File {

template<typename TVisitor>
inline void ForEachDirectoryEntry(const std::filesystem::path& directory, std::error_code& error, TVisitor visit) {
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
        visit(it->path());
        if (error) return;
    }
}

}

inline void RemoveTree(const std::filesystem::path& target, std::error_code& error) {
    error.clear();
    std::error_code removal;
    std::filesystem::remove_all(target, removal);
    if (removal) error = removal;
}

inline void RemoveTree(const std::filesystem::path& target) {
    std::error_code error;
    RemoveTree(target, error);
    if (error) throw std::filesystem::filesystem_error("RemoveTree", target, error);
}

#endif
