#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_ADDRESSRANGEMERGE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_ADDRESSRANGEMERGE_HPP

#include "BdaAbi.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace AgcDriver::Graphics {

template<typename SplitRange>
class AddressRangeEmitter {
public:
    AddressRangeEmitter(std::span<const std::pair<std::uint64_t, std::uint64_t>> intervals, std::vector<ShaderRecompiler::BdaAbi::Range>& out, SplitRange& split) : intervals(intervals), out(out), split(split) {}

    void Emit(const ShaderRecompiler::BdaAbi::Range& range) {
        Flush();
        const auto action = classify(range);
        if (action == Action::Copy) out.push_back(range);
        else if (action == Action::Split) split(range, firstWrite, out);
    }

    void EmitStored(const ShaderRecompiler::BdaAbi::Range* range) {
        const auto action = classify(*range);
        if (action == Action::Copy) {
            if (runEnd != range) {
                Flush();
                runBegin = range;
            }
            runEnd = range + 1;
            return;
        }
        Flush();
        if (action == Action::Split) split(*range, firstWrite, out);
    }

    void Flush() {
        if (runBegin == runEnd) return;
        out.insert(out.end(), runBegin, runEnd);
        runBegin = runEnd = nullptr;
    }

private:
    enum class Action { Copy, Drop, Split };

    Action classify(const ShaderRecompiler::BdaAbi::Range& range) {
        if (intervals.empty() || (range.permissions & ShaderRecompiler::BdaAbi::Write) != 0u) return Action::Copy;
        while (firstWrite < intervals.size() && intervals[firstWrite].second <= range.begin) ++firstWrite;
        if (firstWrite < intervals.size() && intervals[firstWrite].first < range.end) return Action::Split;
        return range.begin == range.end ? Action::Drop : Action::Copy;
    }

    std::span<const std::pair<std::uint64_t, std::uint64_t>> intervals;
    std::vector<ShaderRecompiler::BdaAbi::Range>& out;
    SplitRange& split;
    std::size_t firstWrite = 0;
    const ShaderRecompiler::BdaAbi::Range* runBegin = nullptr;
    const ShaderRecompiler::BdaAbi::Range* runEnd = nullptr;
};

template<typename SplitRange>
void MergeSplitAddressRanges(std::span<const ShaderRecompiler::BdaAbi::Range> left, std::span<const ShaderRecompiler::BdaAbi::Range> right, std::span<const std::pair<std::uint64_t, std::uint64_t>> intervals, std::vector<ShaderRecompiler::BdaAbi::Range>& out, SplitRange&& split) {
    out.reserve(out.size() + left.size() + right.size() + intervals.size() * 2u);
    AddressRangeEmitter<std::remove_reference_t<SplitRange>> emitter(intervals, out, split);
    std::size_t l = 0;
    std::size_t r = 0;
    while (l < left.size() || r < right.size()) {
        if (r < right.size() && (l == left.size() || right[r].begin < left[l].begin)) emitter.Emit(right[r++]);
        else emitter.EmitStored(&left[l++]);
    }
    emitter.Flush();
}

template<typename SplitRange>
void MergeCutSplitAddressRanges(std::span<const ShaderRecompiler::BdaAbi::Range> base, std::span<const ShaderRecompiler::BdaAbi::Range> extra, std::span<const ShaderRecompiler::BdaAbi::Range> overlays, std::span<const std::pair<std::uint64_t, std::uint64_t>> intervals, std::vector<ShaderRecompiler::BdaAbi::Range>& out, SplitRange&& split) {
    out.reserve(out.size() + base.size() + extra.size() + overlays.size() * 3u + intervals.size() * 2u);
    AddressRangeEmitter<std::remove_reference_t<SplitRange>> emitter(intervals, out, split);
    std::size_t r = 0;
    const auto overlaysBefore = [&](std::uint64_t begin) {
        while (r < overlays.size() && overlays[r].begin < begin) emitter.Emit(overlays[r++]);
    };
    const auto piece = [&](const ShaderRecompiler::BdaAbi::Range& range, std::uint64_t begin, std::uint64_t end) {
        if (begin >= end) return;
        auto part = range;
        part.begin = begin;
        part.end = end;
        part.deviceAddress += begin - range.begin;
        overlaysBefore(begin);
        emitter.Emit(part);
    };
    const auto cut = [&](const ShaderRecompiler::BdaAbi::Range& range, bool stored) {
        auto cover = std::partition_point(overlays.begin(), overlays.end(), [&](const ShaderRecompiler::BdaAbi::Range& candidate) { return candidate.end <= range.begin; });
        if (range.begin < range.end && (cover == overlays.end() || cover->begin >= range.end)) {
            overlaysBefore(range.begin);
            if (stored) emitter.EmitStored(&range);
            else emitter.Emit(range);
            return;
        }
        auto cursor = range.begin;
        for (; cover != overlays.end() && cover->begin < range.end && cursor < range.end; ++cover) {
            piece(range, cursor, std::min(cover->begin, range.end));
            cursor = std::max(cursor, cover->end);
        }
        piece(range, cursor, range.end);
    };
    std::size_t b = 0;
    std::size_t x = 0;
    while (b < base.size() || x < extra.size()) {
        if (x < extra.size() && (b == base.size() || extra[x].begin < base[b].begin)) cut(extra[x++], false);
        else cut(base[b++], true);
    }
    while (r < overlays.size()) emitter.Emit(overlays[r++]);
    emitter.Flush();
}

}

#endif
