#include <iostream>
#include <stdexcept>
#include <d3d12sdklayers.h>
#include "bridge/d3d12_side.hpp"
// Fault injection into the actual layer boundaries without loading NVIDIA's NR runtime or CUDA kernels.
#include "nvfp4/NrFp8.cpp"
#include "nvfp4/NrFfnV2.cpp"
#include "nvfp4/NrNet4.cpp"
#include "nvfp4/NrSwin4.cpp"
#include "nvfp4/NrNvfp4.cpp"

namespace {
void Check(bool yes, const char* why) { if (!yes) throw std::runtime_error(why); }
void Hr(HRESULT result) { if (FAILED(result)) throw std::runtime_error("D3D12 test setup failed"); }
unsigned launches = 0;
NvAPI_Status launchResult = NVAPI_OK;
uint64_t lastRecord = 0;
NvAPI_Status __cdecl Driver(ID3D12GraphicsCommandList*, const NVAPI_CU_KERNEL_LAUNCH_PARAMS* kernels, NvU32 count) {
    ++launches;
    if (kernels && count == 1 && kernels->pParams && kernels->paramSize == 16)
        memcpy(&lastRecord, static_cast<const unsigned char*>(kernels->pParams) + 8, sizeof(lastRecord));
    return launchResult;
}
using LaunchFn = decltype(&NvAPI_D3D12_LaunchCuKernelChain);
LaunchFn InstallDriver() {
    return reinterpret_cast<LaunchFn>(DlssNr::Nvfp4::WrapNvapi(0x24973538u, reinterpret_cast<void*>(&Driver)));
}
NVDX_ObjectHandle Handle(uintptr_t n) { return reinterpret_cast<NVDX_ObjectHandle>(n); }
void Manifest(const std::filesystem::path& folder, unsigned set, bool valid) {
    std::filesystem::create_directories(folder);
    const auto stem = folder / ("fp8_set" + std::to_string(set));
    std::ofstream bin(stem.string() + ".bin", std::ios::binary);
    const std::array<char, 512> bytes{};
    bin.write(bytes.data(), bytes.size());
    std::ofstream txt(stem.string() + ".txt");
    txt << (valid ? "evaluation 3\nlaunch 1 name expected params 16 record 8 offset 0 bytes 512\n" : "evaluation 0\n");
    Check(bool(bin) && bool(txt), "could not write FP8 fixtures");
}

void AssetIsolation(const std::filesystem::path& root, ID3D12GraphicsCommandList* commands) {
    const auto assets = root / "fp8";
    Manifest(assets, 5, true);
    Manifest(assets, 6, false);
    DlssNr::Nvfp4::Configure(true, root);
    std::string why;
    Check(NrFp8::SetComplete(5, &why), "bad set disabled a healthy FP8 set");
    Check(!NrFp8::SetComplete(6, &why) && why.find("fp8_set6.txt line 1") != std::string::npos,
          "corrupt FP8 set lost its parser diagnostic");
    Check(!DlssNr::Nvfp4::BeginEvaluation(19, commands), "corrupt FP8 set reached Evaluate");
    DlssNr::Nvfp4::EndEvaluation(commands);
    Check(!DlssNr::Nvfp4::OursRan(true) && DlssNr::Nvfp4::Problem().find("fp8_set6.txt line 1") != std::string::npos,
          "early refusal lost the selected set's error");
    Check(DlssNr::Nvfp4::BeginEvaluation(18, commands), "unavailable 4-bit layers disabled healthy FP8");
    DlssNr::Nvfp4::EndEvaluation(commands);
    NrSwin4::S().lists[commands].level.saved = 1;
    const auto before_refused = launches;
    {
        nvfp4::EvaluationScope evaluation(commands, true);
        Check(!DlssNr::Nvfp4::BeginEvaluation(4, commands), "unavailable NVFP4 layers reached Evaluate");
        evaluation.Reject("selected custom model is unavailable");
        DlssNr::Nvfp4::EndEvaluation(commands);
        Check(evaluation.failed && launches == before_refused, "pre-Evaluate refusal replayed a deferred kernel prefix");
    }
    Check(NrSwin4::S().lists.empty(), "pre-Evaluate refusal retained command-list state");
    Check(!DlssNr::Nvfp4::BeginEvaluation(22, commands) && DlssNr::Nvfp4::gSetMissing.find("model 22 was removed") != std::string::npos,
          "retired model reached Evaluate or was treated as a missing asset");
    Check(NrFfnV2::S().paused && NrSwin4::S().paused && NrNet4::S().paused, "retired model enabled a replacement layer");
    DlssNr::Nvfp4::EndEvaluation(commands);
    Check(!DlssNr::Nvfp4::BeginEvaluation(17, commands), "retired model reached Evaluate");
    DlssNr::Nvfp4::EndEvaluation(commands);
    Check(DlssNr::Nvfp4::BeginEvaluation(1, commands), "built-in NR was refused by custom model checks");
    DlssNr::Nvfp4::EndEvaluation(commands);
    Check(DlssNr::Nvfp4::BeginEvaluation(2, commands), "built-in small FP8 was removed with the retired custom model");
    Check(NrFfnV2::S().paused && NrSwin4::S().paused && NrNet4::S().paused, "built-in small FP8 enabled a replacement layer");
    DlssNr::Nvfp4::EndEvaluation(commands);
    Check(DlssNr::Nvfp4::OursRan(true), "built-in small FP8 was rejected by custom work validation");
    Manifest(assets, 6, true);
    DlssNr::Nvfp4::Retry();
    Check(NrFp8::SetComplete(5, &why) && NrFp8::SetComplete(6, &why), "same-path retry did not repair a failed set");
    Check(!NrFp8::S().devices.empty(), "FP8 weights were not uploaded before Evaluate");
    Manifest(assets, 5, false);
    NrFp8::Enable(assets);
    Check(NrFp8::SetComplete(5, &why), "retry changed a manifest whose GPU records are live");
    NrFp8::S().devices.clear();
    const auto broken = root / "all-broken";
    Manifest(broken, 5, false);
    NrFp8::Enable(broken);
    Check(!NrFp8::SetComplete(5, &why) && why.find("line 1") != std::string::npos, "all-bad package lost the per-set error");
    NrFp8::Enable(root / "absent");
    Check(!NrFp8::SetComplete(5, &why) && why.find("fp8_set5") != std::string::npos, "missing package lost its set name");
    Manifest(assets, 5, true);
    NrFp8::Enable(assets);
    std::cout << "PASS FP8 set isolation, early refusal, same-path repair and live-manifest preservation\n";
}

void LaunchBoundary(ID3D12GraphicsCommandList* commands) {
    const auto launch = InstallDriver();
    Check(DlssNr::Nvfp4::WrapNvapi(0x24973538u, reinterpret_cast<void*>(launch)) == reinterpret_cast<void*>(launch),
          "repeated hook installation recursed");
    NVAPI_CU_KERNEL_LAUNCH_PARAMS kernel{};
    launches = 0;
    {
        nvfp4::EvaluationScope evaluation(commands, true);
        launchResult = NVAPI_ERROR;
        Check(launch(commands, &kernel, 1) == NVAPI_ERROR && evaluation.failed, "driver failure was not latched");
        launchResult = NVAPI_OK;
        Check(launch(commands, &kernel, 1) == NVAPI_ERROR && launches == 1, "a kernel ran after this evaluation failed");
        auto* other = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t{0x3000});
        Check(launch(other, &kernel, 1) == NVAPI_OK && launches == 2, "failure leaked into another command list");
        {
            nvfp4::EvaluationScope native(commands, false);
            Check(launch(commands, &kernel, 1) == NVAPI_OK, "custom failure leaked into built-in NR");
        }
        Check(launch(commands, &kernel, 1) == NVAPI_ERROR, "nested scope did not restore the failed boundary");
    }
    {
        nvfp4::EvaluationScope next(commands, true);
        Check(launch(commands, &kernel, 1) == NVAPI_OK && !next.failed, "failure poisoned the next evaluation");
    }
    std::cout << "PASS cross-layer launch stop, command-list isolation, nested scopes and next-evaluation recovery\n";
}

void Fp8Preupload(const std::filesystem::path& root, ID3D12GraphicsCommandList* commands) {
    auto& s = NrFp8::S();
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Hr(commands->GetDevice(IID_PPV_ARGS(&device)));
    const auto launch = InstallDriver();
    // Kernel handles can be exposed through another device wrapper. Preparation owns the device identity.
    s.functions[Handle(101)] = {nullptr, "cc_cb_clear", 1};
    s.functions[Handle(102)] = {nullptr, "expected", 1};
    s.functions[Handle(103)] = {nullptr, "tail", 1};
    std::array<unsigned char, 16> params{};
    NVAPI_CU_KERNEL_LAUNCH_PARAMS kernel{};
    kernel.pParams = params.data();
    kernel.paramSize = static_cast<NvU32>(params.size());
    for (unsigned preset : {18u, 19u, 18u}) {
        nvfp4::EvaluationScope evaluation(commands, true);
        const auto faults = NrFp8::Faults(), completed = NrFp8::Completed();
        const auto before = launches;
        Check(DlssNr::Nvfp4::BeginEvaluation(preset, commands), "FP8 preparation failed");
        const auto set = DlssNr::Nvfp4::Fp8Set(preset);
        const auto& weights = s.devices.at(device.Get()).sets[set];
        Check(weights.ready && weights.buffer && launches == before, "FP8 preparation reached a kernel before upload completed");
        const auto address = weights.buffer->GetGPUVirtualAddress();
        const auto bin = root / "fp8" / ("fp8_set" + std::to_string(set) + ".bin");
        const auto held = std::filesystem::path(bin.string() + ".held");
        std::filesystem::rename(bin, held);
        kernel.hFunction = Handle(101);
        auto* other = reinterpret_cast<ID3D12GraphicsCommandList*>(uintptr_t{0x3000});
        Check(launch(other, &kernel, 1) == NVAPI_OK && !s.lists.contains(other), "FP8 selection leaked into another command list");
        Check(launch(commands, &kernel, 1) == NVAPI_OK && NrFp8::Faults() == faults,
              "first FP8 clear counted an unstarted evaluation as a failure");
        kernel.hFunction = Handle(102);
        Check(launch(commands, &kernel, 1) == NVAPI_OK && lastRecord == address,
              "FP8 callback did not use the already uploaded selected weights");
        kernel.hFunction = Handle(103);
        Check(launch(commands, &kernel, 1) == NVAPI_OK, "FP8 tail failed");
        DlssNr::Nvfp4::EndEvaluation(commands);
        Check(!evaluation.failed && DlssNr::Nvfp4::OursRan(true) && NrFp8::Completed() == completed + 1 && s.lists.empty(),
              "complete FP8 pass was refused or remained armed");
        Check(DlssNr::Nvfp4::BeginEvaluation(preset, commands) && s.devices.at(device.Get()).sets[set].buffer->GetGPUVirtualAddress() == address,
              "ready FP8 weights were read or uploaded again");
        DlssNr::Nvfp4::EndEvaluation(commands);
        std::filesystem::rename(held, bin);
    }
    s.functions.clear();
    NrFp8::ReleaseDevice(device.Get());
    Check(!s.devices.contains(device.Get()), "FP8 device release retained uploaded records");
    const auto bin = root / "fp8" / "fp8_set5.bin";
    const auto held = std::filesystem::path(bin.string() + ".held");
    std::filesystem::rename(bin, held);
    const auto before = launches;
    Check(!DlssNr::Nvfp4::BeginEvaluation(18, commands), "missing upload source reached Evaluate");
    DlssNr::Nvfp4::EndEvaluation(commands);
    Check(!DlssNr::Nvfp4::OursRan(true) && !DlssNr::Nvfp4::Problem().empty() && s.lists.empty() && launches == before,
          "upload failure armed a list, lost its reason, or recorded fallback kernels");
    std::filesystem::rename(held, bin);
    DlssNr::Nvfp4::Retry();
    Check(DlssNr::Nvfp4::BeginEvaluation(18, commands) && s.devices.at(device.Get()).sets[5].ready,
          "FP8 upload failure did not recover after repair and retry");
    DlssNr::Nvfp4::EndEvaluation(commands);
    std::cout << "PASS FP8 preupload, selected-list isolation, model switching, reuse, upload failure and retry\n";
}

void Fp8Failure(ID3D12GraphicsCommandList* commands) {
    auto& s = NrFp8::S();
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Hr(commands->GetDevice(IID_PPV_ARGS(&device)));
    s.functions[Handle(1)] = {device.Get(), "cc_cb_clear", 1};
    s.functions[Handle(2)] = {device.Get(), "wrong_kernel", 1};
    NrFp8::UseSet(6, commands);
    const auto launch = InstallDriver();
    NVAPI_CU_KERNEL_LAUNCH_PARAMS kernel{};
    const auto faults = NrFp8::Faults(), completed = NrFp8::Completed();
    const auto before = launches;
    {
        nvfp4::EvaluationScope evaluation(commands, true);
        kernel.hFunction = Handle(1);
        Check(launch(commands, &kernel, 1) == NVAPI_OK, "FP8 clear failed");
        kernel.hFunction = Handle(2);
        Check(launch(commands, &kernel, 1) == NVAPI_ERROR && evaluation.failed, "FP8 kernel mismatch was not rejected");
        kernel.hFunction = Handle(1);
        Check(launch(commands, &kernel, 1) == NVAPI_ERROR && launches == before + 1, "FP8 failure recorded fallback work");
        NrFp8::EndEvaluation(commands);
    }
    Check(NrFp8::Faults() == faults + 1 && NrFp8::Completed() == completed && s.lists.empty(), "failed FP8 evaluation was accepted or retained");
    NrFp8::UseSet(0, commands);
    s.functions.clear();
    std::cout << "PASS actual FP8 mismatch refuses output and records no fallback kernels\n";
}

void FourBitFailure(ID3D12GraphicsCommandList* commands) {
    auto& s = NrFfnV2::S();
    s.enabled = true;
    s.broken = s.failed = false;
    for (bool half : {false, true}) {
        auto& list = s.lists[commands];
        list.counting = true;
        list.pending.active = half;
        const auto before = launches;
        {
            nvfp4::EvaluationScope evaluation(commands, true);
            Check(NrFfnV2::Fail(s, list, commands, nullptr, 0, "injected pair failure") == NVAPI_ERROR, "FFN failure was hidden");
            Check(evaluation.failed && !list.pending.active && launches == before && s.enabled && !s.broken && !s.failed,
                  "FFN failure ran fallback work or permanently disabled healthy models");
            // A saved Swin prefix must not be replayed during failed-evaluation cleanup.
            NrSwin4::S().lists[commands].level.saved = 1;
            NrNet4::S().lists[commands] = {};
            NrFfnV2::EndEvaluation(commands);
            NrSwin4::EndEvaluation(commands);
            NrNet4::EndEvaluation(commands);
        }
        Check(s.lists.empty() && NrSwin4::S().lists.empty() && NrNet4::S().lists.empty() && launches == before,
              "failed evaluation cleanup replayed work or retained list state");
    }
    NrFfnV2::ModelWeights weights;
    s.passSet = 10;
    bool rejected = false;
    try { NrFfnV2::SetAt(s, weights, s.options); } catch (const std::exception&) { rejected = true; }
    Check(rejected, "missing numbered FFN set silently used another model");
    weights.setAt[10] = 512;
    Check(NrFfnV2::SetAt(s, weights, s.options) == 512, "valid FFN set was refused");
    s.passSet = NrFfnV2::kDefaultSet;
    const bool paused = s.paused, modelFiles = s.modelFiles;
    s.paused = false;
    s.modelFiles = true;
    NrFfnV2::ListState retired;
    retired.counting = true;
    retired.launches = 20;
    Check(!NrFfnV2::CanReplace(s, retired) && s.notice.find("20 launches") != std::string::npos,
          "retired launch sequence was still recognised");
    s.paused = paused;
    s.modelFiles = modelFiles;
    std::cout << "PASS FFN pre/half-pair failure, no cleanup replay and strict weight selection\n";
}

void ModelWorkChecks() {
    using namespace DlssNr::Nvfp4;
    auto& swin = NrSwin4::S();
    auto& net = NrNet4::S();
    auto& ffn = NrFfnV2::S();
    swin.enabled = swin.active = true;
    net.options.family[NrNet4::Split].groups = 1;
    net.manifest[NrNet4::Split].loaded = true;
    ffn.failed = false;
    gOurs = true;
    gFp8 = false;
    gSetMissing.clear();
    gEnableProblem.clear();
    gBefore = Read();
    ++swin.replaced;
    ++net.replaced[NrNet4::Split];
    ++ffn.pairs;
    Check(OursRan(true), "structured work counters rejected a complete model");
    ++swin.ioPassed;
    Check(!OursRan(true), "structured work counters hid runtime weights in a fused block");
    --swin.ioPassed;
    ++net.substituted;
    Check(!OursRan(true), "structured work counters hid another model's network weights");
    --net.substituted;
    ++ffn.faults;
    Check(!OursRan(true), "structured work counters hid a feed-forward failure");
    --ffn.faults;
    ffn.failed = true;
    Check(!OursRan(true), "half-pair failure guard was removed");
    ffn.failed = false;
    swin.active = false;
    Check(!OursRan(true), "inactive fused layer was accepted");
    swin.active = true;
    gBefore = Read();
    ++swin.levelReplaced[0];
    ++net.replaced[NrNet4::Split];
    ++ffn.pairs;
    Check(OursRan(true), "fused-level work was lost when replacing status parsing");
    gBefore = Read();
    Check(!OursRan(true), "a pass with no new work was accepted");
    std::cout << "PASS direct work counters retain missing-work, mixed-weight and failure checks\n";
}

void RemovedAllocator() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> warp;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12Device5> removable;
    ComPtr<ID3D12CommandQueue> queue;
    Hr(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
    Hr(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
    Hr(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    Hr(device.As(&removable));
    D3D12_COMMAND_QUEUE_DESC desc{};
    Hr(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)));
    auto side = uplift::bridge::D3D12Side::OnGameQueue(queue.Get());
    Check(side && side->SlotFree(), "healthy allocator was refused");
    auto* commands = side->BeginList();
    Check(commands != nullptr, "healthy command list was refused");
    auto& swin = NrSwin4::S();
    const auto previousLaunch = swin.launch;
    swin.launch = &Driver;
    swin.lists[commands].level.saved = 1;
    launchResult = NVAPI_ERROR;
    {
        nvfp4::EvaluationScope evaluation(commands, true);
        NrSwin4::EndEvaluation(commands);
        Check(evaluation.failed && !evaluation.failure.empty(), "cleanup kernel failure was not propagated to the evaluation");
    }
    swin.launch = previousLaunch;
    launchResult = NVAPI_OK;
    Check(swin.lists.empty(), "cleanup kernel failure retained command-list state");
    std::cout << "PASS cleanup kernel failure rejects the evaluation and releases list state\n";
    side->CloseList();
    removable->RemoveDevice();
    Check(side->Progress()->GetCompletedValue() == UINT64_MAX, "test device did not report removal");
    Check(!side->SlotFree() && !side->BeginList(), "removed device allocator was reused");
    std::cout << "PASS removed WARP device refuses allocator/list reuse\n";
}
} // namespace

int main() {
    try {
        DlssNr::Nvfp4::SetLog([](const char*) {});
        const auto fixtures = std::filesystem::path("build") / "nr-failure-fixtures" /
                              (std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
        using Microsoft::WRL::ComPtr;
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp;
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        Hr(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        Hr(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
        Hr(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
        Hr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
        Hr(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
        auto* commands = list.Get();
        AssetIsolation(fixtures, commands);
        Fp8Preupload(fixtures, commands);
        LaunchBoundary(commands);
        Fp8Failure(commands);
        FourBitFailure(commands);
        ModelWorkChecks();
        Hr(list->Close());
        DlssNr::Nvfp4::Release(device.Get());
        ComPtr<ID3D12InfoQueue> messages;
        if (SUCCEEDED(device.As(&messages))) {
            for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
                SIZE_T bytes = 0;
                Hr(messages->GetMessage(i, nullptr, &bytes));
                std::vector<unsigned char> storage(bytes);
                auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
                Hr(messages->GetMessage(i, message, &bytes));
                Check(message->Severity != D3D12_MESSAGE_SEVERITY_ERROR && message->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION,
                      message->pDescription);
            }
            std::cout << "PASS D3D12 debug layer: no upload state or resource lifetime errors\n";
        }
        RemovedAllocator();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
