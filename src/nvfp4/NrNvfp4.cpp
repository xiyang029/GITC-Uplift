// See NrNvfp4.h. Self-contained (no precompiled header). The settings are the ones the Display Filter application
// gives the same layers (standalone/NrCapture/Processor.cpp: ApplyNvfp4, ApplyNvfp4Swin, ApplyNvfp4Net, ApplyFp8,
// Processor::Evaluate).

#include "NrNvfp4.h"
#include "Nvfp4Support.h"

#include "NrEvaluation.h"
#include "NrFfnV2.h"
#include "NrFp8.h"
#include "NrNet4.h"
#include "NrSwin4.h"

#include <atomic>
#include <exception>
#include <mutex>

namespace DlssNr::Nvfp4
{
namespace
{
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
bool gOurs = false;         // the evaluation in progress asked for a model of ours
bool gFp8 = false;          // ... and it is an FP8 one (NVIDIA's kernels, our records)
std::string gSetMissing;    // why preparing the requested model failed; nothing else is run in its place
Work gBefore;
std::string gWhy;     // why the last of them did not
bool gRunning = false, gToldFailed = false;
// The FP8 models (NrFp8): loaded beside the 4-bit layers, independent of them (they run on RTX 40 too).
std::string gFp8Problem; // the FP8 sets could not be loaded
unsigned long long gFp8Faults = 0, gFp8Completed = 0;

void Say(const std::string& line)
{
    if (gLog)
        gLog(line.c_str());
}

Work Read()
{
    return {NrSwin4::CompletedWork(), NrNet4::CompletedWork(), NrFfnV2::CompletedWork()};
}

// Pause all 4-bit layers for passes that must use the runtime's kernels.
void PauseForEvaluation(bool paused)
{
    NrSwin4::Pause(paused);
    NrNet4::Pause(paused);
    NrFfnV2::Pause(paused);
}

std::string ModelSetupProblem(unsigned preset)
{
    if (!IsKnown(preset))
        return "model " + std::to_string(preset) + " was removed from this build; choose another NR model";
    if (!gOn)
        return "the 4-bit kernels were not loaded";
    return gEnableProblem;
}

// Check that all three layers have the selected set before switching any of them.
bool FourBitComplete(unsigned set)
{
    std::string file;
    if (!NrSwin4::SetComplete(set, file) || !NrNet4::SetComplete(set, file) || !NrFfnV2::SetComplete(set, file))
    {
        gSetMissing = "a weight file of this model is missing or incomplete (nvfp4/" + file + ")";
        return false;
    }
    return true;
}

// Why the FP8 records of `set` cannot run; empty when they can.
std::string Fp8AssetProblem(unsigned set)
{
    if (!gOn) return "the FP8 models were not loaded";
    if (!gFp8Problem.empty()) return gFp8Problem;
    std::string missing;
    if (!NrFp8::SetComplete(set, missing)) return "FP8 model unavailable: " + missing;
    return {};
}
} // namespace

void SetLog(void (*log)(const char* line))
{
    gLog = log;
    NrFfnV2::SetLog(log);
    NrSwin4::SetLog(log);
    NrNet4::SetLog(log);
    NrFp8::SetLog(log);
}

void* WrapNvapi(unsigned id, void* original)
{
    if (!original || original == reinterpret_cast<void*>(&LaunchEvaluation))
        return original;
    // NrNet4 inspects the original launch sequence; NrSwin4 replaces launches one for one
    // so NrFfnV2 can still count them. The FP8 models outside them all: they count the runtime's
    // own launches of an evaluation (the 4-bit layers are paused in their passes).
    void* wrapped = NrFp8::WrapNvapi(id, NrNet4::WrapNvapi(id, NrSwin4::WrapNvapi(id, NrFfnV2::WrapNvapi(id, original))));
    if (id == nvfp4::kLaunch) { // LaunchCuKernelChain: latch failure across all layers until this evaluation ends.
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
                for (const unsigned id : { nvfp4::kDestroyModule, nvfp4::kDestroyFunction })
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
    gFp8Problem.clear();
    try
    {
        NrFp8::Options options;
        options.assets = assets / L"fp8";
        NrFp8::Enable(options);
    }
    catch (const std::exception& e)
    {
        gFp8Problem = std::string("FP8 models: ") + e.what();
        Say("FAILED to load the FP8 models, so a pass that asks for one is not applied: " + std::string(e.what()));
    }
    // Idle until an evaluation asks: other users of the same NvAPI calls (DLSS itself) pass straight through.
    PauseForEvaluation(true);
    gWhy.clear();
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

std::string Fp8SetupProblem(unsigned preset)
{
    std::lock_guard guard(gMutex);
    if (!IsFp8(preset)) return {};
    return Fp8AssetProblem(Fp8Set(preset));
}

bool BeginEvaluation(unsigned requestedPreset, ID3D12GraphicsCommandList* commands)
{
    std::lock_guard guard(gMutex);
    gSetMissing.clear();
    gOurs = IsNvfp4(requestedPreset);
    gFp8 = IsFp8(requestedPreset);
    PauseForEvaluation(true);
    if (!gOurs) return true;
    if (gFp8)
    {
        // NVIDIA's kernels with our records: no 4-bit layer takes part, so they stay paused.
        const unsigned set = Fp8Set(requestedPreset);
        gSetMissing = Fp8AssetProblem(set);
        if (!gSetMissing.empty()) return false;
        try
        {
            NrFp8::UseSet(set, commands);
        }
        catch (const std::exception& e)
        {
            gSetMissing = e.what();
            return false;
        }
        gFp8Faults = NrFp8::Faults();
        gFp8Completed = NrFp8::Completed();
        return true;
    }
    gSetMissing = ModelSetupProblem(requestedPreset);
    if (!gSetMissing.empty()) return false;
    // Keep all layers paused until every one of them has the requested weight set: a layer that ran another set's
    // records, or a half-switched evaluation, would mix two models.
    const unsigned set = WeightSet(requestedPreset);
    if (!FourBitComplete(set)) return false;
    NrSwin4::UseSet(set);
    NrNet4::UseSet(set);
    NrFfnV2::UseSet(set);
    PauseForEvaluation(false);
    gBefore = Read();
    return true;
}

void EndEvaluation(ID3D12GraphicsCommandList* list)
{
    NrFp8::EndEvaluation(list);
    NrFfnV2::EndEvaluation(list);
    NrSwin4::EndEvaluation(list);
    NrNet4::EndEvaluation(list);
    PauseForEvaluation(true);
}

bool OursRan()
{
    std::lock_guard guard(gMutex);
    if (!gOurs) return true;
    gRefused.clear();
    std::string why = gSetMissing;
    if (why.empty() && gFp8)
    {
        if (NrFp8::Faults() != gFp8Faults)
            why = NrFp8::Problem();
        else if (NrFp8::Completed() == gFp8Completed)
            why = "the FP8 model did not see this pass's evaluation (" + NrFp8::Status() + ")";
    }
    else if (why.empty())
    {
        const Work now = Read();
        if (!now.swin.active || now.swin.blocks <= gBefore.swin.blocks)
            why = "fused blocks: " + NrSwin4::Status();
        else if (now.net.blocks <= gBefore.net.blocks)
            why = "split blocks and transformer: " + NrNet4::Status();
        else if (now.ffn.pairs <= gBefore.ffn.pairs)
            why = "feed-forward: " + NrFfnV2::Status();
        else if (now.ffn.failed)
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
            Say(gFp8 ? "running: this pass is an FP8 model of ours (NVIDIA's kernels with our weights) | " + NrFp8::Status()
                     : "running: this pass is our 4-bit kernels | " + NrSwin4::Status() + " | " + NrNet4::Status());
        gRunning = true;
        gToldFailed = false;
        gWhy.clear();
        return true;
    }
    // No grace: the layers recognise the model from this evaluation's own launches, so a pass that did not run ours
    // is reported at once rather than after a few frames of guessing.
    gRunning = false;
    gWhy = std::move(why);
    if (!gToldFailed)
    {
        gToldFailed = true;
        Say(std::string("FAILED: the pass asked for ") + (gFp8 ? "an FP8" : "a 4-bit") +
            " model and it did not run, so the pass is not applied (no fallback to the original model): " + gWhy);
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
    if (gFp8)
    {
        // An FP8 pass uses none of the 4-bit layers: their load failure is not its problem.
        if (!gFp8Problem.empty()) return gFp8Problem;
        return gWhy;
    }
    if (!gEnableProblem.empty())
        return gEnableProblem;
    return gWhy;
}

void Release(ID3D12Device* device)
{
    NrFp8::ReleaseDevice(device);
    NrFfnV2::ReleaseDevice(device);
    NrSwin4::ReleaseDevice(device);
    NrNet4::ReleaseDevice(device);
}

} // namespace DlssNr::Nvfp4
