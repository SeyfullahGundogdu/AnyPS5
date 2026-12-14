#include "prx/libSceAgcDriver/Execution/include/ThreadPriority.hpp"
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>

#ifdef __linux__
#include <sys/resource.h>
#endif

namespace {

using namespace AgcDriver;

constexpr std::uint64_t Unlimited = std::numeric_limits<std::uint64_t>::max();
constexpr RtkitLimits Rtkit{20, 200000};

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void ParseTests() {
#ifdef __linux__
    constexpr auto Default = ThreadPriorityMode::Auto;
#else
    constexpr auto Default = ThreadPriorityMode::Off;
#endif
    for (const char* text : {static_cast<const char*>(nullptr), ""}) Require(ParseThreadPriorityMode(text) == Default, std::string("APS5_THREAD_PRIORITY=") + (text == nullptr ? "(unset)" : text) + " must pick the platform default");
    Require(ParseThreadPriorityMode("off") == ThreadPriorityMode::Off, "APS5_THREAD_PRIORITY=off must leave priorities alone");
    Require(ParseThreadPriorityMode("auto") == ThreadPriorityMode::Auto, "APS5_THREAD_PRIORITY=auto must raise what it can without failing");
    Require(ParseThreadPriorityMode("rt") == ThreadPriorityMode::Realtime, "APS5_THREAD_PRIORITY=rt must ask for real-time priority");
    Require(ParseThreadPriorityMode("high") == ThreadPriorityMode::High, "APS5_THREAD_PRIORITY=high must ask for a nice level");
    for (const char* text : {"hgih", "HIGH", "realtime", "on", "1", "0", " high"}) {
        bool threw = false;
        try {
            static_cast<void>(ParseThreadPriorityMode(text));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        Require(threw, std::string("APS5_THREAD_PRIORITY=") + text + " must be rejected");
    }
}

void ExpectNice(const NicePlan& plan, int expected, bool rtkit, const std::string& what) {
    Require(plan.refusal.empty(), what + " must be granted, got: " + plan.refusal);
    Require(plan.nice == expected, what + " asked for nice " + std::to_string(plan.nice) + ", expected " + std::to_string(expected));
    Require(plan.rtkit == rtkit, what + (rtkit ? " must ask rtkit" : " must set the nice level itself"));
}

void NiceTests() {
    ExpectNice(PlanNice(0, 20, -15, std::nullopt), -10, true, "a process at nice 0 without RLIMIT_NICE");
    ExpectNice(PlanNice(0, -20, -15, std::nullopt), -10, false, "a process at nice 0 with an unlimited RLIMIT_NICE");
    ExpectNice(PlanNice(-4, -11, -15, std::nullopt), -11, false, "a process at nice -4 whose RLIMIT_NICE grants seven levels");
    ExpectNice(PlanNice(-8, -11, -15, std::nullopt), -15, true, "a process at nice -8 whose RLIMIT_NICE grants three levels");
    ExpectNice(PlanNice(-8, -11, std::nullopt, std::nullopt), -11, false, "a process at nice -8 without rtkit");
    ExpectNice(PlanNice(-12, -11, -15, std::nullopt), -15, true, "a process at nice -12 under rtkit's -15 floor");
    ExpectNice(PlanNice(5, 20, -15, std::nullopt), -5, true, "a process at nice 5");
    ExpectNice(PlanNice(-30, -20, -15, std::nullopt), -20, false, "a process nice below the kernel range");
    ExpectNice(PlanNice(-8, -11, -15, -10), -10, false, "an explicit APS5_THREAD_NICE that RLIMIT_NICE grants");
    ExpectNice(PlanNice(0, 20, -15, -10), -10, true, "an explicit APS5_THREAD_NICE beyond RLIMIT_NICE");
    ExpectNice(PlanNice(0, 20, -15, -25), -20, true, "an explicit APS5_THREAD_NICE below the kernel range");
    ExpectNice(PlanNice(0, 20, -15, 30), 19, true, "an explicit APS5_THREAD_NICE above the kernel range");
    for (const auto& [process, direct, rtkit] : {std::tuple{0, 20, std::optional<int>{}}, std::tuple{-15, -11, std::optional<int>{-15}}, std::tuple{5, 20, std::optional<int>{}}}) {
        const auto plan = PlanNice(process, direct, rtkit, std::nullopt);
        Require(!plan.refusal.empty() && plan.nice == process, "a process at nice " + std::to_string(process) + " with nothing above it grantable must refuse");
    }
}

void ExpectRefused(const RealtimePlan& plan, const std::string& what) {
    Require(!plan.refusal.empty() && !plan.limit.has_value(), what + " must refuse real-time priority without touching RLIMIT_RTTIME");
}

void ExpectLimit(const RealtimePlan& plan, RttimeLimit expected, const std::string& what) {
    Require(plan.refusal.empty() && plan.limit.has_value(), what + " must set RLIMIT_RTTIME");
    Require(*plan.limit == expected, what + " set RLIMIT_RTTIME to soft " + std::to_string(plan.limit->soft) + " hard " + std::to_string(plan.limit->hard) + ", expected soft " + std::to_string(expected.soft) + " hard " + std::to_string(expected.hard));
}

void PlanTests() {
    ExpectRefused(PlanRealtime(10, std::nullopt, {Unlimited, Unlimited}, 200000), "an unreachable rtkit");
    ExpectRefused(PlanRealtime(10, std::nullopt, {30000, 150000}, 200000), "an unreachable rtkit");
    ExpectRefused(PlanRealtime(21, Rtkit, {Unlimited, Unlimited}, 200000), "a priority above rtkit's MaxRealtimePriority");
    ExpectRefused(PlanRealtime(10, RtkitLimits{20, 0}, {Unlimited, Unlimited}, 200000), "rtkit without an RTTimeUSecMax");
    ExpectLimit(PlanRealtime(20, Rtkit, {Unlimited, Unlimited}, 200000), {100000, 200000}, "an unlimited hard limit");
    ExpectLimit(PlanRealtime(10, Rtkit, {100000, Unlimited}, 200000), {100000, 200000}, "a lowered soft limit under an unlimited hard limit");
    ExpectLimit(PlanRealtime(10, Rtkit, {Unlimited, Unlimited}, 500000), {100000, 200000}, "APS5_THREAD_RTTIME_US above RTTimeUSecMax");
    ExpectLimit(PlanRealtime(10, Rtkit, {Unlimited, Unlimited}, 100000), {50000, 100000}, "APS5_THREAD_RTTIME_US below RTTimeUSecMax");
    ExpectLimit(PlanRealtime(10, Rtkit, {150000, 150000}, 200000), {75000, 150000}, "a hard limit rtkit accepts with a soft limit above half of it");
    const auto kept = PlanRealtime(10, Rtkit, {30000, 150000}, 200000);
    Require(kept.refusal.empty() && !kept.limit.has_value(), "limits rtkit already accepts must be left alone");
}

void WithoutDirectNice() {
#ifdef __linux__
    const rlimit none{0, 0};
    Require(setrlimit(RLIMIT_NICE, &none) == 0, "RLIMIT_NICE could not be lowered");
#endif
}

void ToleratedTest() {
    WithoutDirectNice();
    RaiseWorkerThreadPriority("test");
    std::cout << "tolerated\n";
}

void RefusalTest() {
    WithoutDirectNice();
    bool threw = false;
    try {
        RaiseWorkerThreadPriority("test");
    } catch (const std::runtime_error& error) {
        threw = true;
        std::cout << "refused: " << error.what() << '\n';
    }
    Require(threw, "a refused priority request must throw");
}

}

int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string(argv[1]) == "refused") {
            RefusalTest();
            return 0;
        }
        if (argc > 1 && std::string(argv[1]) == "tolerated") {
            ToleratedTest();
            return 0;
        }
        ParseTests();
        NiceTests();
        PlanTests();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
