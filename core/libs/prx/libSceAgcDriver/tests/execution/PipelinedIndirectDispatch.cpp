#include "prx/libSceAgcDriver/Execution/include/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver/Draw/DrawPipeline.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libSceAgcDriver/Submit/include/Dcb.hpp"
#include "prx/libc/include/GuestAllocations.hpp"
#include "VulkanTestDevice.hpp"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using AgcDriver::DriverDetail::DrawPipeline;

constexpr std::uint32_t Lanes = 32;
constexpr std::uint32_t BufferBytes = Lanes * 4u;
constexpr std::size_t BlockBytes = 65536;

alignas(256) constexpr std::array<std::uint32_t, 8> Code{0x34020082u, 0xe0301000u, 0x80000201u, 0xbf8c3f70u, 0x4a060481u, 0xe0701000u, 0x80010301u, 0xbf810000u};

std::uint32_t* Input = nullptr;
std::uint32_t* Output = nullptr;
std::uint32_t* Scratch = nullptr;
std::uint32_t* Arguments = nullptr;

void check(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error("pipelined indirect dispatch: " + what);
}

std::uint32_t* NewBlock() {
#ifdef _WIN32
    auto* block = static_cast<std::uint32_t*>(VirtualAlloc(nullptr, BlockBytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
#else
    auto* block = static_cast<std::uint32_t*>(std::aligned_alloc(BlockBytes, BlockBytes));
#endif
    check(block != nullptr, "cannot allocate a guest block");
    std::memset(block, 0, BlockBytes);
    GuestAllocations::Mutation().Add(block, BlockBytes, true, true, false);
    return block;
}

template <typename Ready>
void WaitUntil(Ready ready, const std::string& what) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!ready()) {
        check(std::chrono::steady_clock::now() < deadline, "timed out waiting for " + what);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

std::array<std::uint32_t, 4> BufferDescriptor(const void* data, std::uint32_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(data);
    return {static_cast<std::uint32_t>(address), static_cast<std::uint32_t>((address >> 32u) & 0xffffu), bytes, 0x31016facu};
}

void Fill(std::vector<std::uint32_t>& words, std::uint32_t value, const void* destination, std::uint32_t bytes) {
    const auto address = reinterpret_cast<std::uintptr_t>(destination);
    words.insert(words.end(), {0xc0055000u, 2u << 29u, value, 0u, static_cast<std::uint32_t>(address), static_cast<std::uint32_t>(address >> 32u), bytes});
}

void IndirectDispatch(std::vector<std::uint32_t>& words) {
    const auto codeAddress = reinterpret_cast<std::uintptr_t>(Code.data());
    const auto input = BufferDescriptor(Input, BufferBytes);
    const auto output = BufferDescriptor(Output, BufferBytes);
    const auto arguments = reinterpret_cast<std::uintptr_t>(Arguments);
    words.insert(words.end(), {
        0xc0027600u, 0x20cu, static_cast<std::uint32_t>(codeAddress >> 8u), static_cast<std::uint32_t>(codeAddress >> 40u),
        0xc0037600u, 0x207u, Lanes, 1u, 1u,
        0xc0017600u, 0x213u, 8u << 1u,
        0xc0087600u, 0x240u, input[0], input[1], input[2], input[3], output[0], output[1], output[2], output[3],
        0xc0021600u, static_cast<std::uint32_t>(arguments), static_cast<std::uint32_t>(arguments >> 32u), 0x8041u,
    });
}

void Submit(std::vector<std::uint32_t>& words) {
    Packet packet{words.data(), static_cast<std::uint32_t>(words.size()), 0, {}};
    check(sceAgcDriverSubmitDcb(&packet) == 0, "submission failed");
}

std::uint64_t DrainRequests() {
    std::uint64_t total = 0;
    for (std::size_t reason = 0; reason < static_cast<std::size_t>(DrawPipeline::DrainReason::Count); ++reason) total += DrawPipeline::DrainRequestsByReason(static_cast<DrawPipeline::DrainReason>(reason));
    return total;
}

struct Handling {
    std::uint64_t drains = 0;
    bool queued = false;
};

Handling SubmitBehindHeldCommitter(std::vector<std::uint32_t>& words, const std::string& what) {
    WaitUntil([] { return DrawPipeline::QueuedItems() == 0; }, "the pipeline to empty before " + what);
    const auto released = std::make_shared<std::atomic<bool>>(false);
    struct Release {
        std::atomic<bool>& flag;
        ~Release() { flag.store(true, std::memory_order_release); }
    } release{*released};
    const auto drainsBefore = DrainRequests();
    DrawPipeline::Queue0().Enqueue([released] {
        while (!released->load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }, {});
    Submit(words);
    const auto output = reinterpret_cast<std::uintptr_t>(Output);
    Handling handling;
    WaitUntil([&] {
        handling = {DrainRequests() - drainsBefore, DrawPipeline::Queue0().Overlaps(output, BufferBytes)};
        return handling.drains != 0 || handling.queued;
    }, what + " to drain the held draw pipeline or queue behind it");
    released->store(true, std::memory_order_release);
    AgcDriverWaitIdle_nid_postfix();
    return handling;
}

void CheckOutput(std::uint32_t value, const std::string& what) {
    AgcDriver::GuestMemory::FlushGpuWrites(reinterpret_cast<std::uintptr_t>(Output), BufferBytes);
    for (std::uint32_t lane = 0; lane < Lanes; ++lane) {
        check(Output[lane] == value + 1u, what + ": lane " + std::to_string(lane) + " of the output is " + std::to_string(Output[lane]) + ", expected " + std::to_string(value + 1u));
    }
}

void SetInput(std::uint32_t value) {
    for (std::uint32_t lane = 0; lane < Lanes; ++lane) Input[lane] = value;
}

}

int main() {
#ifdef _WIN32
    _putenv_s("APS5_PIPELINED_DRAWS", "1");
#else
    setenv("APS5_PIPELINED_DRAWS", "1", 1);
#endif
    try {
        {
            const auto probe = OpenVulkanTestDevice();
            if (!probe) return VulkanTestSkipped;
        }
        const bool pipelinedIndirect = std::getenv("APS5_NO_PIPELINE_INDIRECT_DISPATCH") == nullptr;
        Shader shader{};
        shader.file_header = 0x34333231;
        shader.version = 0x18;
        shader.header_size = sizeof(Shader);
        shader.shader_size = sizeof(Code);
        shader.code = Code.data();
        AgcDriverRegisterShader_nid_postfix(&shader);
        Input = NewBlock();
        Output = NewBlock();
        Scratch = NewBlock();
        Arguments = NewBlock();
        Arguments[0] = 1;
        Arguments[1] = 1;
        Arguments[2] = 1;

        for (std::uint32_t round = 0; round < 2; ++round) {
            const auto value = 0x1000u + round;
            SetInput(value);
            std::vector<std::uint32_t> words;
            IndirectDispatch(words);
            Submit(words);
            AgcDriverWaitIdle_nid_postfix();
            CheckOutput(value, "warm-up round " + std::to_string(round));
        }

        const std::array<std::uint32_t, 3> values{0x0a0b0c0du, 0x11112222u, 0x33334444u};
        for (std::size_t round = 0; round < values.size(); ++round) {
            const auto value = values[round];
            SetInput(value);
            std::vector<std::uint32_t> words;
            Fill(words, value, Scratch, BufferBytes);
            IndirectDispatch(words);
            const auto handling = SubmitBehindHeldCommitter(words, "an indirect dispatch whose arguments nothing queued writes");
            CheckOutput(value, "clear round " + std::to_string(round));
            std::printf("pipelined indirect dispatch: clear round %zu, %llu drains, %s\n", round, static_cast<unsigned long long>(handling.drains), handling.queued ? "queued" : "not queued");
            if (pipelinedIndirect) check(handling.queued && handling.drains == 0, "an indirect dispatch whose arguments and reads nothing queued writes drained the pipeline instead of queueing behind it");
            else check(handling.drains != 0 && !handling.queued, "an indirect dispatch was queued behind the pipeline while APS5_NO_PIPELINE_INDIRECT_DISPATCH is set");
        }

        for (std::size_t round = 0; round < 2; ++round) {
            const auto value = 0x5a5a0000u + static_cast<std::uint32_t>(round);
            SetInput(value);
            Arguments[0] = 0;
            Arguments[1] = 0;
            Arguments[2] = 0;
            std::vector<std::uint32_t> words;
            Fill(words, 1u, Arguments, 12u);
            IndirectDispatch(words);
            const auto handling = SubmitBehindHeldCommitter(words, "an indirect dispatch whose arguments a queued fill writes");
            CheckOutput(value, "queued argument writer round " + std::to_string(round));
            std::printf("pipelined indirect dispatch: queued argument writer round %zu, %llu drains, %s\n", round, static_cast<unsigned long long>(handling.drains), handling.queued ? "queued" : "not queued");
            check(handling.drains != 0 && !handling.queued, "an indirect dispatch whose arguments a queued fill writes was queued instead of draining the pipeline");
        }

        std::cout << "pipelined indirect dispatch test passed\n";
        AgcDriverShutdown_nid_postfix();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        try {
            AgcDriverShutdown_nid_postfix();
        } catch (const std::exception& shutdownError) {
            std::cerr << shutdownError.what() << '\n';
        }
        return 1;
    }
}
