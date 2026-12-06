#pragma once
#include <filesystem>
#include <string>

struct ID3D12Device;
struct ID3D12GraphicsCommandList;

// NVFP4 (4-bit) replacement of the rest of DLSS-NR Model A's pass (RTX 50 series only): what NrSwin4 (fused blocks)
// and NrFfnV2 (transformer feed-forward) do not cover. Two families of kernels:
//   split    the width-512 split Swin blocks and the decoder-input projection    ffwd, ffwd_proj, qkv, proj, head, dec
//   vit      the transformer's QKV, attention and projection layers              qkv, attention, projection
// Sits between the model runtime and the driver's CUDA-on-D3D12 entry points, above NrSwin4 and NrFfnV2. A launch of
// the runtime is swapped for one launch of ours with the same grid and block shape, on the runtime's own buffers and
// flags, with our weight record. Everything about a launch (which runtime kernel, which kernel of ours, how our
// parameter block is made from the runtime's) comes from the family's manifest, <assets>/<family>4/<family>4.txt.
//
// Whatever is not recognised or goes wrong leaves that launch to the runtime's own kernel. The one exception is a
// pair of our kernels that hand data to each other in a format of their own (the manifest's "with"): if the second
// of such a pair cannot be launched after the first was, that evaluation's picture is wrong; it is logged.
namespace NrNet4 {
enum Family : unsigned { Split, Vit, kFamilies };
constexpr unsigned kMaxGroups = 8, kMaxSlots = 128, kMaxSets = 14;
inline constexpr unsigned kDefaultSet = ~0u;
// Give it each NvAPI interface id with the entry point to call below it; it returns what the caller should use.
// Transparent until Enable().
void* WrapNvapi(unsigned id, void* original);
// Load both families from the folder that holds split4 and vit4. Throws if neither family loaded.
void Enable(const std::filesystem::path& assets);
void Disable();
// true: the evaluations that follow keep the runtime's kernels and retain the loaded assets; false again:
// as Enable() left it. For hosts that choose per evaluation. Call it between evaluations only.
void Pause(bool paused);
// Destroy our kernels and weights on `device`. Call only when the GPU can no longer be running command lists recorded
// with them, or once the device is lost.
void ReleaseDevice(ID3D12Device* device);
// Numbered sets, for pass-in-one models (sets 2..7; a set exists when the asset folder has one of its files):
//   <assets>/net4_set<n>.txt                  lines "skip split <block> ..." and "skip vit <block> ..." ('#' comments):
//                                           "pool vit 2 [min <tokens>]": pool the full padded transformer map by 2,
//                                           run its selected blocks on ceil(H/2)*ceil(W/2) tokens, unpool the learned
//                                           residual onto the head output. Requires vit4/vit_pool.cubin. Absent: off.
//                                           "side split a|b stages <1..8> hidden <64|128|256> file <basename>":
//                                           replace one complete split side with Side4 (record under split4/).
//                                           Cubin: split4/side4_a|b_h<hidden>_s<stages>.cubin. Missing line: unchanged.
//                                             whole blocks that are not launched. split: 0..15 in launch order (eight
//                                             before the transformer, eight after; the first and the last of each
//                                             eight stay), vit: 0..7 (the first and the last stay). The next launched
//                                             block reads the last launched block's result and waits for its flags.
//   <assets>/<family>4/<family>4_set<n>.bin   the family's records for the set (the layout of <family>4.bin)
// UseSet: the set of the evaluations that follow. kDefaultSet selects the trained records without skipping any blocks.
// Blocks are only left out of an evaluation whose launches were recognised.
void UseSet(unsigned set);
bool SetComplete(unsigned set, std::string* missing);  // are this set's weight files all there?
struct Work { unsigned long long blocks, faults; };
Work CompletedWork();  // replacement work and blocks left to / run with other weights than ours
// For hosts that know where an evaluation of the model ends.
void EndEvaluation(ID3D12GraphicsCommandList* commands) noexcept;
std::string Status();
void SetLog(void (*log)(const char* line));
}
