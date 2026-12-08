#pragma once
// The 4-bit (NVFP4) kernels, the FP8 models and the pass-in-one weight sets of the Display Filter application
// (standalone/NrCapture/nvfp4: NrFfnV2, NrSwin4, NrNet4, NrFp8) for the D3D12 NR path. They sit below pass borrowing in
// the NvAPI hook and replace launches of the NR runtime's Model A with our own kernels; a pass-in-one model is the same
// kernels with a weight set of its own. Self-contained (no precompiled header).
//
// A pass asks for them with a model choice above the runtime's own presets (DlssNr Preset / pass preset):
//   4  Model A with the 4-bit kernels (fused blocks 256 and 128, split blocks, transformer, feed-forward; trained weights)
//   17/19 are aliases for 23, and 18/20 are aliases for 24.
//   21 NVFP4 2xPass-in-one (weight set 10), 22 NVFP4 3xPass-in-one (weight set 11),
//   23 FP8 2xPass-in-one 4K (fp8_set5.*), 24 FP8 3xPass-in-one 4K (fp8_set6.*): the same models with their 4K weights.
// Any other value from 4 up (5..16 were models that have been removed; 15 and 16 were earlier numbers of 22 and 21) is
// refused, never run as another model. A saved 15 or 16 is not migrated.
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
// The numbers are the Display Filter application's.
inline constexpr unsigned ModelANvfp4 = 4,
                          ModelFp8Double = 17,  // FP8: one pass with the look of two
                          ModelFp8Triple = 18,  // FP8: one pass with the look of three
                          ModelFp8Double2 = 19, // the same, v2 weights
                          ModelFp8Triple2 = 20,
                          ModelTwoDouble4k = 21, // NVFP4 2xPass-in-one with its 4K weights
                          ModelTwoTriple4k = 22, // NVFP4 3xPass-in-one with its 4K weights
                          ModelFp8Double4k = 23, // FP8 2xPass-in-one with its 4K weights
                          ModelFp8Triple4k = 24; // FP8 3xPass-in-one with its 4K weights
constexpr bool IsFp8(unsigned preset) {
    return (preset >= ModelFp8Double && preset <= ModelFp8Triple2) || preset == ModelFp8Double4k || preset == ModelFp8Triple4k;
}
constexpr bool IsPassInOne(unsigned preset) {
    return preset == ModelTwoDouble4k || preset == ModelTwoTriple4k;
}
constexpr bool IsKnown(unsigned preset) { return preset == ModelANvfp4 || IsPassInOne(preset) || IsFp8(preset); }
// Unknown custom presets are refused by BeginEvaluation.
constexpr bool IsNvfp4(unsigned preset) { return preset >= ModelANvfp4; }
// One number per model. 17..20 are earlier weights of the two FP8 models: a saved one means the model as it is now.
constexpr unsigned Current(unsigned preset) {
    return preset == ModelFp8Double || preset == ModelFp8Double2 ? ModelFp8Double4k
           : preset == ModelFp8Triple || preset == ModelFp8Triple2 ? ModelFp8Triple4k
           : preset;
}
// The NVFP4 weight set: 10 and 11 are modelA/ffn_v2_set<n>.bin, as upstream numbers them; 1 is the trained codes
// (ffn_v2_trained.bin), for which upstream uses 0 in the same slot.
constexpr unsigned WeightSet(unsigned preset) {
    switch (preset) {
    case ModelTwoDouble4k: return 10;
    case ModelTwoTriple4k: return 11;
    default: return 1;
    }
}
// The FP8 weight set (fp8/fp8_set<n>); 0 for a model that is not an FP8 one.
constexpr unsigned Fp8Set(unsigned preset) {
    preset = Current(preset);
    return preset == ModelFp8Double4k ? 5 : preset == ModelFp8Triple4k ? 6 : 0;
}
// What the runtime is asked for: the model our kernels have the weights of.
constexpr unsigned RuntimePreset(unsigned preset) {
    return IsNvfp4(preset) ? 1u : preset;
}

void SetLog(void (*log)(const char* line));
// For the NvAPI query hook, inside pass borrowing's wrap: transparent until Configure() switches the layers on, and
// outside the evaluations that ask for them.
void* WrapNvapi(unsigned id, void* original);
// Before a pass's feature is created and before a frame's evaluations: whether any pass wants a 4-bit or an FP8 model.
// Loads the layers the first time one does; they stay loaded (and idle) afterwards.
void Configure(bool wanted, const std::filesystem::path& assets);
// After a drained session reloads its runtime, retry layer setup at the existing asset path.
// Keeps loaded GPU allocations and the feed-forward layer's unrecoverable-failure guard.
void Retry();
// Check an FP8 preset before its NGX feature is created: empty when its records can run, otherwise why they cannot.
std::string Fp8SetupProblem(unsigned preset);
// Around every evaluation, whatever the model is. False: the selected model is unavailable; skip Evaluate,
// still call EndEvaluation, then OursRan for a custom preset to report the reason. `commands` is the list the
// evaluation is recorded on (an FP8 model binds its records to it).
bool BeginEvaluation(unsigned requestedPreset, ID3D12GraphicsCommandList* commands);
void EndEvaluation(ID3D12GraphicsCommandList* list);
// After EndEvaluation() of a custom preset: false if setup failed or the required replacement kernels did not run.
bool OursRan();
// A path that cannot run a 4-bit model at all (Vulkan) says so here instead of running the runtime's own.
void Refuse(const char* reason);
// Why the last evaluation that asked for a model of ours did not run it; empty while one does.
std::string Problem();
// Only once the device's queue has drained, or the device is lost.
void Release(ID3D12Device* device);
} // namespace DlssNr::Nvfp4
