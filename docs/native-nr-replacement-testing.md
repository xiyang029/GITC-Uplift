# Native NR modes and strict three-input policy

The Native DLSS-NR mode choice uses the panel's shared left/right control and
detail-pane radio list under Advanced > Routing: Off, Parameters, After and
Replace. The detail explanation follows the selected mode, including its
parameter scope, inputs/output and failure behavior. The INI stores
`NativeNrMode=0/1/2/3` in that order, defaulting to Off. The three former boolean
keys are no longer read or written; there is no migration.
The master switch gates all active modes. When native NR is disabled or absent,
ordinary Uplift follows Source. The Streamline model adapter applies only to
parameter mode, preserving the game's feature lifetime and handle.

## After / Replace

Both modes read Color, Depth and Motion from the native evaluate, together with
DepthInverted to interpret the captured depth.
After runs on the tracked D3D12 list after a successful original call, reading
Color rather than choosing Output as its source. Replace records before the
original and skips it only if Uplift successfully writes Output. Failed,
unsupported or untracked replacements retain the original game call.
If Color aliases Output, it naturally contains whatever the original call
wrote when After runs. Neither mode preserves a separate pre-call Color copy.

Output and the four resource subrects are necessary destination/geometry
metadata, not processing settings. Enabled and feature identity control routing
and lifetime. Missing Color and mismatched Color/Output active extents fail
safely. Independent Color is read directly when its typed/typeless raw-value SRV
is legal and compute texture loads are supported. Meter, encode, change/look and
decode all retain the source atlas origin. Decode still writes native Output
directly; no output copy or extra command-list submission is introduced.

Creation hooks attach allocation provenance to resources, without retaining them.
Private committed resources and known disjoint placed ranges can use direct reads.
Same-resource or overlapping ranges, and allocation pairs whose independence
cannot be established, keep the input snapshot. Shared heaps and reserved resources
are not assigned private allocation IDs. CreatePlacedResource2 stays untracked
because its castable formats need newer allocation-size handling. Resources made
before observation also stay unknown. One known private committed resource can
prove independence even when the other allocation is unknown.

Typed sRGB and denied-SRV inputs retain the raw snapshot rather than reinterpret
an incompatible view. Snapshot barriers are batched at each copy dependency and
restore the input immediately, avoiding a redundant intermediate SRV state on
aliased Output. Direct Color restores its entry state on success and every early
return. Only mip 0 is transitioned; other mip states are preserved.

All processing settings come from Uplift: model, controls, pass count, encoding,
exposure policy, diffuse white, transfer, motion scale, depth direction,
resolution, FOV and history. AUTO encoding follows Uplift's output colour-space
policy. GAME depth direction follows the same native evaluate's
`DLSSNR.DepthInverted` flag (signed or unsigned integer), defaulting to
non-inverted when absent. An explicit Uplift depth-direction setting overrides
that flag. Native create flags, exposure texture/scales, jitter, reset, control mask, backbuffer, UI,
alpha and UI-correction flags are neither read nor forwarded. History resets
are owned by Uplift (mode/feature/layout changes and skipped work).

Foveated depth and motion follow the same work grid as Color, with a dedicated
depth descriptor table. Missing or unsupported warped depth binds null.
One native chain owns each Present interval; ordinary callbacks cannot stack
another chain, including delayed effects callbacks. Image ownership expires at
Present. Enabled primary-native activity also reserves the following interval's
route, so ordinary DLSS running first cannot starve native After/Replace. This
prediction expires after an interval without fresh primary-native activity;
disabled and auxiliary calls cannot renew it. A first native call arriving after
ordinary NR ran takes over on the next interval, avoiding a second temporal chain.
Successful game evaluations are observed while Uplift is off, so a hotkey enable
can use the native stage immediately. At a Present-to-native handoff, Uplift
leaves the game in charge until the GPU finishes using shared NR buffers at Present.

## Parameter overrides

Only Style, Intensity, Local Tone, Local Structure, Skin Structure and Auto Mask
are temporarily written to existing native keys, with original types/values
restored after success or failure. MaskBlendMode is used by Uplift's own passes;
parameter mode leaves the game's mask mode unchanged.

## Validation

Build and run uplift_native_nr_regression and uplift_hud_present_regression
from build/release in a Visual Studio x64 developer shell. Native tests cover:
mode/config round-trips, invalid-value handling and resets, a strict native
parameter-read allowlist, native depth-direction capture and explicit overrides
through both After/Replace chains, Uplift-owned processing settings, real wrapper
six-key restoration, replacement dispatch,
fallback and duplicate prevention, history, auxiliary views, separate/aliased
Color/Output, atlas pixels, source states, RGBA32F and a depth/motion FOV pixel
oracle. A shared routing sequence covers all three Sources and active native
modes, pre/post-SR, both callback orders, continuous history and disabled-primary
expiry. Focused checks cover absent-primary fallback, first native takeover,
trigger logs, failure recovery and mode-Off fallback.
Encoding tests cover explicit SDR/HDR selections, native UNORM/FP16 and
missing-Color fallback, and ordinary HDR inference. Auto Mask reads are counted
for both integer types alongside restoration on success/failure.
Creation tests cover all seven hooked API variants, private/shared/unknown
allocations and overlapping/disjoint placed resources. Pixel tests compare the
direct and snapshot paths bit for bit using varying SDR/HDR inputs, eight source
formats, nonzero atlas origins, alpha, full/reduced work sizes, one/two passes,
metering, look and nonzero changes from a deterministic shifted-image evaluator.
Multi-mip tests verify source-state restoration on success and evaluate failure.
HUD tests cover execution-stage reporting across Sources and work sizes.
Native FOV depth remapping now uses a single R32F surface and a point-sampled
depth shader; unused multi-input indexing and bilinear sampling have been removed.
Independent model/zero-motion, change/basis and pyramid transitions are batched
at their existing dependency points, without crossing a dispatch.

Reduced and foveated reconstruction use the same compact 2x2 interpolation
footprint for Classic and Edge-aware. Edge-aware retains the original-pixel
luminance guide, sigma and minimum-weight fallback, but no longer reaches
outside the bilinear cell with a 4x4 tent. The fallback reuses its loaded taps.
Native-height/width axes use exact integer coordinates, and a Full foveated
plateau uses an exact integer translation; aligned samples skip guide math and
zero-weight neighbours. The forward FOV map now returns only coordinates,
removing its unused inverse-density result and duplicated density integral.
No resolution floor, edge-density limit or motion endpoint mapping changes.

Run uplift_nr_regression and uplift_vk_nr_regression for 116 impulse-footprint
cases per backend, covering both filters, compute/Present or sampled/in-place,
native axes, FOV centre/ramp/edge, zero falloff, odd extents and a 5K-wide grid.
Outside each interpolation footprint pixels must remain bit-exact originals;
a Full centre impulse must affect exactly one output pixel. Nonconstant guided
fixtures use an independent double-precision four-neighbour reference; the
upstream constant-field and all-guides-rejected fallback goldens are retained.
The narrower kernel trades some spatial averaging for more local edits; these
tests establish support and correctness, not neural-model ghosting quality or
an in-game FPS gain. Strong compression still represents multiple output
pixels with one work texel and requires visual validation in motion.

Input resampling also uses exact integer boundaries for native axes and the
Full FOV plateau. Shared boundaries are calculated identically instead of
adding a rounded ratio to the preceding low edge. The former 0.001-pixel
coverage trim is removed: it hid rounding drift but also discarded real
coverage at near-native Custom scales, visible in the 4097-to-4096 fixtures.
The affine scale and offset use four previously spare pass constants, computed
once on the CPU, and one-texel-wide footprints use a one-dimensional loop.
NR dimensions, grid density and the nonlinear inverse remain unchanged.

The suites add 24 D3D12 and 48 Vulkan input-area cases against a double-precision
area integral with an independent bisection inverse. They cover true subpixel
coverage, native axes, FOV centre/ramp/edge, atlas origins, mirrored padding,
sampled/storage reads, odd and long dimensions, plus bit-exact encode/change
recomputation. Full plateau values are checked bit for bit; non-affine values
allow FP32 inverse error and FP16 storage error in linear light.

The historical encoder-only comparison used per-dispatch GPU timestamp
medians at 2560x1440 with 32 dispatches per sample, two warmup samples and nine
measured samples. Its temporary benchmark mode has been removed. Layouts were
width 50%/native height, native width/height 75%,
Full plus FOV, and 75% on both axes plus FOV. On an RTX 5070 Ti, six alternating
before/after runs measured medians in milliseconds:

| Layout | Before | After |
| --- | ---: | ---: |
| Width 50%, native height | 0.06281 | 0.06290 |
| Native width, height 75% | 0.07365 | 0.07362 |
| Full plus FOV | 0.07195 | 0.07134 |
| Custom 75% plus FOV | 0.07802 | 0.07744 |

These are encoder-only measurements with D3D12 validation enabled, FP32 inputs
and FP16 outputs, not full neural processing or game FPS. They show no material
encoder regression in these four layouts; other hardware and Vulkan require
their own timing comparisons.

The D3D12 identity evaluator validates routing/pixels, not neural-model quality
or in-game latency. Ordinary D3D12/Vulkan NR retain their own regression suites.

## Real runtime timing and reconstruction footprint (2026-12-06)

The historical comparison used a temporary D3D12 benchmark. It loaded
the supplied DLL through `RealHost`, created a real feature and verified finite,
non-identity neural output. It did not replace or write to the supplied DLL.
The test uses a static synthetic FP16 2560x1440 image, one NR pass, preset 1,
style A, intensity 1, Auto Mask on, zero motion and constant depth 0.5. It
includes encode/zero-motion generation, the neural evaluation, preserved-input
change extraction, compute reconstruction and the resource barriers between
frames. It excludes feature creation, CPU submission/fence waits, game work,
optional look/stabilization, input depth/motion remapping and presentation.
The GPU debug layer is enabled; timings are GPU timestamps, not display latency.

The comparison compiled isolated DXIL headers for `encode_cs.hlsl`,
`decode_common.hlsli` and `foveation.hlsli`, recording source hashes in a manifest.
Other shaders and CPU code were held constant. Variant 0 was current and variant
1 was the archived baseline, which predates the compact Edge-aware kernel and
precise input mapping. The temporary benchmark, alternate pipeline wrapper,
archive compiler and CMake targets have been removed; historical logs and
manifests remain in the local build directories listed below.

Hardware: RTX 5070 Ti, driver 621.47. Supplied runtime: 310.9.16.0, SHA-256
`2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f`.
Its creation log confirmed the
`CC_Control_History_Blend_Quantize_With_Teacher_honest_tench_2026_07_04_22_30_weights`
network. Each variant receives 16 untimed warmup frames before 16 timed frames;
nine alternating rounds are repeated in three independent process runs. Values
below are medians of the 27 batch means per variant. FOV uses center 55% on
each axis, horizontal falloff 28% and vertical falloff 15% of output height,
and edge density 50% on each axis.

| Edge-aware layout | NR working size | Reconstruction before/after (ms) | Chain before/after (ms) | Current neural evaluation (ms) |
| --- | --- | --- | --- | ---: |
| Full (direct reconstruction) | 2560x1440 | 0.07725 / 0.07168 | 6.55157 / 6.52487 | 6.37862 |
| Width 100%, height 50% | 2560x720 | 0.13791 / 0.08850 | 3.99101 / 3.95771 | 3.81992 |
| Full plus FOV | 2184x1224 | 0.15458 / 0.09302 | 5.25527 / 5.21904 | 5.03301 |
| Width 100%, height 50%, plus FOV | 2184x612 | 0.15569 / 0.09907 | 3.45494 / 3.39799 | 3.24121 |

Reduced/foveated Edge-aware reconstruction saves 0.0494-0.0616 ms (36-40%).
Classic reconstruction savings in the same three layouts are only 0.0016-0.0048
ms. Whole-chain median savings for Edge-aware are 0.0333, 0.0362 and 0.0569 ms
(about 0.8%, 0.7% and 1.6%). They remain small and noisy: paired batch deltas
cross zero and some runs reverse a whole-chain delta. The network, its pixel
count and its internal receptive field were not optimized by these changes.
Do not interpret the stable reconstruction-stage saving as a guaranteed
whole-frame improvement or reduced input-to-display latency.

`--footprint` independently injects a single 0.75-stop change in a flat change
field and reads back FP16 reconstruction. These are measured bounding boxes of
changed output pixels, ordered width x height, for a central impulse and an
interior edge impulse at work coordinates `(work.width/30, work.height/30)`.
They describe reconstruction support only, not the neural receptive field.

| Edge-aware layout/position | Before | After |
| --- | --- | --- |
| Height 50%, center or uniform edge | 3x6 (18 pixels) | 1x4 (4 pixels) |
| Full plus FOV, center | 3x3 (9 pixels) | 1x1 (1 pixel) |
| Full plus FOV, edge | 5x6 (30 pixels) | 4x4 (14 pixels) |
| Height 50% plus FOV, center | 3x6 (18 pixels) | 1x4 (4 pixels) |
| Height 50% plus FOV, edge | 5x12 (60 pixels) | 4x8 (28 pixels) |

Bounding boxes can contain unchanged pixels, and phase, edge clamping and
FP16 quantization affect exact counts. Classic has the same footprints as the
current Edge-aware on this flat-guide fixture. Native-width/height axes and a
Full FOV plateau are exactly aligned. The input density is unchanged: height
50% still covers two original rows per work row; with edge density 50%, the
vertical edge covers four original rows. Interpolation spreads a work change
over a larger output support, as measured above. Neither test establishes
motion quality or absence of temporal ghosting in a game.

Raw timing logs, footprint readback results, the baseline manifest and pooled
statistics from this local run are in `build/nr-runtime-results/`.

## Further support reduction experiments (2026-12-06)

Two isolated Edge-aware shader candidates were compared with the current
working-tree shader on the same RTX 5070 Ti and supplied 310.9.16.0 runtime.
Neither candidate is part of the production shaders. Classic, input sampling,
NR dimensions and model settings were held constant. In these experiment logs
variant 0 is the current production shader and variant 1 is the candidate.
Each timing row uses nine alternating batches of 16 timed frames per variant,
with 16 warmup frames before each batch and D3D12 validation enabled.

The compact candidate replaces each Edge-aware interpolation fraction `f`
with `saturate(2*f - 0.5)`, retaining at most four neighbour reads. This zeros
the outer quarter-cell weights. The triangle candidate instead uses three
piecewise-affine barycentric weights in each 2x2 cell, removing one diagonal
tap. It reproduces planar ramps but changes interpolation of mixed X/Y detail.

| Fixture | Current | Compact candidate | Triangle candidate |
| --- | --- | --- | --- |
| Height 50%, central impulse | 1x4, 4 pixels | 1x2, 2 pixels | 1x4, 4 pixels |
| Full plus FOV, center | 1x1, 1 pixel | 1x1, 1 pixel | 1x1, 1 pixel |
| Full plus FOV, edge | 4x4, 14 pixels | 3x3, 9 pixels | 4x4, 12 pixels |
| Height 50% plus FOV, edge | 4x8, 28 pixels | 3x6, 18 pixels | 4x8, 24 pixels |

These are the same fixed impulse positions and FP16 readback criteria as the
earlier footprint test, not maximum counts across every warp position/phase.

| Reconstruction timing (ms) | Current / compact | Current / triangle |
| --- | --- | --- |
| Height 50% | 0.08814 / 0.08844 | Not measured: same 1D weights |
| Full plus FOV | 0.09256 / 0.09283 | 0.09254 / 0.09225 |
| Height 50% plus FOV | 0.09897 / 0.09916 | 0.09891 / 0.09817 |

The reconstruction differences are below 0.001 ms in these runs; they do not
establish a meaningful speedup or a general performance guarantee. Neural
evaluation still dominates whole-chain time. Each real-runtime run again
verified finite, non-identity neural output.

The archived `--ramp` and `--surface` diagnostics isolated interpolation quality:
the former reconstructs a known linear stop ramp at half height on a flat
source/guide; the latter reconstructs an alternating +/-0.25-stop 2D field at
half size on both axes. Both report the reconstructed stop values against an
independent double-precision bilinear reference after undoing SDR encoding.
The current shader has small FP16/composition error; these are synthetic
reproduction checks, not perceptual scores for game images.

Compact interpolation produced pairs of identical output rows in the linear
ramp. Maximum error increased from 0.00247 to 0.03359 stops, and mean error
from 0.00113 to 0.02930 stops. At exactly 2x vertical reconstruction the
quarter-cell cutoff behaves as nearest-neighbour sampling, explaining both
the 1x2 support and the lost smooth transition.

Triangle interpolation matched the current shader on the 1D ramp, but the
alternating 2D field's maximum deviation from bilinear increased from 0.00234
to 0.18761 stops (mean 0.00123 to 0.12441). Fixed triangle diagonals change
mixed-axis detail and can introduce directional structure. Its smaller pixel
count also leaves the footprint's width and height unchanged.

Conclusion: these candidates can reduce support/count without a material
timing change in the measured layouts, but neither establishes preserved
image quality. Retain the current production reconstruction. The Full FOV
center already has the minimum 1x1 support; shrinking the half-height 1x4
footprint further sacrifices the existing linear interpolation in this test.
The DLL's own spatial/temporal influence is outside this reconstruction test.

Isolated candidate sources, source-hash manifests and raw GPU/readback logs
are in `build/nr-compact-experiment/` and `build/nr-triangle-experiment/`.

## NR change stabilization (2026-12-06)

This change targets `StabilizeChange`, shared by D3D12 and Vulkan. Its time
constant is fixed at 60 ms; the duration slider, setting field and dedicated
translations are removed. The retired `StabilizeChangeMs` key is ignored on
load and omitted on save. The separate Look stabilizer and its time setting
keep their existing behavior. No additional pass or history texture is introduced.

Motion now maps directly into work pixels, avoiding the UV round trip at
integer displacement. Invalid vectors reject history. Invalid FP16 history
taps are excluded before multiplication, so a zero-weight NaN cannot poison
valid reprojection. A fully supported vector footprint may also win when its
guide is at least as good and its perceptual change match improves beyond
the existing flicker gate. This addresses moving low-contrast changes whose
guide alone previously favored stale stationary history.

Reset/rate-one frames without spatial filtering bypass the tile and barrier.
Valid stationary matches skip reprojection when neither selection rule can
prefer it; vector validity and bounds are still checked. Rejected history
skips clipping/blending. Without spatial filtering, a history already inside
the current pixel's clip margin skips the 3x3 range calculation: the current
pixel belongs to that range, so the result is unchanged. The shared tile is
retained for worse-case clipping, avoiding repeated global neighbor loads.

Both GPU regression executables pass 20 fixture cases, including partial
thread groups, reset, rate one, motion atlas scaling, invalid motion/history,
partial bilinear support, incorrect vectors, dark clipping and flat filtering.
Each backend also feeds GPU output back through 260 frames: alternating
static flicker at 30/60/144 FPS with a 60 ms time constant, plus a moving
low-contrast line. The line retains contrast without a stationary trail;
the static RMS matches the original time constant. In the archived shader,
the one-frame line sample was 0.012871 instead of 0.04 stops and its trailing
pixel retained 0.027130 stops instead of zero. That one-frame fixture is now
covered by the moving-line sequence, which checks every interior column over
20 frames. The changed shader passes the retained fixtures and sequences.
The native NR regression and shipping addon/helper builds also pass.

For isolated timing, the temporary stability benchmark compared the
current shader (variant 0) against an archived shader (variant 1) in the same
process and device. Each of 11 modes at three sizes uses 9 alternating rounds,
32 warmup and 32 measured dispatches per variant. Table values are medians
of round means, then medians across three process runs on RTX 5070 Ti, driver
621.47, with D3D12 validation enabled. These are synthetic shader timings,
not whole-game latency or measurements of the neural network.

| Work size / case | Before ms | After ms | Change |
| --- | ---: | ---: | ---: |
| 2560x1440 static small flicker | 0.046333 | 0.038167 | -17.6% |
| 2560x1440 matching history, integer motion | 0.083251 | 0.061315 | -26.3% |
| 2560x1440 matching history, fractional motion | 0.083046 | 0.061581 | -25.8% |
| 2560x1440 rejected edit | 0.046466 | 0.035068 | -24.5% |
| 2560x1440 flat filter with motion | 0.089331 | 0.071447 | -20.0% |
| 2560x1440 forced integer reprojection | 0.082050 | 0.080416 | -2.0% |
| 2560x1440 flat filter, dense edge reprojection | 0.086024 | 0.090699 | +5.4% |
| 2560x720 matching history, integer motion | 0.036492 | 0.023073 | -36.8% |
| 2560x720 flat filter, dense edge reprojection | 0.039362 | 0.041990 | +6.7% |
| 3840x2160 matching history, integer motion | 0.195664 | 0.145135 | -25.8% |
| 3840x2160 flat filter, dense edge reprojection | 0.200890 | 0.210997 | +5.0% |
| 3840x2160 dark clipping stress | 0.119007 | 0.125214 | +5.2% |

Common matching-history paths improve; dense reprojection with spatial
filtering and some 4K stress paths are slightly slower. Do not claim a
universal performance improvement or lower game latency. Raw data and the
exact baseline are in `build/nr-stability-before/`, with final measurements
in `benchmark-final-run1.log` through `benchmark-final-run3.log`.

The authorized `F:/Optiscaler/nvngx_dlssnr.dll` (310.9.16.0) also completed
an A/B full 2560x1440 chain with `--compare --layout 0 --filter 1 --stabilize`,
including ping-pong change history and the Present flat filter. Both
variants produced finite, non-identity neural output with validation on.
The combined change-extraction/stabilization stage was 0.135976 ms before
and 0.135950 ms after (effectively unchanged). Total chain time was 6.515132
vs 6.599394 ms, dominated by fluctuating neural execution; this run does not
establish a full-chain speedup. Log: `runtime-stabilized-chain.log`.

## Cleanup and retained regression coverage (2026-12-06)

Removed the five temporary runtime/stability benchmark, wrapper and archive
compiler files, their optional CMake targets, and the encoder benchmark mode.
The recorded performance numbers above describe earlier experiments; this
cleanup does not establish an additional GPU speedup.

D3D12 and Vulkan now share one stability fixture/sequence driver. Duplicate
smoke checks and dispatch paths are removed; reset, fixed-60-ms, flat-filter,
history-validation, motion and multi-frame checks remain. Unused 4x4 reference
arrays are removed while fallback values and independent compact-kernel,
input-area and reconstruction references remain.

FOV planning reuses mapped parameters when enforcing minimum NR dimensions,
replacing a single-caller wrapper. Stabilization shares the final history clamp.
Custom-height sizing, FOV mapping, sampling support and temporal acceptance
rules retain their behavior.

```powershell
cmake --build build/release --target uplift_deploy_features_regression uplift_nr_regression uplift_vk_nr_regression uplift_native_nr_regression
build/release/uplift_deploy_features_regression.exe
build/release/uplift_nr_regression.exe
build/release/uplift_vk_nr_regression.exe
build/release/uplift_native_nr_regression.exe
```

On the local MSVC/Ninja setup, explicitly touch affected consumers when changing
headers because localized include output can prevent dependency tracking.

After cleanup, all four regression executables above passed on the RTX 5070 Ti.
The addon and 64-bit helper also rebuilt successfully, including DXIL and SPIR-V
compilation of the shared stabilization shader.
