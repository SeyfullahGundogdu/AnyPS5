#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SHADOWREDIRECTTABLE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_SHADOWREDIRECTTABLE_HPP

#include "BdaAbi.hpp"
#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace AgcDriver::Graphics {

// Guest bytes [begin, end) an address-based build reads at deviceAddress (a unit shadow slab)
// instead of where its BDA table maps them.
struct ShadowRedirect {
    std::uint64_t begin;
    std::uint64_t end;
    std::uint64_t deviceAddress;
};

// The table with the redirected bytes of every range the build cannot write split out to their
// slab addresses (permissions kept); `redirects` ascend by begin and do not overlap. Writable ranges
// and bytes no range maps are left as they are.
inline std::vector<ShaderRecompiler::BdaAbi::Range> ApplyShadowRedirects(std::span<const ShaderRecompiler::BdaAbi::Range> ranges, std::span<const ShadowRedirect> redirects) {
    std::vector<ShaderRecompiler::BdaAbi::Range> result;
    result.reserve(ranges.size() + redirects.size() * 2u);
    auto next = redirects.begin();
    for (const auto& range : ranges) {
        while (next != redirects.end() && next->end <= range.begin) ++next;
        if ((range.permissions & ShaderRecompiler::BdaAbi::Write) != 0u || next == redirects.end() || next->begin >= range.end) {
            result.push_back(range);
            continue;
        }
        auto cursor = range.begin;
        const auto piece = [&](std::uint64_t from, std::uint64_t to, std::uint64_t deviceAddress) {
            auto part = range;
            part.begin = from;
            part.end = to;
            part.deviceAddress = deviceAddress;
            result.push_back(part);
        };
        for (auto at = next; at != redirects.end() && at->begin < range.end; ++at) {
            const auto from = std::max(at->begin, range.begin);
            const auto to = std::min(at->end, range.end);
            if (from > cursor) piece(cursor, from, range.deviceAddress + (cursor - range.begin));
            piece(from, to, at->deviceAddress + (from - at->begin));
            cursor = to;
        }
        if (cursor < range.end) piece(cursor, range.end, range.deviceAddress + (cursor - range.begin));
    }
    return result;
}

}

#endif
