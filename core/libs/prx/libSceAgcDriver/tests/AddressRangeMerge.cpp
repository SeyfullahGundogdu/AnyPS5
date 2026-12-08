#include "prx/libSceAgcDriver/Graphics/include/AddressRangeMerge.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using Range = ShaderRecompiler::BdaAbi::Range;
using Intervals = std::vector<std::pair<std::uint64_t, std::uint64_t>>;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void SplitInto(const Range& range, std::size_t firstWrite, const Intervals& intervals, std::vector<Range>& merged) {
    auto cursor = range.begin;
    const auto append = [&](std::uint64_t end, bool written) {
        if (cursor == end) return;
        auto part = range;
        part.begin = cursor;
        part.end = end;
        part.deviceAddress += cursor - range.begin;
        if (written) part.permissions |= ShaderRecompiler::BdaAbi::Write | ShaderRecompiler::BdaAbi::Masked;
        merged.push_back(part);
        cursor = end;
    };
    for (auto index = firstWrite; index < intervals.size() && intervals[index].first < range.end; ++index) {
        append(std::max(cursor, intervals[index].first), false);
        append(std::min(range.end, intervals[index].second), true);
    }
    append(range.end, false);
}

std::vector<Range> Reference(const std::vector<Range>& left, const std::vector<Range>& right, const Intervals& intervals) {
    std::vector<Range> result;
    std::merge(left.begin(), left.end(), right.begin(), right.end(), std::back_inserter(result), [](const Range& first, const Range& second) { return first.begin < second.begin; });
    if (intervals.empty()) return result;
    std::vector<Range> merged;
    std::size_t firstWrite = 0;
    for (const auto& range : result) {
        if ((range.permissions & ShaderRecompiler::BdaAbi::Write) != 0u) {
            merged.push_back(range);
            continue;
        }
        while (firstWrite < intervals.size() && intervals[firstWrite].second <= range.begin) ++firstWrite;
        SplitInto(range, firstWrite, intervals, merged);
    }
    return merged;
}

std::vector<Range> Merged(const std::vector<Range>& left, const std::vector<Range>& right) {
    std::vector<Range> result;
    std::merge(left.begin(), left.end(), right.begin(), right.end(), std::back_inserter(result), [](const Range& first, const Range& second) { return first.begin < second.begin; });
    return result;
}

std::vector<Range> Uncovered(const std::vector<Range>& ranges, const std::vector<Range>& covering) {
    std::vector<Range> result;
    const auto from = [&](const Range& range, std::uint64_t begin, std::uint64_t end) {
        if (begin >= end) return;
        auto part = range;
        part.begin = begin;
        part.end = end;
        part.deviceAddress += begin - range.begin;
        result.push_back(part);
    };
    for (const auto& range : ranges) {
        auto cursor = range.begin;
        auto cover = std::partition_point(covering.begin(), covering.end(), [&](const Range& candidate) { return candidate.end <= range.begin; });
        for (; cover != covering.end() && cover->begin < range.end && cursor < range.end; ++cover) {
            from(range, cursor, std::min(cover->begin, range.end));
            cursor = std::max(cursor, cover->end);
        }
        from(range, cursor, range.end);
    }
    return result;
}

std::vector<Range> CutReference(const std::vector<Range>& base, const std::vector<Range>& extra, const std::vector<Range>& overlays, const Intervals& intervals) {
    return Reference(Uncovered(Merged(base, extra), overlays), overlays, intervals);
}

std::vector<Range> CutFast(const std::vector<Range>& base, const std::vector<Range>& extra, const std::vector<Range>& overlays, const Intervals& intervals) {
    std::vector<Range> result;
    AgcDriver::Graphics::MergeCutSplitAddressRanges(base, extra, overlays, intervals, result, [&](const Range& range, std::size_t firstWrite, std::vector<Range>& merged) { SplitInto(range, firstWrite, intervals, merged); });
    return result;
}

std::vector<Range> Fast(const std::vector<Range>& left, const std::vector<Range>& right, const Intervals& intervals) {
    std::vector<Range> result;
    AgcDriver::Graphics::MergeSplitAddressRanges(left, right, intervals, result, [&](const Range& range, std::size_t firstWrite, std::vector<Range>& merged) { SplitInto(range, firstWrite, intervals, merged); });
    return result;
}

bool Same(const std::vector<Range>& a, const std::vector<Range>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(Range)) == 0);
}

Range Make(std::uint64_t begin, std::uint64_t end, std::uint32_t permissions, std::uint64_t device) {
    Range range{};
    range.begin = begin;
    range.end = end;
    range.deviceAddress = device;
    range.permissions = permissions;
    return range;
}

std::vector<Range> Sorted(std::mt19937_64& random, std::size_t count, bool disjoint, std::uint64_t base) {
    std::vector<Range> ranges;
    std::uint64_t at = base;
    for (std::size_t index = 0; index < count; ++index) {
        const auto gap = random() % 3 == 0 ? 0u : random() % 0x3000u;
        const auto size = random() % 9 == 0 ? 0u : (random() % 0x4000u) + 1u;
        auto begin = at + gap;
        if (!disjoint && !ranges.empty() && random() % 4 == 0) begin = ranges.back().begin + (random() % 2 == 0 ? 0u : random() % 0x100u);
        const auto permissions = static_cast<std::uint32_t>(random() % 5 == 0 ? ShaderRecompiler::BdaAbi::Write : 0u);
        ranges.push_back(Make(begin, begin + size, permissions, 0x100000000ull + begin * 3u));
        at = std::max(at, begin + size);
    }
    return ranges;
}

Intervals Writes(std::mt19937_64& random, std::uint64_t base, std::uint64_t span, std::size_t count) {
    Intervals intervals;
    std::uint64_t at = base;
    for (std::size_t index = 0; index < count; ++index) {
        const auto begin = at + random() % (span / (count + 1) + 1);
        const auto end = begin + (random() % 0x8000u) + 1u;
        intervals.emplace_back(begin, end);
        at = end + 1;
    }
    return intervals;
}

void CheckFixed() {
    const std::vector<Range> left{Make(0x1000, 0x2000, 0, 0x10), Make(0x2000, 0x2000, 0, 0x20), Make(0x3000, 0x5000, 0, 0x30)};
    const std::vector<Range> right{Make(0x1000, 0x1800, 0, 0x40), Make(0x2800, 0x2c00, 0, 0x50)};
    Require(Same(Fast(left, right, {}), Reference(left, right, {})), "merge without writes differs from std::merge (ties and empty ranges kept)");
    const Intervals writes{{0x1400, 0x1600}, {0x3800, 0x6000}};
    Require(Same(Fast(left, right, writes), Reference(left, right, writes)), "merge with writes differs from the two-pass build");
    Require(Fast({}, {}, writes).empty(), "no ranges give an empty table");
    const std::vector<Range> overlays{Make(0x1200, 0x1300, 0, 0x60), Make(0x2000, 0x3400, 0, 0x70)};
    Require(Same(CutFast(left, right, overlays, {}), CutReference(left, right, overlays, {})), "cut merge without writes differs from the three-pass build");
    Require(Same(CutFast(left, right, overlays, writes), CutReference(left, right, overlays, writes)), "cut merge with writes differs from the three-pass build");
    Require(Same(CutFast({}, {}, overlays, writes), CutReference({}, {}, overlays, writes)), "overlays alone differ from the three-pass build");
}

void CheckRandom() {
    std::mt19937_64 random(20261207);
    for (int round = 0; round < 4000; ++round) {
        const bool disjoint = round % 2 == 0;
        auto left = Sorted(random, round % 10 == 0 ? 2000 + random() % 2000 : random() % 200, disjoint, 0x10000);
        auto right = Sorted(random, random() % 8, false, 0x10000 + random() % 0x40000);
        std::stable_sort(right.begin(), right.end(), [](const Range& a, const Range& b) { return a.begin < b.begin; });
        const auto writes = random() % 6 == 0 ? Intervals{} : Writes(random, 0x10000, 0x200000, random() % 7);
        const auto fast = Fast(left, right, writes);
        const auto reference = Reference(left, right, writes);
        Require(Same(fast, reference), "round " + std::to_string(round) + ": one-pass build (" + std::to_string(fast.size()) + " ranges) differs from the two-pass build (" + std::to_string(reference.size()) + ")");
        auto overlays = Sorted(random, random() % 6, round % 3 != 0, 0x10000 + random() % 0x80000);
        std::stable_sort(overlays.begin(), overlays.end(), [](const Range& a, const Range& b) { return a.begin < b.begin; });
        const auto cutFast = CutFast(left, right, overlays, writes);
        const auto cutReference = CutReference(left, right, overlays, writes);
        Require(Same(cutFast, cutReference), "round " + std::to_string(round) + ": one-pass cut build (" + std::to_string(cutFast.size()) + " ranges) differs from the three-pass build (" + std::to_string(cutReference.size()) + ")");
    }
}

}

int main() {
    try {
        CheckFixed();
        CheckRandom();
        std::cout << "address range merge tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
