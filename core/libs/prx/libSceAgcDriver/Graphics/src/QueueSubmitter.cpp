#include "prx/libSceAgcDriver/Graphics/include/QueueSubmitter.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver/Queues/WorkerAffinity.hpp"
#include "prx/libSceAgcDriver/Execution/include/ThreadPriority.hpp"
#include "prx/libc/include/HostThread.hpp"
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <exception>
#include <mutex>

namespace AgcDriver::Graphics::QueueSubmitter {
namespace {

struct State {
    std::mutex mutex;
    std::condition_variable work;
    std::condition_variable idle;
    std::deque<Job> jobs;
    bool busy = false;
    bool started = false;
    unsigned waiters = 0;
    std::atomic<std::uint64_t> pending{0};
    std::atomic<std::uint64_t> submitted{0};
};

State& Shared() {
    static auto* state = new State();
    return *state;
}

void submit(const Job& job) {
    VkSubmitInfo submission{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submission.commandBufferCount = 1;
    submission.pCommandBuffers = &job.commands;
    VkTimelineSemaphoreSubmitInfoKHR timelineInfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO_KHR};
    if (job.wait != VK_NULL_HANDLE) {
        submission.waitSemaphoreCount = 1;
        submission.pWaitSemaphores = &job.wait;
        submission.pWaitDstStageMask = &job.waitStage;
        timelineInfo.waitSemaphoreValueCount = 1;
        timelineInfo.pWaitSemaphoreValues = &job.waitValue;
    }
    if (job.signal != VK_NULL_HANDLE) {
        submission.signalSemaphoreCount = 1;
        submission.pSignalSemaphores = &job.signal;
        timelineInfo.signalSemaphoreValueCount = 1;
        timelineInfo.pSignalSemaphoreValues = &job.signalValue;
    }
    if (job.wait != VK_NULL_HANDLE || job.signal != VK_NULL_HANDLE) submission.pNext = &timelineInfo;
    const auto result = job.submit(job.queue, 1, &submission, job.fence);
    if (result != VK_SUCCESS) {
        std::fprintf(stderr, "[agc] vkQueueSubmit recorder on the submit thread failed: Vulkan result %d\n", static_cast<int>(result));
        std::terminate();
    }
}

void run(State& state) {
    DriverDetail::NameDriverThread("queue-submit");
    RaiseWorkerThreadPriority("queue submit");
    std::unique_lock lock(state.mutex);
    for (;;) {
        state.work.wait(lock, [&] { return !state.jobs.empty(); });
        const auto job = state.jobs.front();
        state.jobs.pop_front();
        state.busy = true;
        lock.unlock();
        submit(job);
        lock.lock();
        state.busy = false;
        state.submitted.fetch_add(1, std::memory_order_relaxed);
        state.pending.fetch_sub(1, std::memory_order_release);
        if (state.jobs.empty() && state.waiters != 0) state.idle.notify_all();
    }
}

}

bool Enabled() {
    static const bool enabled = std::getenv("APS5_ASYNC_SUBMIT") != nullptr;
    return enabled;
}

void Enqueue(const Job& job) {
    auto& state = Shared();
    {
        std::lock_guard lock(state.mutex);
        if (!state.started) {
            state.started = true;
            Libc::StartHostThread([&state] { run(state); }).detach();
        }
        state.jobs.push_back(job);
        state.pending.fetch_add(1, std::memory_order_release);
    }
    state.work.notify_one();
}

void Drain() {
    auto& state = Shared();
    if (state.pending.load(std::memory_order_acquire) == 0) return;
    std::unique_lock lock(state.mutex);
    ++state.waiters;
    state.idle.wait(lock, [&] { return state.jobs.empty() && !state.busy; });
    --state.waiters;
}

std::uint64_t Submitted() {
    return Shared().submitted.load(std::memory_order_relaxed);
}

}
