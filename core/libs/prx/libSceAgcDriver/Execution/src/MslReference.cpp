#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <sys/sysctl.h>

namespace AgcDriver::Metal {

namespace {

constexpr std::uint64_t Multiplier = 0x9e3779b97f4a7c15ull;
constexpr std::size_t StripeLanes = 8u;
constexpr std::size_t StripeBytes = StripeLanes * sizeof(std::uint64_t);
constexpr std::uint64_t PrintedDifferences = 20u;

std::uint64_t Finish(std::uint64_t hash) {
    hash ^= hash >> 33u;
    hash *= 0xff51afd7ed558ccdull;
    hash ^= hash >> 33u;
    hash *= 0xc4ceb9fe1a85ec53ull;
    return hash ^ (hash >> 33u);
}

std::uint64_t Mix(std::uint64_t hash, std::uint64_t chunk) {
    chunk *= 0xff51afd7ed558ccdull;
    chunk ^= chunk >> 32u;
    hash = (hash ^ chunk) * Multiplier;
    return (hash << 27u) | (hash >> 37u);
}

std::uint64_t HashBytes(std::uint64_t hash, std::span<const std::byte> bytes) {
    hash = Mix(hash, bytes.size());
    std::size_t at = 0;
    if (bytes.size() >= StripeBytes) {
        std::array<std::uint64_t, StripeLanes> lanes;
        for (std::size_t lane = 0; lane < StripeLanes; ++lane) lanes[lane] = Finish(hash + lane);
        for (; at + StripeBytes <= bytes.size(); at += StripeBytes) {
            std::array<std::uint64_t, StripeLanes> chunks;
            std::memcpy(chunks.data(), bytes.data() + at, StripeBytes);
            for (std::size_t lane = 0; lane < StripeLanes; ++lane) lanes[lane] = Mix(lanes[lane], chunks[lane]);
        }
        for (const auto lane : lanes) hash = Mix(hash, lane);
    }
    for (; at + sizeof(std::uint64_t) <= bytes.size(); at += sizeof(std::uint64_t)) {
        std::uint64_t chunk;
        std::memcpy(&chunk, bytes.data() + at, sizeof(chunk));
        hash = Mix(hash, chunk);
    }
    if (at < bytes.size()) {
        std::uint64_t chunk = 0;
        std::memcpy(&chunk, bytes.data() + at, bytes.size() - at);
        hash = Mix(hash, chunk);
    }
    return hash;
}

std::string Hex(std::uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof(text), "%016" PRIx64, value);
    return text;
}

std::string SystemBuild() {
    char build[64] = {};
    std::size_t size = sizeof(build);
    if (sysctlbyname("kern.osversion", build, &size, nullptr, 0) != 0) return "unknown";
    return build;
}

const char* Name(ReferenceKind kind) {
    return kind == ReferenceKind::Dispatch ? "dispatch" : "draw";
}

const char* Name(ReferenceOrder order) {
    return order == ReferenceOrder::Fixed ? "fixed" : order == ReferenceOrder::Reordered ? "reordered" : "varying";
}

std::span<const std::byte> Part(std::span<const std::byte> bytes, const ReferenceTarget& target) {
    return bytes.subspan(target.offset, target.bytes);
}

std::uint32_t Word(std::span<const std::byte> bytes, std::uint64_t at) {
    std::uint32_t word = 0;
    std::memcpy(&word, bytes.data() + at, std::min<std::size_t>(sizeof(word), bytes.size() - static_cast<std::size_t>(at)));
    return word;
}

std::uint64_t BeforeHash(const ReferenceRun& run) {
    std::uint64_t before = Multiplier;
    for (const auto& target : run.targets) before = Mix(before, ReferenceHash(Part(run.before, target)));
    return Finish(before);
}

[[noreturn]] void Malformed(const std::string& path, const std::string& line) {
    throw std::runtime_error("reference record: " + path + " has a line this build cannot read: " + line.substr(0, 200u));
}

std::vector<std::string> Split(const std::string& text, char separator) {
    std::vector<std::string> parts;
    for (std::size_t at = 0; at <= text.size();) {
        const auto end = std::min(text.find(separator, at), text.size());
        parts.push_back(text.substr(at, end - at));
        at = end + 1u;
    }
    return parts;
}

std::uint64_t Number(const std::string& text, int base = 10) {
    std::size_t used = 0;
    const auto value = std::stoull(text, &used, base);
    if (used != text.size()) throw std::invalid_argument(text);
    return value;
}

std::optional<ReferenceKind> Kind(const std::string& text) {
    if (text == Name(ReferenceKind::Dispatch)) return ReferenceKind::Dispatch;
    if (text == Name(ReferenceKind::Draw)) return ReferenceKind::Draw;
    return std::nullopt;
}

ReferenceResult ParseResult(const std::string& text) {
    const auto parts = Split(text, ':');
    if (parts.size() != 3u && parts.size() != 4u) throw std::invalid_argument(text);
    ReferenceResult result{Number(parts[0]), Number(parts[1], 16), Number(parts[2], 16), 0u, {}, std::nullopt};
    if (parts.size() == 4u) {
        for (const auto& range : Split(parts[3], ',')) {
            const auto numbers = Split(range, '-');
            if (numbers.size() != 3u) throw std::invalid_argument(text);
            result.records.push_back({static_cast<std::size_t>(Number(numbers[0])), static_cast<std::size_t>(Number(numbers[1])), static_cast<std::size_t>(Number(numbers[2]))});
        }
    }
    return result;
}

ReferenceLine ParseLine(const std::vector<std::string>& words) {
    ReferenceLine line;
    line.kind = *Kind(words.at(0));
    line.number = Number(words.at(1));
    if (words.at(2) == "skipped") {
        for (std::size_t index = 3u; index < words.size(); ++index) line.skipped += (index == 3u ? "" : " ") + words[index];
        if (line.skipped.empty()) line.skipped = "no reason";
        return line;
    }
    bool named = false;
    for (const auto order : {ReferenceOrder::Fixed, ReferenceOrder::Reordered, ReferenceOrder::Varying}) {
        if (words[2] != Name(order)) continue;
        line.order = order;
        named = true;
    }
    if (!named || words.at(3) != "program" || words.at(5) != "modules" || words.at(7) != "before" || words.at(9) != "kept" || words.at(11) != "results") throw std::invalid_argument(words[2]);
    if (words[6] != "-") {
        for (const auto& module : Split(words[6], ',')) line.modules.push_back(Number(module, 16));
    }
    line.before = Number(words[8], 16);
    for (std::size_t index = 12u; index < words.size(); ++index) line.results.push_back(ParseResult(words[index]));
    if (words[10] != "-") {
        const auto sizes = Split(words[10], '+');
        if (sizes.size() != line.results.size() + 1u) throw std::invalid_argument(words[10]);
        line.kept = Number(sizes[0]);
        for (std::size_t index = 0; index < line.results.size(); ++index) line.results[index].kept = Number(sizes[index + 1u]);
    }
    return line;
}

void ParseValues(const std::vector<std::string>& words, ReferenceLine& line) {
    if (words.size() < 9u || Kind(words[1]) != line.kind || Number(words[2]) != line.number || words[3] != "target" || words[5] != "steady" || words[7] != "words") throw std::invalid_argument(words[0]);
    ReferenceValues values{Number(words[6], 16), {}};
    auto& result = line.results.at(static_cast<std::size_t>(Number(words[4])));
    for (std::size_t index = 8u; index < words.size(); ++index) {
        const auto parts = Split(words[index], '=');
        if (parts.size() != 2u) throw std::invalid_argument(words[index]);
        const auto at = Number(parts[0]);
        if (at % sizeof(std::uint32_t) != 0u || at >= result.bytes) throw std::invalid_argument(words[index]);
        for (const auto& value : Split(parts[1], ',')) values.words[at].insert(static_cast<std::uint32_t>(Number(value, 16)));
    }
    result.values = std::move(values);
}

ReferenceChecker* checker = nullptr;

}

std::uint64_t ReferenceHash(std::span<const std::byte> bytes, std::span<const ReferenceRecords> records) {
    std::uint64_t hash = Mix(Multiplier, bytes.size());
    std::size_t at = 0;
    for (const auto& range : records) {
        if (range.record == 0u || range.begin < at || range.end < range.begin || range.end > bytes.size() || (range.end - range.begin) % range.record != 0u) throw std::runtime_error("reference record: a range of appended records does not fit its buffer");
        hash = HashBytes(hash, bytes.subspan(at, range.begin - at));
        std::uint64_t sum = 0;
        for (auto record = range.begin; record < range.end; record += range.record) sum += Finish(HashBytes(Multiplier, bytes.subspan(record, range.record)));
        hash = Mix(hash, sum);
        at = range.end;
    }
    return Finish(HashBytes(hash, bytes.subspan(at)));
}

std::uint64_t ReferenceSteadyHash(std::span<const std::byte> bytes, const ReferenceWords& words) {
    std::vector<std::byte> steady(bytes.begin(), bytes.end());
    for (const auto& [at, values] : words) std::fill_n(steady.begin() + static_cast<std::ptrdiff_t>(at), std::min<std::size_t>(sizeof(std::uint32_t), steady.size() - static_cast<std::size_t>(at)), std::byte{0});
    return ReferenceHash(steady);
}

std::string ReferenceHeader(const std::string& gpu) {
    return "anyps5-reference 2\nmacos " + SystemBuild() + "\ngpu " + gpu + '\n';
}

std::optional<std::uint64_t> OutsideReference(const ReferenceValues& values, std::span<const std::byte> bytes) {
    for (const auto& [at, seen] : values.words) {
        if (at >= bytes.size() || !seen.contains(Word(bytes, at))) return at;
    }
    if (ReferenceSteadyHash(bytes, values.words) != values.steady) return bytes.size();
    return std::nullopt;
}

ReferenceComparison CompareReference(const ReferenceLine& line, const ReferenceRun& run) {
    ReferenceComparison comparison;
    comparison.sameTargets = line.results.size() == run.targets.size() && std::ranges::equal(line.results, run.targets, [](const ReferenceResult& result, const ReferenceTarget& target) { return result.bytes == target.bytes; });
    if (!comparison.sameTargets) {
        comparison.equal = false;
        comparison.detail = "it writes other targets than in the record: before " + Hex(BeforeHash(run)) + " results";
        for (const auto& target : run.targets) comparison.detail += ' ' + std::to_string(target.bytes) + ':' + Hex(ReferenceHash(Part(run.metal, target)));
        return comparison;
    }
    comparison.sameBefore = BeforeHash(run) == line.before;
    for (std::size_t index = 0; index < line.results.size(); ++index) {
        const auto& result = line.results[index];
        const auto metal = Part(run.metal, run.targets[index]);
        const auto hash = ReferenceHash(metal, result.records);
        if (hash == result.spirv) continue;
        std::string found = Hex(hash) + ", the record has " + Hex(result.spirv);
        if (result.values) {
            const auto outside = OutsideReference(*result.values, metal);
            if (!outside) {
                comparison.usedValues = true;
                continue;
            }
            char word[96] = "a byte that never changed between the SPIR-V runs";
            if (*outside < metal.size()) std::snprintf(word, sizeof(word), "byte %" PRIu64 " holds 0x%08x, which no SPIR-V run gave", *outside, Word(metal, *outside));
            found = word;
        } else if (line.order == ReferenceOrder::Varying) {
            comparison.unsettled = true;
            continue;
        }
        if (comparison.equal) comparison.detail = "target " + std::to_string(index) + " differs: " + found;
        comparison.equal = false;
    }
    if (!comparison.equal) comparison.unsettled = false;
    return comparison;
}

ReferenceChecker::ReferenceChecker(const std::string& path, const std::string& gpu) : path(path) {
    std::ifstream file(path);
    kept.open(path + ".kept", std::ios::binary);
    if (!file || !kept) throw std::runtime_error("reference check: cannot read " + path + " and " + path + ".kept");
    std::string line;
    std::istringstream header(ReferenceHeader(gpu));
    for (std::string expected; std::getline(header, expected);) {
        if (!std::getline(file, line) || line != expected) throw std::runtime_error("reference check: " + path + " says \"" + line + "\", this run needs \"" + expected + '"');
    }
    std::shared_ptr<ReferenceLine> last;
    while (std::getline(file, line)) {
        const auto words = Split(line, ' ');
        if (words[0] == "program" || words[0] == "driver") {
            std::fprintf(stderr, "[msl-reference] recorded with %s\n", line.c_str());
            continue;
        }
        try {
            if (words[0] == "values" && last != nullptr) {
                ParseValues(words, *last);
                continue;
            }
            if (!Kind(words[0])) Malformed(path, line);
            last = std::make_shared<ReferenceLine>(ParseLine(words));
        } catch (const std::logic_error&) {
            Malformed(path, line);
        }
        if (!lines.emplace(std::pair{last->kind, last->number}, last).second) Malformed(path, line);
    }
}

std::shared_ptr<const ReferenceLine> ReferenceChecker::take(ReferenceKind kind) {
    const auto found = lines.find({kind, numbers[kind]++});
    if (found == lines.end()) {
        ++unrecorded;
        return nullptr;
    }
    auto line = std::move(found->second);
    lines.erase(found);
    return line;
}

std::shared_ptr<const ReferenceLine> ReferenceChecker::Next(ReferenceKind kind) {
    std::lock_guard lock(mutex);
    auto line = take(kind);
    if (line == nullptr || line->skipped.empty()) return line;
    ++uncompared;
    return nullptr;
}

void ReferenceChecker::Skip(ReferenceKind kind, std::string_view reason) {
    std::lock_guard lock(mutex);
    const auto line = take(kind);
    if (line == nullptr) return;
    if (!line->skipped.empty()) {
        ++uncompared;
        return;
    }
    ++lost;
    if (printed++ < PrintedDifferences) std::fprintf(stderr, "[msl-reference] %s %" PRIu64 " is in the record but is not compared: %.*s\n", Name(kind), line->number, static_cast<int>(reason.size()), reason.data());
}

ReferenceRestore ReferenceChecker::Restore(const ReferenceLine& line, std::span<const ReferenceTarget> targets) {
    ReferenceRestore restore;
    if (!line.kept || !std::ranges::equal(line.results, targets, [](const ReferenceResult& result, const ReferenceTarget& target) { return result.bytes == target.bytes; })) return restore;
    std::uint64_t total = 0;
    for (const auto& result : line.results) total += result.kept;
    restore.bytes.resize(static_cast<std::size_t>(total));
    std::lock_guard lock(mutex);
    kept.clear();
    kept.seekg(static_cast<std::streamoff>(*line.kept));
    kept.read(reinterpret_cast<char*>(restore.bytes.data()), static_cast<std::streamsize>(total));
    if (!kept) throw std::runtime_error("reference check: " + path + ".kept ends before the result of " + Name(line.kind) + ' ' + std::to_string(line.number));
    std::uint64_t at = 0;
    for (std::size_t index = 0; index < targets.size(); ++index) {
        const auto end = at + line.results[index].kept;
        while (at < end) {
            std::array<std::uint64_t, 2> range;
            if (end - at < sizeof(range)) throw std::runtime_error("reference record: a kept result is cut off");
            std::memcpy(range.data(), restore.bytes.data() + at, sizeof(range));
            at += sizeof(range);
            if (range[1] == 0u || range[1] > end - at || range[0] > targets[index].bytes || range[1] > targets[index].bytes - range[0]) throw std::runtime_error("reference record: a kept result does not fit its target");
            restore.copies.push_back({at, targets[index].offset + range[0], range[1]});
            at += range[1];
        }
    }
    return restore;
}

void ReferenceChecker::Check(const ReferenceLine& line, const ReferenceRun& run) {
    const auto comparison = CompareReference(line, run);
    const auto name = std::string(Name(line.kind)) + ' ' + std::to_string(line.number);
    std::string modules;
    for (const auto module : run.modules) modules += (modules.empty() ? "" : ",") + Hex(module);
    if (run.modules != line.modules) modules += " (another text than in the record)";
    std::lock_guard lock(mutex);
    const auto print = [&](const std::string& text) {
        if (printed++ < PrintedDifferences) std::fprintf(stderr, "[msl-reference] %s, modules %s: %s\n", name.c_str(), modules.c_str(), text.c_str());
    };
    if (comparison.equal && !comparison.unsettled) {
        ++(comparison.usedValues ? allowed : equal);
        return;
    }
    if (comparison.unsettled) {
        ++unsettled;
        print("its SPIR-V runs differ and the record does not list its values: not checked");
        return;
    }
    if (!firstDifference.empty()) {
        ++after;
        print("after a difference: " + comparison.detail);
        return;
    }
    if (!comparison.sameBefore) {
        ++otherMemory;
        print("it starts from other memory than in the record: " + comparison.detail);
        return;
    }
    ++different;
    firstDifference = name;
    print("DIFFERENT: " + comparison.detail);
}

std::string ReferenceChecker::Summary() {
    std::lock_guard lock(mutex);
    std::uint64_t left = 0;
    for (const auto& [key, line] : lines) left += line->skipped.empty() ? 1u : 0u;
    const bool incomplete = otherMemory + unsettled + lost + unrecorded + left != 0u;
    return "[msl-reference] check: " + std::to_string(equal) + " equal, " + std::to_string(allowed) + " with values several SPIR-V runs gave, " + std::to_string(different) + " different, " + std::to_string(after) + " after a difference, " + std::to_string(otherMemory) + " from other memory, " + std::to_string(unsettled) + " without a list of their values, " + std::to_string(lost) + " no longer compared, " + std::to_string(unrecorded) + " not in the record, " + std::to_string(left) + " of the record not reached, " + std::to_string(uncompared) + " not compared when recorded; result: " + (!firstDifference.empty() ? "fault, first at " + firstDifference : incomplete ? "incomplete" : "clean");
}

namespace {

bool Named(const char* variable) {
    const char* path = std::getenv(variable);
    return path != nullptr && *path != '\0';
}

}

bool ReferenceCheckRequested() {
    static const bool requested = Named("APS5_CHECK_REFERENCE");
    return requested;
}

void InstallReferenceChecker(const std::string& gpu) {
    static const bool created = [&] {
        checker = new ReferenceChecker(std::getenv("APS5_CHECK_REFERENCE"), gpu);
        std::atexit([] { std::fprintf(stderr, "%s\n", checker->Summary().c_str()); });
        return true;
    }();
    static_cast<void>(created);
}

ReferenceChecker* InstalledReferenceChecker() noexcept {
    return checker;
}

void SkipReference(ReferenceKind kind, std::string_view reason) {
    if (checker != nullptr) checker->Skip(kind, reason);
}

}
