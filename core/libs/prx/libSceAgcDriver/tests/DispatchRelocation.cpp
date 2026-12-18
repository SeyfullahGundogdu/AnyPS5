#include "prx/libSceAgcDriver/Execution/include/Driver/Driver.hpp"
#include "prx/libSceAgcDriver/Execution/include/Driver/Shaders/ShaderRegistry.hpp"
#include "prx/libSceAgcDriver/Execution/include/GuestMemory.hpp"
#include "prx/libc/include/Shutdown.hpp"
#include "Optimization/ResourceProgram.hpp"
#include "BdaAbi.hpp"
#include <spirv/unified1/spirv.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace AgcDriver::DriverDetail {

struct DriverTestAccess {
    static std::shared_ptr<DispatchVariant> Insert(const std::shared_ptr<const ShaderSnapshot>& shader, const ShaderRecompiler::RecompileRequest& request) {
        auto& driver = Driver::Get();
        auto memory = std::make_shared<ShaderMemory>(request.context.memory);
        std::shared_ptr<const PreparedShaderState::UserDataLink> linking;
        auto invocation = InvocationFor(*shader, 0, request, false, &linking);
        const auto forget = GuestMemory::ForgetSerial();
        const auto capture = CaptureInvocation(*memory, *shader, 0, request, invocation, &linking);
        const auto captured = memory->Regions();
        const auto result = invocation.Materialize(*capture);
        std::shared_ptr<DispatchVariant> attached;
        auto lap = std::chrono::steady_clock::now();
        auto phaseLap = lap;
        std::array<double, DriverPhaseCount> phases{};
        DispatchPhaseTiming timing{false, lap, phases, phaseLap};
        driver.insertDispatch(shader->codeAddress, 14u, false, false, shader, forget, request.context.memory, memory, captured, capture, result, {}, false, attached, timing, linking);
        return attached;
    }

    struct Found {
        std::shared_ptr<DispatchVariant> variant;
        std::shared_ptr<const ShaderRecompiler::RecompileResult> result;
        std::vector<ShaderRecompiler::MemoryRegion> captured;
        bool data = false;
    };

    static Found Lookup(const ShaderSnapshot& shader, const ShaderRecompiler::RecompileRequest& request) {
        auto& driver = Driver::Get();
        Submission submission{};
        Found found;
        std::shared_ptr<DispatchVariant> kept;
        std::shared_ptr<DispatchEntry> missed;
        std::vector<std::uint32_t> words;
        bool cached = false, validated = false, differing = false;
        auto lap = std::chrono::steady_clock::now();
        auto phaseLap = lap;
        std::array<double, DriverPhaseCount> phases{};
        DispatchPhaseTiming timing{false, lap, phases, phaseLap};
        driver.lookupDispatch(shader.codeAddress, submission, 14u, false, false, false, request.context.memory, timing, phases, found.result, kept, found.captured, words, found.data, cached, validated, missed, differing);
        if (cached) found.variant = kept;
        return found;
    }
};

}

namespace {

using namespace AgcDriver::DriverDetail;

alignas(256) constexpr std::array<std::uint32_t, 15> TableReader{
    0xf4040300u, 0xfa000000u, 0xbf8cc07fu, 0xf4080406u, 0xfa000000u, 0xbf8cc07fu, 0x7e020287u, 0x34040082u,
    0xe0701000u, 0x80040102u, 0xbf810000u, 0xbf9f0000u, 0x30306c73u, 0x00000040u, 0x00000008u};

struct Inputs {
    alignas(16) std::array<std::uint64_t, 2> table{};
    alignas(16) std::array<std::uint32_t, 4> first{};
    alignas(256) std::array<std::uint32_t, 64> gap{};
    alignas(16) std::array<std::uint32_t, 4> second{};
    alignas(256) std::array<std::uint32_t, 64> output{};
};

void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool Holds(const std::vector<ShaderRecompiler::MemoryRegion>& captured, std::uintptr_t address) {
    return std::any_of(captured.begin(), captured.end(), [&](const ShaderRecompiler::MemoryRegion& region) { return region.guestAddress <= address && address < region.guestAddress + region.bytes.size(); });
}

std::uint32_t FlatWord(const ShaderRecompiler::RecompileResult& result, std::size_t slot) {
    for (const auto& binding : result.bindings) {
        if (binding.role == ShaderRecompiler::DescriptorRole::FlattenedSrt && slot < binding.guestDescriptor.size()) return binding.guestDescriptor[slot];
    }
    return 0u;
}

void Run(const std::string& mode) {
    auto inputs = std::make_unique<Inputs>();
    const auto output = reinterpret_cast<std::uintptr_t>(inputs->output.data());
    const std::array<std::uint32_t, 4> descriptor{static_cast<std::uint32_t>(output), static_cast<std::uint32_t>(output >> 32u) & 0xffffu, static_cast<std::uint32_t>(sizeof(inputs->output)), 0x31016facu};
    inputs->first = descriptor;
    const auto first = reinterpret_cast<std::uintptr_t>(inputs->first.data());
    const auto second = reinterpret_cast<std::uintptr_t>(inputs->second.data());
    inputs->table = {first, 0u};
    const auto table = reinterpret_cast<std::uintptr_t>(inputs->table.data());
    const std::array<std::uint32_t, 8> users{static_cast<std::uint32_t>(table), static_cast<std::uint32_t>(table >> 32u), 0u, 0u, 0u, 0u, 0u, 0u};
    auto shader = std::make_shared<ShaderSnapshot>(ShaderSnapshot{reinterpret_cast<std::uintptr_t>(TableReader.data()), 0, 0, {TableReader.begin(), TableReader.end()}, {}});
    const std::array<ShaderRecompiler::MemoryRegion, 1> initial{{{shader->codeAddress, std::as_bytes(std::span(shader->code))}}};
    const ShaderRecompiler::ShaderComputeStageInfo compute{{64u, 1u, 1u}, 0u, {false, false, false}, false, 1u};
    ShaderRecompiler::RecompileRequest request{{ShaderRecompiler::ShaderStage::Compute, shader->codeAddress, shader->code, 0, {}}, {32u, 0u, std::span(users), compute, std::nullopt, std::nullopt, initial}, {}, {0u, 0u, 0u, 128u}};
    static constexpr std::array<std::uint32_t, 5> capabilities{spv::CapabilityShader, spv::CapabilityInt64, spv::CapabilityPhysicalStorageBufferAddresses, spv::CapabilityStorageBuffer8BitAccess, spv::CapabilityClipDistance};
    static constexpr std::array<std::string_view, 2> extensions{"SPV_KHR_physical_storage_buffer", "SPV_KHR_8bit_storage"};
    request.target.bdaAbiVersion = ShaderRecompiler::BdaAbi::Version;
    request.target.supportedCapabilities = capabilities;
    request.target.supportedExtensions = extensions;
    request.target.vulkanVersion = 0x00401000u;
    request.target.spirvVersion = 0x00010300u;
    request.target.subgroupSize = 32u;

    const auto original = DriverTestAccess::Insert(shader, request);
    Require(original != nullptr, "the table reader was not cached");
    const bool relocating = std::getenv("APS5_NO_DISPATCH_RELOCATION") == nullptr;
    Require(relocating ? original->pointers.size() == 1u : original->pointers.empty(), "the table pointer is not the variant's one pointer link");
    Require(DriverTestAccess::Lookup(*shader, request).variant == original, "an unchanged table missed the dispatch cache");

    inputs->second = descriptor;
    inputs->table[0] = second;
    AgcDriver::GuestMemory::BumpCollectEpoch();
    const auto moved = DriverTestAccess::Lookup(*shader, request);
    if (!relocating) {
        Require(moved.variant == nullptr, "a moved descriptor hit with relocation disabled");
        return;
    }
    Require(moved.variant == original, "a descriptor moved to an equal copy missed the dispatch cache");
    Require(moved.data && moved.result != nullptr, "the relocated hit did not patch the result");
    Require(Holds(moved.captured, second) && !Holds(moved.captured, first), "the relocated hit did not capture the moved descriptor");
    const auto& link = original->pointers.front();
    Require(link.slot != PointerLink::NoSlot && FlatWord(*moved.result, link.slot) == static_cast<std::uint32_t>(second), "the relocated result does not carry the moved pointer");
    Require(FlatWord(*original->compiled, link.slot) == static_cast<std::uint32_t>(first), "relocation changed the cached result");

    if (mode == "changed") {
        inputs->second[2] = 16u;
        AgcDriver::GuestMemory::BumpCollectEpoch();
        Require(DriverTestAccess::Lookup(*shader, request).variant == nullptr, "a moved descriptor with a changed field reused the cached dispatch");
    } else if (mode == "unaligned") {
        std::copy(descriptor.begin(), descriptor.end(), inputs->gap.begin() + 1u);
        inputs->table[0] = reinterpret_cast<std::uintptr_t>(inputs->gap.data() + 1u) - 2u;
        AgcDriver::GuestMemory::BumpCollectEpoch();
        Require(DriverTestAccess::Lookup(*shader, request).variant == nullptr, "a pointer moved by an unaligned distance reused the cached dispatch");
    } else if (mode == "back") {
        inputs->table[0] = first;
        AgcDriver::GuestMemory::BumpCollectEpoch();
        Require(DriverTestAccess::Lookup(*shader, request).variant == original, "the pointer moved back missed the dispatch cache");
    }
}

}

int main(int argc, char** argv) {
    try {
        Require(argc == 2, "expected a dispatch relocation case");
        Run(argv[1]);
        LibcRunShutdown_nid_postfix();
        std::puts("dispatch relocation tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        try { LibcRunShutdown_nid_postfix(); } catch (...) {}
        return 1;
    }
}
