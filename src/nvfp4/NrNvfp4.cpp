// See NrNvfp4.h. Self-contained (no precompiled header). The settings are the ones the Display Filter application
// gives the same three layers (standalone/NrCapture/Processor.cpp: ApplyNvfp4, ApplyNvfp4Swin, ApplyNvfp4Net,
// Processor::Evaluate).
#include "NrNvfp4.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <nvapi.h>

#include "NrEvaluation.h"
#include "NrFfnV2.h"
#include "NrNet4.h"
#include "NrSwin4.h"

#include <atomic>
#include <exception>
#include <mutex>

namespace DlssNr::Nvfp4
{
namespace
{
// Evaluations in a row that may fail to run our kernels before it is called a failure: the layers recognise the model
// from the runtime's own launches, which takes the first evaluations after they are switched on.
constexpr unsigned kStarting = 30;

using LaunchFn = decltype(&NvAPI_D3D12_LaunchCuKernelChain);
std::atomic<LaunchFn> gLaunch{nullptr};
NvAPI_Status __cdecl LaunchEvaluation(ID3D12GraphicsCommandList* commands, const NVAPI_CU_KERNEL_LAUNCH_PARAMS* kernels, NvU32 count)
{
    auto* evaluation = nvfp4::EvaluationScope::For(commands);
    if (evaluation && evaluation->failed) return NVAPI_ERROR;
    const auto launch = gLaunch.load(std::memory_order_acquire);
    if (!launch) {
        if (evaluation) evaluation->Reject("the NVAPI launch hook is unavailable");
        return NVAPI_ERROR;
    }
    const auto result = launch(commands, kernels, count);
    if (evaluation && result != NVAPI_OK) evaluation->Reject("an NR kernel launch failed");
    return result;
}

struct Work
{
    NrSwin4::Work swin{};
    NrNet4::Work net{};
    NrFfnV2::Work ffn{};
};

void (*gLog)(const char*) = nullptr;
std::mutex gMutex;
bool gOn = false;
std::filesystem::path gAssets;
bool gAskedDestroy = false;
std::string gEnableProblem; // a layer that could not be switched on: nothing can run
std::string gRefused;       // a path that cannot run these models at all
std::string gSetMissing;    // why preparing the requested model failed; nothing else is run in its place
Work gBefore;
unsigned gMissed = 0; // evaluations in a row that asked for our kernels and did not get them
std::string gWhy;     // why the last of them did not
bool gRunning = false, gToldFailed = false;
void Say(const std::string& line)
{
    if (gLog)
        gLog(line.c_str());
}

Work Read()
{
    return {NrSwin4::CompletedWork(), NrNet4::CompletedWork(), NrFfnV2::CompletedWork()};
}

std::string ModelSetupProblem(unsigned preset)
{
    if (!IsKnown(preset))
        return "model " + std::to_string(preset) + " was removed from this build; choose another NR model";
    if (!gOn)
        return "the 4-bit kernels were not loaded";
    return gEnableProblem;
}

// Pause all 4-bit layers for passes that must use the runtime's kernels.
void PauseForEvaluation(bool paused)
{
    NrSwin4::Pause(paused);
    NrNet4::Pause(paused);
    NrFfnV2::Pause(paused);
}
} // namespace

void SetLog(void (*log)(const char* line))
{
    gLog = log;
    NrFfnV2::SetLog(log);
    NrSwin4::SetLog(log);
    NrNet4::SetLog(log);
}

void* WrapNvapi(unsigned id, void* original)
{
    if (!original || original == reinterpret_cast<void*>(&LaunchEvaluation))
        return original;
    // NrNet4 inspects the original launch sequence; NrSwin4 replaces launches one for one
    // so NrFfnV2 can still count them.
    void* wrapped = NrNet4::WrapNvapi(id, NrSwin4::WrapNvapi(id, NrFfnV2::WrapNvapi(id, original)));
    if (id == 0x24973538u) { // LaunchCuKernelChain: latch failure across all layers until this evaluation ends.
        gLaunch.store(reinterpret_cast<LaunchFn>(wrapped), std::memory_order_release);
        return reinterpret_cast<void*>(&LaunchEvaluation);
    }
    return wrapped;
}

namespace
{
// Called under gMutex. Re-enabling retains GPU allocations that recorded lists may still reference.
void ConfigureLayers(const std::filesystem::path& assets)
{
    gOn = true;
    gAssets = assets;
    gEnableProblem.clear();
    if (!gAskedDestroy)
    {
        // The runtime asks NvAPI for an entry point when it first needs it. Ask for the two destroy calls now, through
        // the hook, so the layers can destroy their own kernels even before the runtime has destroyed anything.
        gAskedDestroy = true;
        if (const HMODULE nvapi = GetModuleHandleW(L"nvapi64.dll"))
            if (const auto query = reinterpret_cast<void* (*) (unsigned)>(GetProcAddress(nvapi, "nvapi_QueryInterface")))
                for (const unsigned id : { 0x41c65285u, 0xdf295ea6u }) // DestroyCuModule, DestroyCuFunction
                    query(id);
    }
    const auto failed = [](const char* what, const std::exception& e)
    {
        gEnableProblem += (gEnableProblem.empty() ? "" : "; ") + std::string(what) + ": " + e.what();
    };
    try
    {
        NrFfnV2::Enable(assets);
    }
    catch (const std::exception& e)
    {
        failed("feed-forward", e);
    }
    try
    {
        NrSwin4::Options options;
        options.assets = assets / L"swin4";
        options.widths = 12; // 256 and 128: the fastest mix at 4K
        options.set = 1;     // the trained codes; a pass-in-one model's own set is chosen per evaluation
        NrSwin4::Enable(options);
    }
    catch (const std::exception& e)
    {
        NrSwin4::Disable();
        failed("fused blocks", e);
    }
    try
    {
        NrNet4::Enable(assets);
    }
    catch (const std::exception& e)
    {
        NrNet4::Disable();
        failed("split blocks and transformer", e);
    }
    // Idle until an evaluation asks: other users of the same NvAPI calls (DLSS itself) pass straight through.
    PauseForEvaluation(true);
    gMissed = 0;
    gRunning = gToldFailed = false;
    if (gEnableProblem.empty())
        Say("loaded, assets " + assets.string());
    else
        Say("FAILED to load, so a pass that asks for a 4-bit model is not applied: " + gEnableProblem);
}

} // namespace

void Configure(bool wanted, const std::filesystem::path& assets)
{
    std::lock_guard guard(gMutex);
    if (!wanted || (gOn && assets == gAssets))
        return;
    ConfigureLayers(assets);
}

void Retry()
{
    std::lock_guard guard(gMutex);
    if (gOn)
        ConfigureLayers(gAssets);
}

bool BeginEvaluation(unsigned requestedPreset)
{
    std::lock_guard guard(gMutex);
    gSetMissing.clear();
    PauseForEvaluation(true);
    if (!IsNvfp4(requestedPreset)) return true;
    gSetMissing = ModelSetupProblem(requestedPreset);
    if (!gSetMissing.empty()) return false;
    // A pass-in-one model is the same kernels with its own set of weights. The set must be chosen first: each
    // family checks the files of the set it will actually use.
    const unsigned weights = WeightSet(requestedPreset);
    const unsigned set = weights ? weights : NrSwin4::kDefaultSet;
    NrSwin4::UseSet(set);
    NrNet4::UseSet(set);
    NrFfnV2::UseSet(set);
    std::string file;
    if (!NrSwin4::SetComplete(set, &file) || !NrNet4::SetComplete(set, &file) || !NrFfnV2::SetComplete(set, &file))
    {
        gSetMissing = "a weight file of this model is missing or incomplete (nvfp4/" + file + ")";
        return false;
    }
    PauseForEvaluation(false);
    gBefore = Read();
    return true;
}

void EndEvaluation(ID3D12GraphicsCommandList* list)
{
    NrFfnV2::EndEvaluation(list);
    NrSwin4::EndEvaluation(list);
    NrNet4::EndEvaluation(list);
    PauseForEvaluation(true);
}

bool OursRan()
{
    std::lock_guard guard(gMutex);
    gRefused.clear();
    std::string why = gSetMissing;
    if (why.empty())
    {
        const Work now = Read();
        if (!now.swin.active || now.swin.blocks <= gBefore.swin.blocks)
            why = "fused blocks: " + NrSwin4::Status();
        else if (now.net.blocks <= gBefore.net.blocks)
            why = "split blocks and transformer: " + NrNet4::Status();
        else if (now.ffn.pairs <= gBefore.ffn.pairs)
            why = "feed-forward: " + NrFfnV2::Status();
        else if (NrFfnV2::Failed())
            why = "a feed-forward pair failed half-way";
        else if (now.swin.faults > gBefore.swin.faults)
            why = "part of this pass ran with the runtime's own weights (fused blocks: " + NrSwin4::Status() + ")";
        else if (now.net.faults > gBefore.net.faults)
            why = "part of this pass ran without our kernels or weights (split blocks and transformer: " + NrNet4::Status() + ")";
        else if (now.ffn.faults > gBefore.ffn.faults)
            why = "part of this pass ran without our kernels or weights (feed-forward: " + NrFfnV2::Status() + ")";
    }
    if (why.empty())
    {
        if (!gRunning)
            Say("running: this pass is our 4-bit kernels | " + NrSwin4::Status() + " | " + NrNet4::Status());
        gRunning = true;
        gToldFailed = false;
        gMissed = 0;
        gWhy.clear();
        return true;
    }
    gRunning = false;
    gWhy = std::move(why);
    const bool certain = !gEnableProblem.empty() || !gSetMissing.empty();
    if (gMissed < kStarting || certain)
        gMissed = certain ? kStarting : gMissed + 1;
    if (gMissed >= kStarting && !gToldFailed)
    {
        gToldFailed = true;
        Say("FAILED: the 4-bit model did not run, so the pass is not applied (no fallback to the original model): " + gWhy);
    }
    return false;
}

void Refuse(const char* reason)
{
    std::lock_guard guard(gMutex);
    const std::string text = reason ? reason : "";
    if (gRefused != text)
        Say("FAILED: " + text + "; the pass is not applied (no fallback to the original model)");
    gRefused = text;
    gRunning = false;
}

std::string Problem()
{
    std::lock_guard guard(gMutex);
    if (!gRefused.empty())
        return gRefused;
    if (!gEnableProblem.empty())
        return gEnableProblem;
    return gMissed >= kStarting ? gWhy : std::string();
}

void Release(ID3D12Device* device)
{
    NrFfnV2::ReleaseDevice(device);
    NrSwin4::ReleaseDevice(device);
    NrNet4::ReleaseDevice(device);
}
} // namespace DlssNr::Nvfp4
