#pragma once
// The 4-bit (NVFP4) kernels and the pass-in-one weight sets of the Display Filter application
// (standalone/NrCapture/nvfp4: NrFfnV2, NrSwin4, NrNet4) for the D3D12 NR path. They sit below pass borrowing in the
// NvAPI hook and replace launches of the NR runtime's Model A with our own kernels; a pass-in-one model is the same kernels
// with a weight set of its own. Self-contained (no precompiled header).
//
// A pass asks for them with a model choice above the runtime's own presets (DlssNr Preset / pass preset):
//   4  Model A with the 4-bit kernels (fused blocks 256 and 128, split blocks, transformer, feed-forward; trained weights)
//   15 NVFP4 3xPass-in-one (weight set 11)
//   16 NVFP4 2xPass-in-one (weight set 10)
// Any other value from 4 up (including the retired presets 18 and 19) is refused.
// The runtime is given preset 1 (Model A) for custom models.
// Assets: nvfp4 beside the add-on, laid out as the Display Filter package's nvfp4 folder.
//
// NO FALLBACK. A pass that asks for one of these and does not get it (files missing, another runtime build, the Vulkan
// path, a layer that did not recognise the model) is never shown as a plain Model A pass: OursRan() says so, the
// caller leaves the picture unprocessed, and Problem() gives the reason for the menu and the log.
#include <filesystem>
#include <string>

struct ID3D12GraphicsCommandList;
struct ID3D12Device;

namespace DlssNr::Nvfp4
{
// Keep local preset IDs stable when changing weights. Upstream uses 21 and 22 for different models.
inline constexpr unsigned ModelANvfp4 = 4,
                          ModelTwoTriple = 15, // one pass with the look of three
                          ModelTwoDouble = 16; // one pass with the look of two
constexpr bool IsPassInOne(unsigned preset) { return preset == ModelTwoTriple || preset == ModelTwoDouble; }
constexpr bool IsKnown(unsigned preset) { return preset == ModelANvfp4 || IsPassInOne(preset); }
// Unknown custom presets are refused by BeginEvaluation.
constexpr bool IsNvfp4(unsigned preset) { return preset >= ModelANvfp4; }
constexpr unsigned WeightSet(unsigned preset) {
    switch (preset) {
    case ModelTwoDouble: return 10;
    case ModelTwoTriple: return 11;
    default: return 0; // the trained 4-bit codes
    }
}
// What the runtime is asked for: the model our kernels have the weights of.
constexpr unsigned RuntimePreset(unsigned preset) {
    return IsNvfp4(preset) ? 1u : preset;
}

void SetLog(void (*log)(const char* line));
// For the NvAPI query hook, inside pass borrowing's wrap: transparent until Configure() switches the layers on, and
// outside the evaluations that ask for them.
void* WrapNvapi(unsigned id, void* original);
// Before a pass's feature is created and before a frame's evaluations: whether any pass wants a 4-bit model. Loads the
// layers the first time one does; they stay loaded (and idle) afterwards.
void Configure(bool wanted, const std::filesystem::path& assets);
// After a drained session reloads its runtime, retry layer setup at the existing asset path.
// Keeps loaded GPU allocations and the feed-forward layer's unrecoverable-failure guard.
void Retry();
// Around every evaluation, whatever the model is. False: the selected model is unavailable; skip Evaluate,
// still call EndEvaluation, then OursRan for a custom preset to report the reason.
bool BeginEvaluation(unsigned requestedPreset);
void EndEvaluation(ID3D12GraphicsCommandList* list);
// After EndEvaluation() of a custom preset: false if setup failed or the required replacement kernels did not run.
bool OursRan();
// A path that cannot run a 4-bit model at all (Vulkan) says so here instead of running the runtime's own.
void Refuse(const char* reason);
// Why a pass that asks for a 4-bit model is not being applied; empty while it runs or while it is still starting.
std::string Problem();
// Only once the device's queue has drained, or the device is lost.
void Release(ID3D12Device* device);
} // namespace DlssNr::Nvfp4
