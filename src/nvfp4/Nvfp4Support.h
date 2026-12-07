#pragma once
// Shared GPU buffers, weight uploads and NVAPI hook plumbing.
// Each model loader keeps its own state and owns any retained uploads.
#include <windows.h>

#include <d3d12.h>
#include <dxgi.h> // nvapi.h also declares swap-chain entry points.
#include <nvapi.h>
#include <wrl/client.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace nvfp4 {

inline void Check(HRESULT result, const char* what) {
    if (FAILED(result)) throw std::runtime_error(std::string(what) + " failed: D3D12 status " + std::to_string(unsigned(result)));
}

inline void NvCheck(NvAPI_Status result, std::string_view what) {
    if (result != NVAPI_OK) throw std::runtime_error(std::string(what) + " failed: NVAPI status " + std::to_string(result));
}

// Compatibility is checked against the evaluation's actual launches and parameter layouts.
inline bool RuntimeLoaded() { return GetModuleHandleW(L"nvngx_dlssnr.dll") != nullptr; }

inline std::vector<unsigned char> ReadAsset(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("missing NVFP4 asset " + path.string());
    std::vector<unsigned char> bytes(size_t(file.tellg()));
    file.seekg(0);
    if (bytes.empty() || !file.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size())))
        throw std::runtime_error("cannot read NVFP4 asset " + path.string());
    return bytes;
}

inline Microsoft::WRL::ComPtr<ID3D12Resource> CreateBuffer(ID3D12Device* device, uint64_t bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes; desc.Height = 1; desc.DepthOrArraySize = 1; desc.MipLevels = 1; desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (heap == D3D12_HEAP_TYPE_DEFAULT) desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    D3D12_HEAP_PROPERTIES properties{};
    properties.Type = heap;
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    Check(device->CreateCommittedResource(&properties, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource)), "NVFP4 buffer allocation");
    return resource;
}

struct Buffer {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    uint64_t bytes = 0;
    uint64_t Address() const { return resource->GetGPUVirtualAddress(); }
};

inline void UavBarrier(ID3D12GraphicsCommandList* commands) noexcept {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    commands->ResourceBarrier(1, &barrier);
}

// Retain everything before submission, so even a failed Signal cannot release a live copy.
template <typename Fill>
void UploadWeights(ID3D12Device* device, ID3D12Resource* destination,
                   std::vector<Microsoft::WRL::ComPtr<IUnknown>>& parked, uint64_t bytes, Fill fill) {
    using Microsoft::WRL::ComPtr;
    auto upload = CreateBuffer(device, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* mapped = nullptr;
    Check(upload->Map(0, nullptr, &mapped), "NVFP4 upload map");
    try {
        fill(static_cast<unsigned char*>(mapped));
    } catch (...) {
        upload->Unmap(0, nullptr);
        throw;
    }
    upload->Unmap(0, nullptr);
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    ComPtr<ID3D12Fence> fence;
    D3D12_COMMAND_QUEUE_DESC description{};
    description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    Check(device->CreateCommandQueue(&description, IID_PPV_ARGS(&queue)), "NVFP4 upload queue");
    Check(device->CreateCommandAllocator(description.Type, IID_PPV_ARGS(&allocator)), "NVFP4 upload allocator");
    Check(device->CreateCommandList(0, description.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&commands)), "NVFP4 upload list");
    Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "NVFP4 upload fence");
    D3D12_RESOURCE_BARRIER transition{};
    transition.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    transition.Transition = {destination, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                             D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST};
    commands->ResourceBarrier(1, &transition);
    commands->CopyBufferRegion(destination, 0, upload.Get(), 0, bytes);
    std::swap(transition.Transition.StateBefore, transition.Transition.StateAfter);
    commands->ResourceBarrier(1, &transition);
    Check(commands->Close(), "NVFP4 upload close");
    struct Retention {
        std::vector<ComPtr<IUnknown>>& objects;
        size_t first;
        bool pending = false;
        ~Retention() { if (!pending) objects.resize(first); }
    } retained{parked, parked.size()};
    parked.reserve(parked.size() + 6);
    for (IUnknown* object : {static_cast<IUnknown*>(destination), static_cast<IUnknown*>(upload.Get()),
                             static_cast<IUnknown*>(queue.Get()), static_cast<IUnknown*>(allocator.Get()),
                             static_cast<IUnknown*>(commands.Get()), static_cast<IUnknown*>(fence.Get())})
        parked.emplace_back(object);
    ID3D12CommandList* lists[] = {commands.Get()};
    queue->ExecuteCommandLists(1, lists);
    retained.pending = true;
    Check(queue->Signal(fence.Get(), 1), "NVFP4 upload signal");
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!done) throw std::runtime_error("NVFP4 upload event failed");
    const HRESULT armed = fence->SetEventOnCompletion(1, done);
    const DWORD waited = SUCCEEDED(armed) ? WaitForSingleObject(done, 20000) : WAIT_FAILED;
    CloseHandle(done);
    Check(armed, "NVFP4 upload wait");
    if (waited != WAIT_OBJECT_0) throw std::runtime_error("NVFP4 weight upload did not complete");
    retained.pending = false;
}

// Each model keeps its own next entry points in the hook chain.
struct KernelApi {
    decltype(&NvAPI_D3D12_CreateCuModule) createModule = nullptr;
    decltype(&NvAPI_D3D12_CreateCuFunction) createFunction = nullptr;
    decltype(&NvAPI_D3D12_LaunchCuKernelChain) launch = nullptr;
    decltype(&NvAPI_D3D12_DestroyCuModule) destroyModule = nullptr;
    decltype(&NvAPI_D3D12_DestroyCuFunction) destroyFunction = nullptr;
};

struct KernelDetours {
    decltype(KernelApi::createFunction) createFunction;
    decltype(KernelApi::launch) launch;
    decltype(KernelApi::destroyFunction) destroyFunction;
};

inline constexpr unsigned kCreateModule = 0xad1a677d, kCreateFunction = 0xe2436e22, kLaunch = 0x24973538,
                          kDestroyModule = 0x41c65285, kDestroyFunction = 0xdf295ea6;

template <typename State>
void* WrapKernelNvapi(State& s, unsigned id, void* original, const KernelDetours& detours) {
    if (!original) return original;
    std::lock_guard guard(s.mutex);
    switch (id) {
    // Modules need no bookkeeping: cache the driver entry points without adding a detour.
    // Function handles are tracked until their last DestroyCuFunction, since modules may be shared.
    case kCreateModule: s.createModule = reinterpret_cast<decltype(s.createModule)>(original); return original;
    case kCreateFunction: s.createFunction = reinterpret_cast<decltype(s.createFunction)>(original); return reinterpret_cast<void*>(detours.createFunction);
    case kLaunch: s.launch = reinterpret_cast<decltype(s.launch)>(original); return reinterpret_cast<void*>(detours.launch);
    case kDestroyModule: s.destroyModule = reinterpret_cast<decltype(s.destroyModule)>(original); return original;
    case kDestroyFunction: s.destroyFunction = reinterpret_cast<decltype(s.destroyFunction)>(original); return reinterpret_cast<void*>(detours.destroyFunction);
    default: return original;
    }
}

template <typename State>
NvAPI_Status DestroyTrackedFunction(State& s, ID3D12Device* device, NVDX_ObjectHandle function) {
    const auto result = s.destroyFunction(device, function);
    if (result == NVAPI_OK) {
        std::lock_guard guard(s.mutex);
        const auto found = s.targets.find(function);
        if (found != s.targets.end() && --found->second.refs == 0) s.targets.erase(found);
    }
    return result;
}

}  // namespace nvfp4
