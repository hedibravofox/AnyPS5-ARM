#include "prx/libSceAgcDriver/Execution/include/MslReference.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <iterator>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <sstream>
#include <stdexcept>
#include <sys/sysctl.h>

namespace AgcDriver::Metal {

namespace {

constexpr std::uint64_t Multiplier = 0x9e3779b97f4a7c15ull;
constexpr std::size_t StripeLanes = 8u;
constexpr std::size_t StripeBytes = StripeLanes * sizeof(std::uint64_t);
constexpr std::size_t ChangeBlockBytes = 64u;
constexpr std::size_t SettledWords = 4096u;
constexpr std::size_t SettledValues = 4u;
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

std::string ImageIdentity(const void* image) {
    const auto* header = static_cast<const mach_header_64*>(image);
    if (header == nullptr) return "unknown";
    const auto* command = reinterpret_cast<const load_command*>(header + 1);
    for (std::uint32_t index = 0; index < header->ncmds; ++index) {
        if (command->cmd == LC_UUID) {
            std::string text;
            for (const auto value : reinterpret_cast<const uuid_command*>(command)->uuid) {
                char byte[3];
                std::snprintf(byte, sizeof(byte), "%02x", value);
                text += byte;
            }
            return text;
        }
        command = reinterpret_cast<const load_command*>(reinterpret_cast<const std::byte*>(command) + command->cmdsize);
    }
    return "unknown";
}

std::string SystemBuild() {
    char build[64] = {};
    std::size_t size = sizeof(build);
    if (sysctlbyname("kern.osversion", build, &size, nullptr, 0) != 0) return "unknown";
    return build;
}

std::string DriverIdentity() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&SystemBuild), &info) == 0) return "unknown";
    return ImageIdentity(info.dli_fbase);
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

bool Same(std::span<const std::byte> left, std::span<const std::byte> right) {
    return left.size() == right.size() && (left.empty() || std::memcmp(left.data(), right.data(), left.size()) == 0);
}

std::uint32_t Word(std::span<const std::byte> bytes, std::uint64_t at) {
    std::uint32_t word = 0;
    std::memcpy(&word, bytes.data() + at, std::min<std::size_t>(sizeof(word), bytes.size() - static_cast<std::size_t>(at)));
    return word;
}

std::uint64_t SteadyHash(std::span<const std::byte> bytes, const ReferenceWords& words) {
    std::vector<std::byte> steady(bytes.begin(), bytes.end());
    for (const auto& [at, values] : words) std::fill_n(steady.begin() + static_cast<std::ptrdiff_t>(at), std::min<std::size_t>(sizeof(std::uint32_t), steady.size() - static_cast<std::size_t>(at)), std::byte{0});
    return ReferenceHash(steady);
}

std::uint64_t BeforeHash(const ReferenceRun& run) {
    std::uint64_t before = Multiplier;
    for (const auto& target : run.targets) before = Mix(before, ReferenceHash(Part(run.before, target)));
    return Finish(before);
}

std::vector<std::span<const std::byte>> Repeated(const ReferenceRun& run, const ReferenceTarget& target) {
    std::vector<std::span<const std::byte>> repeated;
    for (const auto bytes : run.again) repeated.push_back(Part(bytes, target));
    return repeated;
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

ReferenceRecorder* installed = nullptr;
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

ReferenceOrder ClassifyReference(const ReferenceRun& run) {
    auto order = ReferenceOrder::Fixed;
    for (const auto& target : run.targets) {
        const auto spirv = Part(run.spirv, target);
        const auto metal = Part(run.metal, target);
        const bool repeated = std::ranges::all_of(run.again, [&](std::span<const std::byte> again) { return Same(spirv, Part(again, target)); });
        if (repeated && Same(spirv, metal)) continue;
        const auto expected = ReferenceHash(spirv, target.records);
        if (!repeated && std::ranges::any_of(run.again, [&](std::span<const std::byte> again) { return ReferenceHash(Part(again, target), target.records) != expected; })) return ReferenceOrder::Varying;
        if (!repeated || ReferenceHash(metal, target.records) == expected) order = ReferenceOrder::Reordered;
    }
    return order;
}

std::optional<ReferenceValues> SettleReference(std::span<const std::byte> spirv, std::span<const std::span<const std::byte>> again) {
    ReferenceValues values;
    for (const auto other : again) {
        if (other.size() != spirv.size()) throw std::runtime_error("reference record: two SPIR-V runs have results of different sizes");
        for (std::size_t block = 0; block < spirv.size(); block += ChangeBlockBytes) {
            const auto end = std::min(block + ChangeBlockBytes, spirv.size());
            if (Same(spirv.subspan(block, end - block), other.subspan(block, end - block))) continue;
            for (auto at = block; at < end; at += sizeof(std::uint32_t)) {
                if (Word(spirv, at) != Word(other, at)) values.words[at].insert(Word(spirv, at));
            }
            if (values.words.size() > SettledWords) return std::nullopt;
        }
    }
    for (auto& [at, seen] : values.words) {
        for (const auto other : again) seen.insert(Word(other, at));
        if (seen.size() > SettledValues) return std::nullopt;
    }
    values.steady = SteadyHash(spirv, values.words);
    return values;
}

std::optional<std::uint64_t> OutsideReference(const ReferenceValues& values, std::span<const std::byte> bytes) {
    for (const auto& [at, seen] : values.words) {
        if (at >= bytes.size() || !seen.contains(Word(bytes, at))) return at;
    }
    if (SteadyHash(bytes, values.words) != values.steady) return bytes.size();
    return std::nullopt;
}

ReferenceComparison CompareReference(const ReferenceLine& line, const ReferenceRun& run) {
    ReferenceComparison comparison;
    comparison.sameTargets = line.results.size() == run.targets.size() && std::ranges::equal(line.results, run.targets, [](const ReferenceResult& result, const ReferenceTarget& target) { return result.bytes == target.bytes; });
    if (!comparison.sameTargets) {
        comparison.equal = false;
        comparison.detail = "it writes other targets than in the record";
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

std::vector<std::byte> ReferenceChange(std::span<const std::byte> before, std::span<const std::byte> after) {
    if (before.size() != after.size()) throw std::runtime_error("reference record: a run changed the size of its result");
    std::vector<std::byte> change;
    const auto append = [&](std::span<const std::byte> bytes) { change.insert(change.end(), bytes.begin(), bytes.end()); };
    const auto block = [&](std::size_t at) { return std::min(ChangeBlockBytes, after.size() - at); };
    const auto same = [&](std::size_t at) { return Same(before.subspan(at, block(at)), after.subspan(at, block(at))); };
    for (std::size_t at = 0; at < after.size();) {
        if (same(at)) {
            at += block(at);
            continue;
        }
        const auto begin = at;
        while (at < after.size() && !same(at)) at += block(at);
        const std::array<std::uint64_t, 2> range{begin, at - begin};
        append(std::as_bytes(std::span(range)));
        append(after.subspan(begin, at - begin));
    }
    return change;
}

void ApplyReferenceChange(std::span<const std::byte> change, std::span<std::byte> bytes) {
    while (!change.empty()) {
        std::array<std::uint64_t, 2> range;
        if (change.size() < sizeof(range)) throw std::runtime_error("reference record: a kept result is cut off");
        std::memcpy(range.data(), change.data(), sizeof(range));
        change = change.subspan(sizeof(range));
        if (range[1] == 0u || range[1] > change.size() || range[0] > bytes.size() || range[1] > bytes.size() - range[0]) throw std::runtime_error("reference record: a kept result does not fit its target");
        std::memcpy(bytes.data() + range[0], change.data(), static_cast<std::size_t>(range[1]));
        change = change.subspan(static_cast<std::size_t>(range[1]));
    }
}

ReferenceRecorder::ReferenceRecorder(const std::string& path, const std::string& gpu, std::uint64_t keptLimit, const std::string& listed) : keptLimit(keptLimit) {
    if (!listed.empty()) {
        std::ifstream names(listed);
        if (!names) throw std::runtime_error("reference record: cannot read " + listed);
        for (std::string line; std::getline(names, line);) {
            std::istringstream words(line);
            std::string kind;
            if (!(words >> kind)) Malformed(listed, line);
            if (kind == "modules") {
                std::vector<std::uint64_t> modules;
                std::string module;
                for (words >> std::ws; std::getline(words, module, ',');) {
                    std::uint64_t hash = 0;
                    const auto parsed = std::from_chars(module.data(), module.data() + module.size(), hash, 16);
                    if (parsed.ec != std::errc{} || parsed.ptr != module.data() + module.size()) Malformed(listed, line);
                    modules.push_back(hash);
                }
                if (modules.empty()) Malformed(listed, line);
                listedModules.insert(std::move(modules));
                continue;
            }
            std::uint64_t number = 0;
            if (!(words >> number) || !Kind(kind)) Malformed(listed, line);
            this->listed.insert({*Kind(kind), number});
        }
    }
    const auto keptPath = path + ".kept";
    if (std::filesystem::exists(path) || std::filesystem::exists(keptPath)) throw std::runtime_error("reference record: " + path + " already exists");
    lines.open(path, std::ios::binary);
    kept.open(keptPath, std::ios::binary);
    if (!lines || !kept) throw std::runtime_error("reference record: cannot create " + path);
    write("anyps5-reference 2");
    write("macos " + SystemBuild());
    write("gpu " + gpu);
    write("program " + ImageIdentity(_dyld_get_image_header(0)));
    write("driver " + DriverIdentity());
}

void ReferenceRecorder::write(const std::string& line) {
    lines << line << '\n' << std::flush;
    if (!lines) throw std::runtime_error("reference record: writing the record failed");
}

std::uint64_t ReferenceRecorder::Next(ReferenceKind kind) {
    return (kind == ReferenceKind::Dispatch ? dispatches : draws).fetch_add(1, std::memory_order_relaxed);
}

std::uint32_t ReferenceRecorder::Repeats(ReferenceKind kind, std::uint64_t number, std::span<const std::uint64_t> modules, std::uint64_t bytes) const {
    const bool named = listed.contains({kind, number}) || listedModules.contains({modules.begin(), modules.end()});
    return named && bytes <= RepeatedBytesLimit / (ListedRepeats + 3u) ? ListedRepeats : 1u;
}

void ReferenceRecorder::Record(const ReferenceRun& run) {
    const auto order = ClassifyReference(run);
    std::string results;
    std::string values;
    bool differs = false;
    bool everyTargetSettled = true;
    for (const auto& target : run.targets) {
        const auto spirv = ReferenceHash(Part(run.spirv, target), target.records);
        const auto metal = Same(Part(run.spirv, target), Part(run.metal, target)) ? spirv : ReferenceHash(Part(run.metal, target), target.records);
        results += ' ' + std::to_string(target.bytes) + ':' + Hex(spirv) + ':' + Hex(metal);
        for (std::size_t index = 0; index < target.records.size(); ++index) results += (index == 0u ? ":" : ",") + std::to_string(target.records[index].begin) + '-' + std::to_string(target.records[index].end) + '-' + std::to_string(target.records[index].record);
        const auto repeated = Repeated(run, target);
        const bool varies = order == ReferenceOrder::Varying && std::ranges::any_of(repeated, [&](std::span<const std::byte> again) { return !Same(Part(run.spirv, target), again) && ReferenceHash(again, target.records) != spirv; });
        const auto settled = varies && target.records.empty() && repeated.size() >= ListedRepeats ? SettleReference(Part(run.spirv, target), repeated) : std::nullopt;
        if (!varies) {
            differs = differs || spirv != metal;
        } else if (!settled) {
            everyTargetSettled = false;
        } else {
            differs = differs || (spirv != metal && OutsideReference(*settled, Part(run.metal, target)));
            values += std::string("\nvalues ") + Name(run.kind) + ' ' + std::to_string(run.number) + " target " + std::to_string(&target - run.targets.data()) + " steady " + Hex(settled->steady) + " words";
            for (const auto& [at, seen] : settled->words) {
                values += ' ' + std::to_string(at);
                char separator = '=';
                for (const auto value : seen) {
                    char text[16];
                    std::snprintf(text, sizeof(text), "%c%08x", std::exchange(separator, ','), value);
                    values += text;
                }
            }
        }
    }
    std::string modules;
    for (const auto module : run.modules) modules += (modules.empty() ? "" : ",") + Hex(module);
    std::lock_guard lock(mutex);
    std::string range = "-";
    if (order != ReferenceOrder::Fixed || differs) {
        std::vector<std::vector<std::byte>> changes;
        std::uint64_t total = 0;
        range = std::to_string(keptBytes);
        for (const auto& target : run.targets) {
            changes.push_back(ReferenceChange(Part(run.before, target), Part(run.metal, target)));
            total += changes.back().size();
            range += '+' + std::to_string(changes.back().size());
        }
        if (total > keptLimit - keptBytes) throw std::runtime_error("reference record: the results that depend on thread order take more than " + std::to_string(keptLimit) + " bytes");
        for (const auto& bytes : changes) kept.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        kept.flush();
        if (!kept) throw std::runtime_error("reference record: writing the kept results failed");
        keptBytes += total;
    }
    write(std::string(Name(run.kind)) + ' ' + std::to_string(run.number) + ' ' + Name(order) + " program " + Hex(run.program) + " modules " + (modules.empty() ? "-" : modules) + " before " + Hex(BeforeHash(run)) + " kept " + range + " results" + results + values);
    ++(order == ReferenceOrder::Fixed ? fixed : order == ReferenceOrder::Reordered ? reordered : varying);
    if (order == ReferenceOrder::Varying && everyTargetSettled) ++settled;
    if (differs) ++different;
    if (run.spirvAlone) ++spirvAlone;
    if (run.again.size() >= ListedRepeats) ++named;
}

void ReferenceRecorder::Skip(ReferenceKind kind, std::string_view reason) {
    const auto number = Next(kind);
    std::lock_guard lock(mutex);
    write(std::string(Name(kind)) + ' ' + std::to_string(number) + " skipped " + std::string(reason));
    ++skipped;
}

std::string ReferenceRecorder::Summary() {
    std::lock_guard lock(mutex);
    return "[msl-reference] " + std::to_string(dispatches.load()) + " dispatches and " + std::to_string(draws.load()) + " draws: " + std::to_string(fixed) + " with a fixed result, " + std::to_string(reordered) + " with records in any order, " + std::to_string(varying) + " that differ between two SPIR-V runs (" + std::to_string(settled) + " of them with every value listed), " + std::to_string(skipped) + " skipped, " + std::to_string(spirvAlone) + " recorded from SPIR-V alone; Metal differs from SPIR-V in " + std::to_string(different) + "; " + std::to_string(keptBytes) + " bytes kept, " + std::to_string(named) + " run 32 times";
}

ReferenceChecker::ReferenceChecker(const std::string& path, const std::string& gpu) : path(path) {
    std::ifstream file(path);
    kept.open(path + ".kept", std::ios::binary);
    if (!file || !kept) throw std::runtime_error("reference check: cannot read " + path + " and " + path + ".kept");
    std::string line;
    for (const auto& expected : {std::string("anyps5-reference 2"), "macos " + SystemBuild(), "gpu " + gpu}) {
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

bool ReferenceRequested() {
    static const bool requested = Named("APS5_RECORD_REFERENCE");
    return requested;
}

bool ReferenceCheckRequested() {
    static const bool requested = Named("APS5_CHECK_REFERENCE");
    return requested;
}

void InstallReferenceRecorder(const std::string& gpu) {
    static const bool created = [&] {
        installed = new ReferenceRecorder(std::getenv("APS5_RECORD_REFERENCE"), gpu, ReferenceRecorder::KeptLimit, Named("APS5_REFERENCE_REPEAT") ? std::getenv("APS5_REFERENCE_REPEAT") : "");
        std::atexit([] { std::fprintf(stderr, "%s\n", installed->Summary().c_str()); });
        return true;
    }();
    static_cast<void>(created);
}

ReferenceRecorder* InstalledReferenceRecorder() noexcept {
    return installed;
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
    if (installed != nullptr) installed->Skip(kind, reason);
    if (checker != nullptr) checker->Skip(kind, reason);
}

}
