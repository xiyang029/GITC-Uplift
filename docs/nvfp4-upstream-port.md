# Porting the NVFP4 / DLSSNR half from OptiScaler-DLSSNR-PreSR-Multipass

One upstream for the 4-bit NR half: `github.com/wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass`, the `v0.9.1` line.
The local port (commit `aaa57bd3aa0fad46e98d908e4db3752ad6121d56`) was made against upstream
`8bc0978430a9406da1a46668dd6046637c88412f`. Each sweep is recorded here: what was taken, what was left, why.

## Sweep 2026-11-18: `8bc097843` -> `d3299ce5` (the v0.9.1 tip)

`d3299ce5b28421df12ac1ca268978d459b227057`'s parent is exactly `8bc097843`: it is the immediate next
commit, not a tip several releases ahead. Message: "Fix NR set-up after a discarded command list, buffer
lifetimes and 4-bit model checks". Pure correctness/hardening (+728/-34): **no new model, preset or
user-visible feature**. It has four themes; only ③ and ④ were taken.

### Taken: ③ weight-file completeness (`SetComplete`)

Upstream checks, per evaluation, that every weight file of the set actually used is present before the
pass is allowed to run. Local equivalents:

- `src/nvfp4/NrSwin4.cpp` / `.h`: `bool SetComplete(unsigned set, std::string* missing)` checks
  `s.manifest.loaded`, `n < kMaxSets`, and for a numbered set `chosen.present`,
  `!chosen.fp8.empty()` and a blob (or `trainedIsFirst` for set 1). Reports
  `swin4/swin4.txt`, `swin4/swin4_trained.*` or `swin4/swin4_set<n>.*`.
- `src/nvfp4/NrNet4.cpp` / `.h`: same signature, checks the enabled Split and ViT families.
  It checks `m.loaded`, `m.trained`/`trainedIsFirst` for the default set,
  and for a numbered set `set < kMaxSets && !m.blob.empty() &&
  s.sets[set].blob[f].size() == m.blob.size()`. Reports `<family>4/<family>4*.bin`.
- `src/nvfp4/NrFfnV2.cpp` / `.h`: same signature; `Enable()` pre-scans `modelA` for
  `ffn_v2_trained.bin` and `ffn_v2_set<n>.bin` (n >= 2) into `State::trainedFile` / `setFile`;
  `SetComplete()` reads those and reports missing `modelA/ffn_v2_*.bin` files.

### Taken: ④ mixed-model / fault detection (`Faults`)

The pre-existing "our kernels did not run" test cannot see "our kernels ran with another set's weights".
Each family now counts the latter and exposes `unsigned long long Faults()`:

- FFN: `State::faults` (failed pairs and set-selection fallbacks), with `SetAt(const State&,
  const ModelWeights&)` replacing both inline set-selection expressions in
  `RecordExpand` / `RecordContract`; `++s.faults` at the top of `Fail()`;
  `Faults() = s.faults + s.passedThrough`.
- Net: `CompletedWork()` sums `s.passed` across kernel families to count launches that could not
  use the replacement.
- Swin: `State::ioPassed`, incremented on the input/output-block path when enabled and not paused;
  `Faults() = s.passed + s.ioPassed`.

Host wiring in `src/nvfp4/NrNvfp4.cpp`: `Work` gains `swinFaults/netFaults/ffnFaults`, read in
`Read()`; `BeginEvaluation()` now **chooses the set first** (Swin's `UseSet` returns the
effective set, passed to Net and FFN), then checks all three `SetComplete()` calls, then
`PauseAll(!gOurs || !gSetMissing.empty())`; `OursRan()` adds three comparisons against `gBefore`
after the existing "nothing ran" tests, reporting "part of this pass ran with the runtime's own
weights (fused blocks: ...)", or "part of this pass ran without our kernels or weights (split blocks
and transformer: ... / feed-forward: ...)".

### Not ported: ① command-list / lifetime rework

Upstream's Proxy / GpuLifetime / NrPassBorrow changes address a discarded-command-list setup and object
lifetimes in its own proxy layer. This port hooks NvAPI with MinHook and brackets each evaluation in
`src/nr/feature.cpp`; it has no Proxy or GpuLifetime to rework. No NGX-layer equivalent is missing
here, so nothing was taken.

### Deferred: ② FFN idle-buffer retirement

Upstream raises `kMaxSessions` 6 -> 8 and adds `RetireIdleSizes` / `FreeRetired` to release
buffers of resolutions no longer used. Skipped for now: the local `kMaxSessions = 6` already caps the
held buffers at roughly 6 x 50 MB at 4K, and upstream's retirement is tied to ①'s lifetime rework.
Porting it needs a new cross-layer call wired into `src/bridge/d3d12_side.cpp:279` (`D3D12Side::Retire`)
and risks freeing buffers still referenced by recorded command lists. Revisit only if measured VRAM
growth from resolution switching justifies it; **do not change the held-session cap as part of ③④**.

## Verification

Pass condition: `./build.cmd release` exits 0 and `build/release/gitc-uplift.addon64` is newer
than the edit (the addon lives under `build/release/`, not the repository root). This toolchain's
`cl` prints `/showIncludes` in localized form, so Ninja records no header dependencies: after a
header-only edit, touch a `.cpp` of the same target before building or the build proves nothing.
All edits above were made with release exits 0 and a fresh addon; the only warnings are pre-existing
C4996 (`_wgetenv` / `getenv`). `build.cmd`'s working-tree modification is pre-existing and unrelated.

## Against upstream

The comparison bases are the two shas at the top of this file. No other upstream commit has been
reviewed for this half yet; the next sweep should start at `d3299ce5` and record shas the same way.

## Local lifetime follow-up, 2026-11-21

FFN scratch retirement now uses local recording leases instead of upstream's proxy lifetime layer.
`Session::Evaluate` brackets feature creation and evaluation with `NrFfnV2::RecordingScope`. Scratch
is retained by the NR timeline until both GPU execution completes and the owning command recording
is reset or destroyed. A reusable command list therefore keeps its original buffers even after its
first execution completes; private one-shot bridge recordings explicitly release their recording
ownership after submission, while their execution fence still protects the buffers.

For scoped calls the cache retains the current token count and the most recently used alternate.
Eviction drops only cache ownership; outstanding recordings can keep more sizes alive. Unscoped
calls permanently mark their sessions untracked and retain the original six-size cap and device
teardown lifetime. This changes neither kernels, weights, model selection nor precision. It does
not claim a fixed peak-VRAM saving while game command lists still reference old sizes.

## Sweep 2026-11-20: `fca8f4c1` (FP8 NR models) and `e468b65d` (presets / calibrator)

Selective port of `fca8f4c19307d32983b71d703b416ee4294ced55` from `codex/standalone-current`.

- `NrFp8` wraps NvAPI outside the 4-bit layers to see the original launch sequence. It uses NVIDIA's FP8 CUDA-on-D3D12 kernels (RTX 40/50) with weights from `nvfp4/fp8/fp8_set<n>.txt` / `.bin`. Assets are runtime-only. Missing assets or a launch mismatch refuse the pass without falling back or disabling the 4-bit models.
- At this sweep, local presets **18-21** selected FP8 sets 1-4 (2x, 3x, 2x v2, 3x v2) on runtime Model A, while upstream used 17-20; local preset IDs were kept stable for saved configurations, with **17** retired. FP8 has no Vulkan path.
- **Mapping at local commit `7ff8660` (2026-11-23):** presets **18 (FP8 2x)** and **19 (FP8 3x)** used `fp8_set5` / `fp8_set6`; **17, 20 and 21** were retired. The build and settings schema supported both remaining custom FP8 choices at that point.

Not ported from `e468b65dd68051fa896738d8874688c770e41703`:

- The slider calibrator needs held-frame trials and NR-output readback; comparing successive game frames would not measure the same input.
- Named presets need a local settings snapshot and UI. Upstream's `Config` has fields with no local equivalent.

## Sweep 2026-11-26: `e58d15b6` (FP8 output-block form) and `7f01938` (setup validation)

Two small FP8 fixes from the v0.10.0 line of `wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass` were ported. No INT8, no Vulkan host, no menu or calibrator work. Both are confined to the custom FP8 pass-in-one path (presets 18 and 19), which uses NVIDIA's FP8 kernels with our weight records. They do not touch the NVFP4 presets (4, 15, 16) or the runtime's own FP8 presets (1 Legacy / original FP8, 2 Small FP8 / optimized FP8): those built-in networks never enter these checks.

- `e58d15b6198e60925936605a71c1e529f43a573e`: Standard style with an intensity other than 1 makes the runtime launch `<kernel>_simple_blend_full_rect`, the output block with 128 bytes more. `src/nvfp4/NrFp8.cpp` previously required an exact kernel name and parameter size and refused the whole FP8 pass. It now accepts that form when the entry has a blend pointer, matching `paramSize == size + 128`. A `kMaxParams` (512) bound was added before copying the block, because local manifests allow a 512-byte base size.
- `7f01938d6c30c9acb4438fbfacf4fb71b25956ab`: `NrFp8::SetComplete(unsigned, std::string*)` now names the set that is off, absent or incomplete. `DlssNr::Nvfp4::Fp8SetupProblem()` reports load failure or a missing set before an NGX feature is created, and `src/nr/feature.cpp::Feature::Create` refuses an FP8 preset with that reason before allocating parameters. `BeginEvaluation` reuses the same detail for its no-fallback report.

Not taken from the v0.10.0 sweep: INT8 presets 25-28 (no weights shipped), the independent Vulkan host (local `VkFeature` still refuses custom presets), the calibrator (no held-frame readback locally) and the NR menu redesign (local overlay is independently maintained).

## Selective failure hardening: `9a1f3419` and `13328dc8`

- FP8 manifests are now validated per set. A malformed optional package reports its own parser error without preventing another valid set from loading; retrying the same asset path can repair failed sets while preserving already-loaded manifests.
- A requested custom model that is unavailable is rejected before NGX evaluation. During a selected custom evaluation, kernel/weight errors latch on its command-list scope; the outer NvAPI launch hook refuses subsequent launches, layer cleanup does not replay deferred kernels, and the frame is rejected. Failed frames mark NR history for reset on recovery. Requested FFN records are resolved before the first replacement launch instead of silently substituting another set.
- D3D12 bridge allocator reuse now treats `GetCompletedValue() == UINT64_MAX` as device removal, even though the ordinary bridge watchdog already detects removal at present time.
- The native pass-host rewrite, Vulkan FP8 path, INT8 models, menu redesign and calibrator remain out of scope. The failure path is exercised by `uplift_nvfp4_failure_regression`; session history recovery is covered by `uplift_nr_regression`.

The local build has since removed both custom FP8 models and their runtime layer. The three
custom choices are NVFP4 Original (4), 2x (16), and 3x (15). The runtime's built-in Legacy (1)
and Small FP8 (2) choices, and FP8 weight records used by NVFP4 sets, remain supported.
(The custom FP8 models were restored on 2026-12-08; see the last section.)

## Sweep 2026-12-03: `cb6b6077` FP8 preparation and local validation simplification

- Ported the preparation change from `cb6b60770b7b08d4d3d7cb38bf72dde92653c81c`: FP8 `UseSet` takes the evaluation command list, obtains its device and completes the first weight upload before NGX evaluation. Only then is that list armed. Launch callbacks use the prepared weights; other lists remain transparent. The upload uses a COPY queue with a COMMON buffer and waits for completion; existing retention of resources after a failed submitted upload remains in place. A setup/upload exception refuses the evaluation with its reason and never selects another model.
- Centralized model setup failures and removed repeated checks in the evaluation result path. FP8 manifest/layout checks, per-device weight reuse, explicit retry and per-evaluation fault detection remain. Asset completeness is not cached across runtime failures.
- Replaced NVFP4 status-string construction and parsing with direct `CompletedWork` snapshots for Swin and Net. The existing missing-work, inactive-layer, mixed-weight and half-pair failure checks remain; status text is constructed only for diagnostics. This does not change kernels, model weights or image processing.
- Extended `uplift_nvfp4_failure_regression` with real WARP D3D12 uploads and simulated NvAPI launches: preupload before the first kernel, list isolation, 2x/3x switching, reuse without rereading weights, upload-source failure and retry, and structured work-counter rejection cases. The D3D12 debug layer reported no upload-state or lifetime errors. These checks do not substitute for a game test with NVIDIA's NR runtime.

The FP8 preparation port excludes the `fbe0009f` independent FP8 host, Vulkan models and CUDA kernel changes. First-use upload can still block; no frame-rate or input-latency improvement is claimed for that preparation change.

## NVFP4 ViT optimization from the v0.10.2 resource package

Use the precompiled `nvfp4/vit4/vit4.cubin` from the upstream v0.10.2 release.
Its SHA-256 is `375f16315a9788f18a95f074b3ed038fe06b40faa00fe794e3e5ceb3a3939802`.
The release manifest, small-token modules and pooling module match the existing
package byte-for-byte. The current `NrNet4` loader already accepts the updated
module for Original / 2x / 3x; no C++ change or local CUDA compilation is needed.
Keep the existing weights, manifest and other required assets beside the add-on.
The precompiled module passed NvAPI D3D12 module/function creation and 12 GPU
comparisons against the old kernel (three retained models, first block, four token
counts), with byte-identical outputs, complete producer flags and intact guards.

## Local loader simplification, 2026-12-04

- FFN, Swin, Net and FP8 share upload allocation, mapping, submission and fence waiting. All six upload objects are retained before submission, without allocating during failure cleanup; successful completion releases them, and a submitted upload failure keeps them with the device. FP8 retains its COPY queue and COMMON state.
- Removed unused runtime path/hash state and manifest hash-length checks. Legacy runtime annotations remain accepted; actual weight bounds, parameter layouts, launch sequences, model completeness and mixed-weight rejection remain checked.
- Extended `uplift_nvfp4_failure_regression` with WARP uploads for the three NVFP4 loaders, trained-only and numbered weights, legacy metadata, corrupt offsets, missing blocks and mismatched set sizes. Existing FP8 preparation, retry and command-list failure checks remain. NVIDIA NR evaluation in a game still requires separate validation.

## Model numbering, weight-set checks and FP8 restored, 2026-12-08

Source: `wilsjo2/OptiScaler-DLSSNR-PreSR-Multipass` at `v0.10.3.2` (`standalone/NrCapture/nvfp4`, `OptiScaler/dlssnr/NrNvfp4.*`).

- Preset numbers follow upstream: 21/22 are the NVFP4 2x/3x models with their 4K weight sets (10/11, the only two `ffn_v2_set<n>.bin` the package ships). The legacy 15/16 numbers are gone: `Current()` no longer maps them, the UI sends 21/22, and a saved 15/16 is refused like 5..14 instead of being migrated. 17..20 still mean the two FP8 models with their v2 weights, as upstream keeps them. `WeightSet()`/`Fp8Set()`/`ModelName()`/`kModels` were taken from upstream; the UI network list gained `FP8: 2x in one` and `FP8: 3x in one`.
- `NrNvfp4::BeginEvaluation` uses `SetComplete(set, missing)` on all three layers before calling `UseSet(set)`. A missing weight file leaves all layers paused.
- `OursRan()` checks Swin, Net and FFN work after every NVFP4 evaluation and reports failures immediately.
- Presets 17-20 and 23-24 use NVIDIA's FP8 kernels with custom records from `nvfp4/fp8`. `Feature::Create` rejects missing FP8 sets and names the files.
- `uplift_nvfp4_failure_regression` covers model selection, missing weights, incomplete evaluations and FP8 manifest validation.

## Feed-forward replacement at all supported resolutions, 2026-12-08

The local host requires the complete selected NVFP4 model, including its feed-forward weights. Upstream's performance threshold (`minTokens = 1600`, width * height / 3840) cannot be used here: it leaves only FFN on the runtime's weights while the other layers use the selected model. The complete-model check then rejects Original (4), 2x (21) and 3x (22) with `0xbad00002`, as seen at 192 tokens in ReShade.log.

Original, 2x and 3x use `ffn_v2_trained.bin`, `ffn_v2_set10.bin` and `ffn_v2_set11.bin`, respectively. FFN has no fixed token threshold. It validates the runtime's dimensions and launch layout against the kernel interface. A supported `small_contract` manifest entry can select a different NVFP4 kernel for the same weights.
