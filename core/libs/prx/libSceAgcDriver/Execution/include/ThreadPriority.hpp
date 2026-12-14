#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_THREADPRIORITY_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_THREADPRIORITY_HPP

#include <cstdint>
#include <optional>
#include <string>

namespace AgcDriver {

enum class ThreadPriorityMode { Off, Auto, High, Realtime };

struct RttimeLimit {
    std::uint64_t soft = 0;
    std::uint64_t hard = 0;
    bool operator==(const RttimeLimit&) const = default;
};

struct RtkitLimits {
    std::int64_t maxPriority = 0;
    std::int64_t maxRttimeUs = 0;
};

struct RealtimePlan {
    std::string refusal;
    std::optional<RttimeLimit> limit;
};

struct NicePlan {
    int nice = 0;
    bool rtkit = false;
    std::string refusal;
};

ThreadPriorityMode ParseThreadPriorityMode(const char* text);
NicePlan PlanNice(int processNice, int directFloor, std::optional<int> rtkitFloor, std::optional<int> requested);
RealtimePlan PlanRealtime(std::uint32_t priority, const std::optional<RtkitLimits>& rtkit, RttimeLimit current, std::uint64_t requestedUs);
void RaiseWorkerThreadPriority(const char* role);
void TryRaiseThreadPriority(const char* role);

}

#endif
