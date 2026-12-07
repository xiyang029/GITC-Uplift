#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace xefg_cuda::native
{
// Device interfaces live in image tables. Command lists may instead use Agility's private tables.
inline bool PinInterface(IUnknown* object) noexcept
{
    if (!object) return false;
    auto** table = *reinterpret_cast<void***>(object);
    MEMORY_BASIC_INFORMATION memory{};
    constexpr size_t bytes = 3 * sizeof(void*);
    if (!table || reinterpret_cast<uintptr_t>(table) % alignof(void*)
        || VirtualQuery(table, &memory, sizeof(memory)) != sizeof(memory)
        || memory.State != MEM_COMMIT || memory.Type != MEM_IMAGE || memory.RegionSize < bytes
        || reinterpret_cast<uintptr_t>(table) - reinterpret_cast<uintptr_t>(memory.BaseAddress) > memory.RegionSize - bytes
        || (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS | PAGE_EXECUTE | PAGE_EXECUTE_READ
            | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    HMODULE owner{};
    constexpr DWORD pin = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN;
    if (!GetModuleHandleExW(pin, reinterpret_cast<LPCWSTR>(table), &owner)) return false;
    for (size_t i = 0; i < 3; ++i)
    {
        if (!GetModuleHandleExW(pin, reinterpret_cast<LPCWSTR>(table[i]), &owner)
            || VirtualQuery(table[i], &memory, sizeof(memory)) != sizeof(memory)
            || memory.State != MEM_COMMIT || memory.Type != MEM_IMAGE || memory.AllocationBase != owner
            || (memory.Protect & (PAGE_GUARD | PAGE_NOACCESS))
            || !(memory.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
    }
    return true;
}

// ReShade 6.8.0 IUnwrappedObject and Streamline's base interface. Successful queries own an AddRef.
inline constexpr GUID kUnwrappedObject = {0x7f2c9a11,0x3b4e,0x4d6a,{0x81,0x2f,0x5e,0x9c,0xd3,0x7a,0x1b,0x42}};
inline constexpr GUID kBaseInterface = {0xadec44e2,0x61f0,0x45c3,{0xad,0x9f,0x1b,0x37,0x37,0x92,0x84,0xff}};

// Resolve public COM contracts with bounded cycle checks. A terminal interface still in the
// known wrapper image is refused. ReShade CPU descriptor tokens must never reach NvAPI.
template<class T>
bool Unwrap(T* input, Microsoft::WRL::ComPtr<T>& output, uintptr_t wrapperBegin = 0, uintptr_t wrapperEnd = 0) noexcept
{
    using Microsoft::WRL::ComPtr;
    output.Reset();
    ComPtr<IUnknown> current = input;
    std::array<ComPtr<IUnknown>, 4> identities;
    for (size_t i = 0; current && i < identities.size(); ++i)
    {
        if constexpr (std::is_same_v<T, ID3D12Device>)
            if (!PinInterface(current.Get())) return false;
        if (FAILED(current.As(&identities[i])) || !identities[i]) return false;
        for (size_t j = 0; j < i; ++j) if (identities[i] == identities[j]) return false;
        ComPtr<IUnknown> base;
        HRESULT hr = current->QueryInterface(kUnwrappedObject, reinterpret_cast<void**>(base.GetAddressOf()));
        if (hr == E_NOINTERFACE && !base)
            hr = current->QueryInterface(kBaseInterface, reinterpret_cast<void**>(base.GetAddressOf()));
        if (hr == E_NOINTERFACE && !base)
        {
            if (FAILED(current.As(&output)) || !output) return false;
            const auto table = reinterpret_cast<uintptr_t>(*reinterpret_cast<void***>(output.Get()));
            if (table >= wrapperBegin && table < wrapperEnd) { output.Reset(); return false; }
            return true;
        }
        if (hr != S_OK || !base) return false;
        current = std::move(base);
    }
    return false;
}
}
