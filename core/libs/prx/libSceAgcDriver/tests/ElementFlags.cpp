#include "Recompiler.hpp"
#include <cstddef>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using ShaderRecompiler::ElementFlags;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void RequireSame(const ElementFlags& flags, const std::vector<bool>& expected, const std::string& what) {
    Require(flags.size() == expected.size(), what + ": size differs");
    Require(flags == expected, what + ": flags differ");
    std::vector<std::size_t> set;
    flags.ForEachSet([&](std::size_t index) { set.push_back(index); });
    std::vector<std::size_t> want;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        if (expected[index]) want.push_back(index);
    }
    Require(set == want, what + ": ForEachSet differs");
}

void RandomRounds() {
    std::mt19937 random(7);
    for (int round = 0; round < 20000; ++round) {
        const auto label = "round " + std::to_string(round);
        ElementFlags flags;
        std::vector<bool> expected;
        if (random() % 3 == 0) flags.reserve(random() % 150);
        const auto count = random() % 200;
        for (std::size_t index = 0; index < count; ++index) {
            const bool flag = (random() & 1u) != 0;
            flags.push_back(flag);
            expected.push_back(flag);
        }
        for (int change = 0; change < 10 && count != 0; ++change) {
            const auto index = random() % count;
            const bool flag = (random() & 1u) != 0;
            flags[index] = flag;
            expected[index] = flag;
        }
        RequireSame(flags, expected, label + " built");
        const ElementFlags copied = flags;
        Require(copied == flags, label + ": copy differs from its source");
        RequireSame(copied, expected, label + " copied");
        ElementFlags assigned;
        for (int index = 0; index < 100; ++index) assigned.push_back((index & 1) != 0);
        assigned = flags;
        RequireSame(assigned, expected, label + " assigned over a spilled set");
        flags.clear();
        expected.clear();
        const auto refill = random() % 150;
        for (std::size_t index = 0; index < refill; ++index) {
            const bool flag = (random() & 1u) != 0;
            flags.push_back(flag);
            expected.push_back(flag);
        }
        RequireSame(flags, expected, label + " refilled after clear");
        const auto size = random() % 160;
        flags.resize(size, true);
        expected.resize(size, true);
        RequireSame(flags, expected, label + " resized");
        ElementFlags sized(static_cast<std::size_t>(random() % 150));
        const std::vector<bool> cleared(sized.size(), false);
        RequireSame(sized, cleared, label + " sized");
        const ElementFlags moved = std::move(sized);
        RequireSame(moved, cleared, label + " moved");
    }
}

void StaleTailIgnored() {
    ElementFlags left;
    ElementFlags right;
    for (int index = 0; index < 128; ++index) left.push_back(true);
    left.clear();
    for (int index = 0; index < 70; ++index) {
        left.push_back(false);
        right.push_back(false);
    }
    Require(left == right, "words past the size left by an earlier fill took part in the comparison");
    std::size_t visited = 0;
    left.ForEachSet([&](std::size_t) { ++visited; });
    Require(visited == 0, "ForEachSet visited words past the size");
}

}

int main() {
    try {
        RandomRounds();
        StaleTailIgnored();
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
    std::cout << "element flags: ok\n";
    return 0;
}
