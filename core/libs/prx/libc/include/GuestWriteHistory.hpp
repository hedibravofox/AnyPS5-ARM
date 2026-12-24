#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GUESTWRITEHISTORY_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GUESTWRITEHISTORY_HPP

#include <cstddef>
#include <cstdint>

namespace GuestWriteHistory {

enum class Kind : std::uint32_t { Library, DriverStore, GpuWrite, GpuPossibleWrite, GpuRecorded, GpuLabel };

inline constexpr std::int64_t UnknownValue = -1;

extern "C" {

bool GuestWriteHistoryEnabled_nid_no_patch();
void GuestWriteHistoryAdd_nid_no_patch(std::uintptr_t begin, std::size_t bytes, Kind kind, std::int64_t word);
void GuestWriteHistoryDescribe_nid_no_patch(std::uintptr_t begin, std::size_t bytes);

}

inline void Note(std::uintptr_t begin, std::size_t bytes, Kind kind, std::int64_t word = UnknownValue) {
    static const bool enabled = GuestWriteHistoryEnabled_nid_no_patch();
    if (enabled) GuestWriteHistoryAdd_nid_no_patch(begin, bytes, kind, word);
}

}

#endif
