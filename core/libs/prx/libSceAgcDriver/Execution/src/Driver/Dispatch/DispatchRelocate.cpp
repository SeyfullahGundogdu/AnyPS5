#include "prx/libSceAgcDriver/Execution/include/Driver/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver/Draw/RelocationRuns.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "Optimization/ResourceProgram.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <map>
#include <unordered_map>

namespace AgcDriver::DriverDetail {

namespace {

constexpr std::int32_t Fixed = -1;
constexpr std::int32_t Conflict = -2;

void AppendPlainRuns(DispatchVariant& variant, std::span<const ShaderRecompiler::MemoryRegion> regions, std::span<const std::shared_ptr<const ShaderRecompiler::SrtGuestWords>> supplied) {
    for (const auto& region : regions) {
        const auto count = region.bytes.size() / sizeof(std::uint32_t);
        const auto offset = variant.words.size();
        variant.words.resize(offset + count);
        std::memcpy(variant.words.data() + offset, region.bytes.data(), count * sizeof(std::uint32_t));
        AppendSharedWords(variant.shared, variant.runs.size(), offset, region.bytes, supplied);
        variant.runs.emplace_back(region.guestAddress, region.guestAddress + region.bytes.size());
    }
}

}

bool Driver::dispatchRelocationEnabled() {
    static const bool enabled = std::getenv("APS5_NO_DISPATCH_RELOCATION") == nullptr;
    return enabled;
}

void Driver::tagPointerRuns(DispatchVariant& variant, std::span<const ShaderRecompiler::MemoryRegion> regions, const ShaderRecompiler::ResourceCapture& capture, std::span<const std::shared_ptr<const ShaderRecompiler::SrtGuestWords>> supplied) {
    const auto& trace = capture.readTrace;
    const auto& flags = capture.plan != nullptr ? capture.plan->pointerFlatSlots : std::vector<std::uint8_t>{};
    const bool eligible = dispatchRelocationEnabled() && variant.linking == nullptr && trace.unbased == 0 && !trace.based.empty() && std::any_of(flags.begin(), flags.end(), [](std::uint8_t flag) { return flag != 0u; });
    if (!eligible) {
        AppendPlainRuns(variant, regions, supplied);
        return;
    }
    const auto pointerSlot = [&](std::int32_t slot) { return slot >= 0 && static_cast<std::size_t>(slot) < flags.size() && flags[static_cast<std::size_t>(slot)] != 0u; };
    std::map<std::int32_t, std::uint64_t> own;
    std::vector<std::int32_t> dropped;
    for (const auto& read : trace.based) {
        if (!pointerSlot(read.slot)) continue;
        const auto [at, inserted] = own.emplace(read.slot, read.address);
        if (!inserted && at->second != read.address) dropped.push_back(read.slot);
    }
    for (const auto slot : dropped) own.erase(slot);
    std::unordered_map<std::uint64_t, std::int32_t> tags;
    for (;;) {
        tags.clear();
        for (const auto& read : trace.based) {
            const auto tag = own.contains(read.base) ? read.base : Fixed;
            const auto [at, inserted] = tags.emplace(read.address, tag);
            if (!inserted && at->second != tag) at->second = Conflict;
        }
        dropped.clear();
        for (const auto& read : trace.based) {
            const auto found = tags.find(read.address);
            if (found->second == Conflict && own.contains(read.base)) dropped.push_back(read.base);
        }
        for (const auto& [slot, address] : own) {
            if ((address & 3u) != 0) dropped.push_back(slot);
        }
        if (dropped.empty()) break;
        for (const auto slot : dropped) own.erase(slot);
    }
    if (own.empty()) {
        AppendPlainRuns(variant, regions, supplied);
        return;
    }
    std::map<std::int32_t, std::int32_t> parents;
    for (const auto& [slot, address] : own) {
        const auto found = tags.find(address);
        parents[slot] = found != tags.end() && found->second >= 0 ? found->second : Fixed;
    }
    std::vector<std::int32_t> order;
    std::map<std::int32_t, std::int32_t> index;
    for (std::size_t pass = 0; pass <= own.size() && order.size() < own.size(); ++pass) {
        for (const auto& [slot, parent] : parents) {
            if (index.contains(slot) || (parent != Fixed && !index.contains(parent))) continue;
            if (order.size() >= MaxPointerLinks) break;
            index[slot] = static_cast<std::int32_t>(order.size());
            order.push_back(slot);
        }
    }
    if (order.empty()) {
        AppendPlainRuns(variant, regions, supplied);
        return;
    }
    std::vector<std::pair<std::uint64_t, std::int32_t>> reads;
    for (const auto& [address, tag] : tags) {
        if (tag < 0) continue;
        const auto found = index.find(tag);
        if (found != index.end()) reads.emplace_back(address, found->second);
    }
    std::sort(reads.begin(), reads.end());
    const auto relocatable = order.size() >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << order.size()) - 1u;
    for (const auto& region : regions) {
        const auto count = region.bytes.size() / sizeof(std::uint32_t);
        const auto offset = variant.words.size();
        variant.words.resize(offset + count);
        std::memcpy(variant.words.data() + offset, region.bytes.data(), count * sizeof(std::uint32_t));
        ForEachRelocationRun(region.guestAddress, count, reads, relocatable, [&](std::size_t first, std::size_t last, std::int8_t origin) {
            AppendSharedWords(variant.shared, variant.runs.size(), offset + first, region.bytes.subspan(first * sizeof(std::uint32_t), (last - first) * sizeof(std::uint32_t)), supplied);
            variant.runs.emplace_back(region.guestAddress + first * sizeof(std::uint32_t), region.guestAddress + last * sizeof(std::uint32_t));
            variant.runPointers.push_back(origin);
        });
    }
    const std::vector<std::uint32_t>* flat = nullptr;
    std::uint32_t flatBinding = DispatchVariant::NoFlatBinding;
    if (variant.compiled != nullptr) {
        for (std::size_t b = 0; b < variant.compiled->bindings.size(); ++b) {
            if (variant.compiled->bindings[b].role != ShaderRecompiler::DescriptorRole::FlattenedSrt) continue;
            flat = &variant.compiled->bindings[b].guestDescriptor;
            flatBinding = static_cast<std::uint32_t>(b);
            break;
        }
    }
    std::size_t position = 0;
    std::vector<std::size_t> prefix;
    prefix.reserve(variant.runs.size() + 1);
    for (const auto& [begin, end] : variant.runs) {
        prefix.push_back(position);
        position += static_cast<std::size_t>((end - begin) / sizeof(std::uint32_t));
    }
    const auto positionOf = [&](std::uint64_t address) -> std::optional<std::uint32_t> {
        auto run = std::upper_bound(variant.runs.begin(), variant.runs.end(), address, [](std::uint64_t value, const std::pair<std::uint64_t, std::uint64_t>& candidate) { return value < candidate.first; });
        if (run == variant.runs.begin()) return std::nullopt;
        --run;
        if (address + sizeof(std::uint32_t) > run->second) return std::nullopt;
        return static_cast<std::uint32_t>(prefix[static_cast<std::size_t>(run - variant.runs.begin())] + (address - run->first) / sizeof(std::uint32_t));
    };
    bool sorted = std::is_sorted(variant.runs.begin(), variant.runs.end());
    std::vector<PointerLink> links;
    for (const auto slot : order) {
        const auto address = own.at(slot);
        const auto at = sorted ? positionOf(address) : std::nullopt;
        if (!at || *at >= variant.words.size() || variant.words[*at] == 0u) {
            links.clear();
            break;
        }
        PointerLink link;
        link.address = address;
        link.position = *at;
        const auto parent = parents.at(slot);
        link.parent = parent == Fixed ? -1 : index.at(parent);
        if (flat != nullptr && static_cast<std::size_t>(slot) < flat->size()) {
            const auto held = (*flat)[static_cast<std::size_t>(slot)];
            if (held == variant.words[*at]) link.slot = static_cast<std::uint32_t>(slot);
            else if (held != 0u) {
                links.clear();
                break;
            }
        }
        links.push_back(link);
    }
    if (links.empty()) {
        variant.runPointers.clear();
        return;
    }
    variant.pointers = std::move(links);
    variant.flatBinding = flatBinding;
}

EntryOutcome Driver::validateRelocated(std::uint64_t program, std::uint32_t queue, const DispatchVariant& variant, std::vector<std::pair<std::uint64_t, std::uint64_t>>& runs, std::vector<ShaderRecompiler::MemoryRegion>& regions, std::uint64_t& imagesFlushed, std::uint64_t& runsSynced, std::optional<SampledReadScope>& sampling, std::vector<std::pair<std::uint32_t, std::uint32_t>>& live, bool& moved) {
    moved = false;
    const auto& links = variant.pointers;
    if (links.empty() || variant.runPointers.size() != variant.runs.size() || variant.linking != nullptr) return EntryOutcome::Differing;
    std::array<std::int64_t, MaxPointerLinks> delta{};
    std::array<std::uint32_t, MaxPointerLinks> current{};
    for (std::size_t k = 0; k < links.size(); ++k) {
        const auto& link = links[k];
        const auto address = link.address + static_cast<std::uint64_t>(link.parent >= 0 ? delta[static_cast<std::size_t>(link.parent)] : 0);
        std::uint32_t value = 0;
        if (GuestMemory::CopyMapped(address, std::as_writable_bytes(std::span(&value, 1))) != GuestMemory::Compare::Equal) return EntryOutcome::Differing;
        const auto original = variant.words[link.position];
        const auto change = static_cast<std::int64_t>(value) - static_cast<std::int64_t>(original);
        if (value == 0u || (change & 3) != 0) return EntryOutcome::Differing;
        delta[k] = change;
        current[k] = value;
        if (change != 0) moved = true;
    }
    if (!moved) return EntryOutcome::Differing;
    auto shifted = std::make_shared<DispatchVariant>();
    shifted->compiled = variant.compiled;
    shifted->runs = variant.runs;
    for (std::size_t run = 0; run < shifted->runs.size(); ++run) {
        const auto origin = variant.runPointers[run];
        if (origin < 0) continue;
        const auto by = static_cast<std::uint64_t>(delta[static_cast<std::size_t>(origin)]);
        shifted->runs[run].first += by;
        shifted->runs[run].second += by;
    }
    shifted->dataPositions = variant.dataPositions;
    for (const auto& link : links) shifted->dataPositions.push_back(link.position);
    std::sort(shifted->dataPositions.begin(), shifted->dataPositions.end());
    shifted->dataPositions.erase(std::unique(shifted->dataPositions.begin(), shifted->dataPositions.end()), shifted->dataPositions.end());
    runs = shifted->runs;
    regions.clear();
    appendEntryRegions(variant, regions, nullptr, &runs);
    const auto result = validateVariant(program, queue, *shifted, regions, imagesFlushed, runsSynced, sampling, &live);
    if (result != EntryOutcome::Equal && result != EntryOutcome::EqualData) return result;
    for (std::size_t k = 0; k < links.size(); ++k) {
        const auto found = std::find_if(live.begin(), live.end(), [&](const auto& entry) { return entry.first == links[k].position; });
        const auto seen = found != live.end() ? found->second : variant.words[links[k].position];
        if (seen != current[k]) return EntryOutcome::Differing;
    }
    return EntryOutcome::EqualData;
}

}
