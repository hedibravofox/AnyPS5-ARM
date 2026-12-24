#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MSLREFERENCE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_MSLREFERENCE_HPP

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AgcDriver::Metal {

struct ReferenceRecords {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::size_t record = 0;
};

struct ReferenceTarget {
    std::size_t offset = 0;
    std::size_t bytes = 0;
};

enum class ReferenceKind { Dispatch, Draw };
enum class ReferenceOrder { Fixed, Reordered, Varying };

struct ReferenceRun {
    ReferenceKind kind = ReferenceKind::Dispatch;
    std::uint64_t number = 0;
    std::uint64_t program = 0;
    std::vector<std::uint64_t> modules;
    std::vector<ReferenceTarget> targets;
    std::span<const std::byte> before;
    std::span<const std::byte> metal;
};

using ReferenceWords = std::map<std::uint64_t, std::set<std::uint32_t>>;

struct ReferenceValues {
    std::uint64_t steady = 0;
    ReferenceWords words;
};

struct ReferenceResult {
    std::uint64_t bytes = 0;
    std::uint64_t spirv = 0;
    std::uint64_t metal = 0;
    std::uint64_t kept = 0;
    std::vector<ReferenceRecords> records;
    std::optional<ReferenceValues> values;
};

struct ReferenceLine {
    ReferenceKind kind = ReferenceKind::Dispatch;
    std::uint64_t number = 0;
    ReferenceOrder order = ReferenceOrder::Fixed;
    std::string skipped;
    std::uint64_t before = 0;
    std::vector<std::uint64_t> modules;
    std::optional<std::uint64_t> kept;
    std::vector<ReferenceResult> results;
};

struct ReferenceComparison {
    bool sameTargets = true;
    bool sameBefore = true;
    bool equal = true;
    bool usedValues = false;
    bool unsettled = false;
    std::string detail;
};

struct ReferenceCopy {
    std::uint64_t source = 0;
    std::uint64_t destination = 0;
    std::uint64_t bytes = 0;
};

struct ReferenceRestore {
    std::vector<std::byte> bytes;
    std::vector<ReferenceCopy> copies;
};

[[nodiscard]] std::string ReferenceHeader(const std::string& gpu);
[[nodiscard]] std::uint64_t ReferenceSteadyHash(std::span<const std::byte> bytes, const ReferenceWords& words);
[[nodiscard]] std::uint64_t ReferenceHash(std::span<const std::byte> bytes, std::span<const ReferenceRecords> records = {});
[[nodiscard]] std::optional<std::uint64_t> OutsideReference(const ReferenceValues& values, std::span<const std::byte> bytes);
[[nodiscard]] ReferenceComparison CompareReference(const ReferenceLine& line, const ReferenceRun& run);

class ReferenceChecker {
public:
    ReferenceChecker(const std::string& path, const std::string& gpu);
    [[nodiscard]] std::shared_ptr<const ReferenceLine> Next(ReferenceKind kind);
    void Skip(ReferenceKind kind, std::string_view reason);
    [[nodiscard]] ReferenceRestore Restore(const ReferenceLine& line, std::span<const ReferenceTarget> targets);
    void Check(const ReferenceLine& line, const ReferenceRun& run);
    [[nodiscard]] std::string Summary();

private:
    [[nodiscard]] std::shared_ptr<const ReferenceLine> take(ReferenceKind kind);

    std::mutex mutex;
    std::string path;
    std::ifstream kept;
    std::map<std::pair<ReferenceKind, std::uint64_t>, std::shared_ptr<const ReferenceLine>> lines;
    std::map<ReferenceKind, std::uint64_t> numbers;
    std::string firstDifference;
    std::uint64_t printed = 0;
    std::uint64_t equal = 0;
    std::uint64_t allowed = 0;
    std::uint64_t different = 0;
    std::uint64_t after = 0;
    std::uint64_t otherMemory = 0;
    std::uint64_t unsettled = 0;
    std::uint64_t uncompared = 0;
    std::uint64_t lost = 0;
    std::uint64_t unrecorded = 0;
};

[[nodiscard]] bool ReferenceCheckRequested();
void InstallReferenceChecker(const std::string& gpu);
[[nodiscard]] ReferenceChecker* InstalledReferenceChecker() noexcept;
void SkipReference(ReferenceKind kind, std::string_view reason);

}

#endif
