#include "prx/libSceAgcDriver/Graphics/include/QueueSubmitter.hpp"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace AgcDriver::Graphics;

namespace {

int failures = 0;

void Expect(bool condition, const std::string& what) {
    if (condition) return;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
}

struct Seen {
    std::uintptr_t commands = 0;
    std::uint64_t signal = 0;
    std::thread::id thread;
};

std::mutex seenMutex;
std::vector<Seen> seen;
std::atomic<VkResult> nextResult{VK_SUCCESS};

VKAPI_ATTR VkResult VKAPI_CALL mockQueueSubmit(VkQueue, std::uint32_t, const VkSubmitInfo* submissions, VkFence) {
    std::this_thread::sleep_for(std::chrono::microseconds(50));
    Seen entry{reinterpret_cast<std::uintptr_t>(submissions->pCommandBuffers[0]), 0, std::this_thread::get_id()};
    if (submissions->pNext != nullptr) {
        const auto* timeline = static_cast<const VkTimelineSemaphoreSubmitInfoKHR*>(submissions->pNext);
        if (timeline->signalSemaphoreValueCount == 1) entry.signal = timeline->pSignalSemaphoreValues[0];
    }
    std::lock_guard lock(seenMutex);
    seen.push_back(entry);
    return nextResult.load();
}

QueueSubmitter::Job MakeJob(std::uintptr_t id) {
    QueueSubmitter::Job job;
    job.submit = mockQueueSubmit;
    job.queue = reinterpret_cast<VkQueue>(std::uintptr_t{0x10});
    job.commands = reinterpret_cast<VkCommandBuffer>(id);
    job.signal = reinterpret_cast<VkSemaphore>(std::uintptr_t{0x20});
    job.signalValue = id;
    return job;
}

std::size_t SeenCount() {
    std::lock_guard lock(seenMutex);
    return seen.size();
}

void InOrderOffThread() {
    for (std::uintptr_t id = 1; id <= 200; ++id) QueueSubmitter::Enqueue(MakeJob(id));
    QueueSubmitter::Drain();
    std::lock_guard lock(seenMutex);
    Expect(seen.size() == 200, "a drain returned after " + std::to_string(seen.size()) + " of 200 submissions");
    bool ordered = true;
    bool offThread = true;
    for (std::size_t i = 0; i < seen.size(); ++i) {
        ordered = ordered && seen[i].commands == i + 1 && seen[i].signal == i + 1;
        offThread = offThread && seen[i].thread != std::this_thread::get_id();
    }
    Expect(ordered, "submissions reached the queue out of order or with the wrong timeline value");
    Expect(offThread, "a submission ran on the enqueuing thread");
    Expect(QueueSubmitter::Submitted() == 200, "the submit thread counted " + std::to_string(QueueSubmitter::Submitted()) + " submissions");
}

void ConcurrentDrains() {
    std::atomic<bool> stop{false};
    std::vector<std::thread> drainers;
    for (int i = 0; i < 4; ++i) {
        drainers.emplace_back([&] {
            while (!stop.load()) QueueSubmitter::Drain();
        });
    }
    for (std::uintptr_t id = 201; id <= 600; ++id) {
        QueueSubmitter::Enqueue(MakeJob(id));
        if (id % 50 == 0) {
            QueueSubmitter::Drain();
            Expect(SeenCount() == id, "a drain with other drainers returned after " + std::to_string(SeenCount()) + " of " + std::to_string(id) + " submissions");
        }
    }
    stop.store(true);
    for (auto& drainer : drainers) drainer.join();
}

void FailureReachesTheNextEnqueue() {
    const auto before = SeenCount();
    nextResult.store(VK_ERROR_DEVICE_LOST);
    QueueSubmitter::Enqueue(MakeJob(1000));
    QueueSubmitter::Drain();
    nextResult.store(VK_SUCCESS);
    bool reported = false;
    try {
        QueueSubmitter::Enqueue(MakeJob(1001));
    } catch (const std::runtime_error& error) {
        reported = std::string_view(error.what()).find("vkQueueSubmit recorder") != std::string_view::npos;
    }
    QueueSubmitter::Drain();
    Expect(reported, "a failed submission on the submit thread was not reported to the next enqueue");
    Expect(SeenCount() == before + 1, "the submit thread kept submitting after a failure");
}

}

int main() {
    InOrderOffThread();
    ConcurrentDrains();
    FailureReachesTheNextEnqueue();
    if (failures != 0) return 1;
    std::puts("queue submitter order tests passed");
    return 0;
}
