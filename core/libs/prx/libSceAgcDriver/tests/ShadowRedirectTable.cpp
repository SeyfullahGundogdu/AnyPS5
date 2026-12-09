#include "prx/libSceAgcDriver/Graphics/include/ShadowRedirectTable.hpp"
#include <cstdint>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using Range = ShaderRecompiler::BdaAbi::Range;
using AgcDriver::Graphics::ApplyShadowRedirects;
using AgcDriver::Graphics::ShadowRedirect;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

struct Mapped {
    std::uint64_t device;
    std::uint32_t permissions;
    bool operator==(const Mapped&) const = default;
};

std::optional<Mapped> Lookup(const std::vector<Range>& table, std::uint64_t address) {
    for (const auto& range : table) {
        if (address >= range.begin && address < range.end) return Mapped{range.deviceAddress + (address - range.begin), range.permissions};
    }
    return std::nullopt;
}

std::optional<Mapped> Expected(const std::vector<Range>& table, const std::vector<ShadowRedirect>& redirects, std::uint64_t address) {
    const auto mapped = Lookup(table, address);
    if (!mapped.has_value() || (mapped->permissions & ShaderRecompiler::BdaAbi::Write) != 0u) return mapped;
    for (const auto& redirect : redirects) {
        if (address >= redirect.begin && address < redirect.end) return Mapped{redirect.deviceAddress + (address - redirect.begin), mapped->permissions};
    }
    return mapped;
}

std::vector<std::pair<std::uint64_t, std::uint64_t>> Intervals(std::mt19937_64& random, std::uint64_t limit, std::uint64_t maxPieces) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> intervals;
    std::uint64_t cursor = random() % 8;
    const auto pieces = random() % (maxPieces + 1);
    for (std::uint64_t i = 0; i < pieces && cursor < limit; ++i) {
        const auto begin = cursor + random() % 24;
        const auto end = begin + 1 + random() % 40;
        if (end > limit) break;
        intervals.emplace_back(begin, end);
        cursor = end + (random() % 3 == 0 ? 0 : random() % 16);
    }
    return intervals;
}

void Randomized() {
    std::mt19937_64 random(0x5eed);
    constexpr std::uint64_t Limit = 1024;
    for (int round = 0; round < 20000; ++round) {
        std::vector<Range> table;
        for (const auto& [begin, end] : Intervals(random, Limit, 12)) {
            const std::uint32_t permissions = ShaderRecompiler::BdaAbi::Read | (random() % 4 == 0 ? ShaderRecompiler::BdaAbi::Write : 0u);
            table.push_back({begin, end, 0x100000ull * (1 + random() % 64) + random() % 4096, permissions, static_cast<std::uint32_t>(random() % 3)});
        }
        std::vector<ShadowRedirect> redirects;
        for (const auto& [begin, end] : Intervals(random, Limit, 10)) redirects.push_back({begin, end, 0x80000000ull + 0x10000ull * (random() % 256)});
        const auto result = ApplyShadowRedirects(table, redirects);
        for (std::size_t i = 0; i < result.size(); ++i) {
            Require(result[i].begin < result[i].end, "an empty range was emitted");
            if (i != 0) Require(result[i - 1].end <= result[i].begin, "ranges overlap or do not ascend");
        }
        for (std::uint64_t address = 0; address < Limit + 64; ++address) {
            Require(Lookup(result, address) == Expected(table, redirects, address), "round " + std::to_string(round) + ": address " + std::to_string(address) + " maps wrongly");
        }
        for (std::size_t i = 0; i < result.size(); ++i) {
            const auto original = Lookup(table, result[i].begin);
            Require(original.has_value() && result[i].reserved == [&] {
                for (const auto& range : table) {
                    if (result[i].begin >= range.begin && result[i].begin < range.end) return range.reserved;
                }
                return std::uint32_t{0xffffffffu};
            }(), "a split range lost its reserved field");
        }
    }
}

void NothingRedirected() {
    const std::vector<Range> table{{0, 100, 0x1000, ShaderRecompiler::BdaAbi::Read, 0}, {200, 300, 0x5000, ShaderRecompiler::BdaAbi::Read | ShaderRecompiler::BdaAbi::Write, 0}};
    const auto result = ApplyShadowRedirects(table, {});
    Require(result.size() == table.size() && result[0].begin == 0 && result[1].deviceAddress == 0x5000, "a table without redirects changed");
}

void WritableKept() {
    const std::vector<Range> table{{0, 100, 0x1000, ShaderRecompiler::BdaAbi::Read | ShaderRecompiler::BdaAbi::Write, 0}};
    const std::vector<ShadowRedirect> redirects{{10, 20, 0x9000}};
    const auto result = ApplyShadowRedirects(table, redirects);
    Require(result.size() == 1 && result[0].deviceAddress == 0x1000, "a writable range was redirected");
}

void SpanningRedirect() {
    const std::vector<Range> table{{0, 100, 0x1000, ShaderRecompiler::BdaAbi::Read, 0}, {100, 200, 0x8000, ShaderRecompiler::BdaAbi::Read, 0}};
    const std::vector<ShadowRedirect> redirects{{50, 150, 0x20000}};
    const auto result = ApplyShadowRedirects(table, redirects);
    Require(result.size() == 4, "a redirect over two ranges did not split both");
    Require(result[1].begin == 50 && result[1].end == 100 && result[1].deviceAddress == 0x20000, "the first half of the redirect is wrong");
    Require(result[2].begin == 100 && result[2].end == 150 && result[2].deviceAddress == 0x20000 + 50, "the second half of the redirect is wrong");
}

}

int main() {
    try {
        NothingRedirected();
        WritableKept();
        SpanningRedirect();
        Randomized();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "shadow redirect table tests passed\n";
    return 0;
}
