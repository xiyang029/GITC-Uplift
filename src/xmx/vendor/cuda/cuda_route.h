#pragma once
// The tensor-core route for XeFG's ported MFG model.
//
// On an NVIDIA adapter with compute capability 7.5 (RTX 20; not the Turing parts without tensor
// cores), 8.6 (RTX 30), 8.9 (RTX 40) or 12.0 (RTX 50), each Dispatch of a
// recognized int8 conv layer program becomes a launch of the equivalent CUDA kernel
// (xefg_cuda_layers.cu) in the same D3D12 command list, through NvAPI_D3D12_LaunchCubinShader:
// no CUDA context, no second queue, no fence. The kernel reads and writes the layer's own
// descriptors (the tables XeFG bound for that Dispatch), and its output is byte-identical to the
// Intel program's (tests/xess_cuda).
//
// Recognition is exact: a pipeline state counts only when the provider image created it from a
// program whose SHA-256 is in the layer table: directly, through the wrapper of its device, or
// through a module that hooks pipeline creation in between, the provider's image then
// being a frame of a bounded stack walk above that module. A Dispatch is replaced only when its recording
// state is complete on the recording thread and every handle resolves; anything else keeps the
// Dispatch, which runs the DXIL port as before.
//
// Only the provider's own command lists are hooked: the lists its image creates (the device's
// CreateCommandList/CreateCommandList1) get their first Reset there and the hooks go into the table
// each list then keeps. Agility SDK runtimes give every list its own table on that Reset; the
// runtime's shared tables, copied into every game list's, are not written.
#include <Windows.h>
#include <d3d12.h>
#include <cstdint>
#include <span>
#include <string>

namespace xefg_cuda
{
using LogFunction = void (*)(const char* stage, const std::string& fields) noexcept;
void SetLog(LogFunction log) noexcept;
enum class State : uint32_t { NotAttempted = 0, Active = 1, Unavailable = 2 };

// Before the provider creates its pipeline states and command lists (its first context), under the
// caller's lock.
// providerModule: the libxess_fg image whose CreateComputePipelineState calls are recognized.
// fatbin: the kernels (embedded RCDATA, verified by the caller). Idempotent on the same device;
// a later different device is refused (its contexts keep the DXIL port). A device another module
// wraps (ReShade, Streamline, Special K) is resolved to the runtime's device under it; the route then
// works on that device's own lists and tables, which the wrapper forwards the provider's calls to, and
// never writes the wrapper's. A wrapper it cannot see through is refused ("wrapped_device").
bool Install(ID3D12Device* device, HMODULE providerModule, std::span<const unsigned char> fatbin,
    std::string& reason) noexcept;

struct ListState
{
    uint8_t layer{};
    ID3D12DescriptorHeap* heap{};
    D3D12_GPU_DESCRIPTOR_HANDLE tables[2]{};
    uint32_t tableMask{};
    uint32_t constants[12]{};
    uint32_t constantMask{};
};

struct Counters
{
    uint32_t layers{};        // recognized pipeline states
    uint64_t launches{}, fallbacks{};
};

struct Status
{
    State state{};
    int major{}, minor{};
    Counters counters;
    std::string reason;
};
Status Snapshot() noexcept;
// Keep the previous counters when the route lock is busy.
void RefreshCounters(Counters& out) noexcept;
// The architecture gate (tests): compute capability major.minor of the adapter and its CUDA device name.
bool SupportedArchitecture(int major, int minor, const std::string& name) noexcept;

}
