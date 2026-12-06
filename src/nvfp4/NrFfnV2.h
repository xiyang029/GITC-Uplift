#pragma once
#include <filesystem>
#include <string>
#include <functional>
#include <memory>
#include <vector>

struct ID3D12Device;
struct ID3D12GraphicsCommandList;

// NVFP4 v2 replacement of the eight transformer feed-forward pairs of the DLSS-NR model (RTX 50 series only).
// Sits between the model runtime and the driver's CUDA-on-D3D12 entry points: the runtime's own expand and
// contract launches are swallowed and three kernels of ours (pack, expand, contract) are recorded instead.
// Kernel source: nvfp4/kernels/ffn_v2.cu.
//
// Whatever goes wrong before a pair is replaced leaves the runtime's own kernels in use. A failure between the two
// halves of a pair cannot fall back (the runtime's contract would wait for an expand that never ran), so the rest of
// that evaluation's launches are dropped, one frame's result is lost, and the replacement stays off until the next
// Enable().
namespace NrFfnV2 {
// The host pins scratch to its recording mark. Without a scope the historical six-size cache is retained.
class RecordingScope {
public:
    explicit RecordingScope(std::function<void(std::shared_ptr<void>)> retain);
    ~RecordingScope();
    RecordingScope(const RecordingScope&) = delete;
    RecordingScope& operator=(const RecordingScope&) = delete;
    void Pin(const std::shared_ptr<void>& resource);
private:
    RecordingScope* previous_;
    std::function<void(std::shared_ptr<void>)> retain_;
    std::vector<const void*> pinned_;
};
// Give it each NvAPI interface id with the driver's entry point; it returns what the caller should use.
// Transparent until Enable().
void* WrapNvapi(unsigned id, void* original);
// The folder with ffn_v2.cubin and the modelA weight subfolder.
void Enable(const std::filesystem::path& assets);
// true: the evaluations that follow keep the runtime's kernels, with everything loaded kept; false again: as Enable()
// left it. For hosts that choose per evaluation; it takes effect at an evaluation's first feed-forward layer.
void Pause(bool paused);
// Destroy everything created on `device`: kernels, weights and buffers. Call only when the GPU can no longer be
// running command lists recorded with them (the host's queue has drained) or once the device is lost. Without it
// these objects keep the device alive.
void ReleaseDevice(ID3D12Device* device);
// Optional, for hosts that know where an evaluation of the model ends: forget what `commands` was in the middle of.
// Without it an evaluation ends where the next begins (the runtime's cc_cb_clear launch), which leaves a kernel
// that some layouts launch before it to the previous evaluation.
void EndEvaluation(ID3D12GraphicsCommandList* commands) noexcept;
std::string Status();
void SetLog(void (*log)(const char* line));   // where status changes are reported; standard error by default
bool Failed();                              // a pair failed half-way since the last Enable(); see above
// For a layer above this one that leaves launches of the runtime out (the blocks a pass-in-one model does without), so
// that this layer still knows where it is in the model. RuntimeLaunches: the number of launches the runtime has made in
// this evaluation, the one passed down next included (the model is recognised by that number at the transformer's
// first expand). SkipPair: the runtime's next feed-forward pair was left out; the pair after it is the next block's.
void RuntimeLaunches(ID3D12GraphicsCommandList* commands, unsigned launches);
// The numbered set of the evaluations recorded from now on (a pass-in-one model: 2..7): its own pairs, when the asset
// folder has modelA/ffn_v2_set<n>.bin (the layout of ffn_v2.bin). kDefaultSet selects the trained records.
// A missing requested set is refused before the pair's first kernel.
constexpr unsigned kDefaultSet = ~0u;
void UseSet(unsigned set);
// Are this set's weight files all there? Reports the missing file relative to the asset directory.
bool SetComplete(unsigned set, std::string* missing);
struct Work { unsigned long long pairs, faults; };
Work CompletedWork();  // pairs replaced and pairs left to the runtime or run with another set's weights
void SkipPair(ID3D12GraphicsCommandList* commands);
}
