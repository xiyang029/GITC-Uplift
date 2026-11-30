# Native NR replacement checks and same-handle probe

## What is implemented

The native hook follows DLSSNR.Enabled. Replacement trusts the game's native
input contract and forwards depth, motion, control mask, backbuffer, UI, UI alpha
and DLSSNR.UICorrection without a separate per-resource eligibility filter or
status report. Panel-disabled motion still selects the zero-vector fallback.
Foveation remaps the auxiliary inputs to Uplift's colour grid; an unsupported or
failed remap binds null, and missing remapped HUD inputs disable UI correction.
At the native NGX evaluate boundary, core and optional resource states follow
the DLSS-NR input contract (shader-read inputs and UAV output). The recording pipeline still checks
the colour/output regions and capabilities it needs. Color/Output aliasing uses the
Output UAV contract, with the prepass transitioning the shared texture for its read.

An unsuccessful replacement leaves the game's original NR evaluate running. A
native frame reservation never redirects the chain to Present, even if neither
the replacement nor the original completes. Delayed effects/marker callbacks
also respect that reservation. It ends at the Present boundary. Ordinary Source
routing only yields to an enabled primary native call or completed native work
in the current Present interval. A preceding interval's native activity does not
block Source. Disabled calls receive no Native NR routing or parameter overrides.
An actual enabled native attempt or completed native work still reserves its
interval, even if a later call is disabled; no Present retry is introduced.
With Source = Present, observing an ordinary DLSS evaluate only captures inputs;
it does not switch the active NR chain. Consecutive native frames therefore keep
their history, including when the pre-upscale callback is enabled. An actual
ordinary DLSS pass or ordinary Present still selects its own chain and resets
history on that transition. Native resets use the After-DLSS source's existing
reset debt, which survives skipped or failed evaluations.

The game's call order still matters. If ordinary Source applies Uplift NR first,
a later native After/Replace request does not run another Uplift NR chain and
the game's original evaluate runs. The game may therefore apply its own NR
after ordinary Source in that order. This does not move the Enabled read before
Source or guarantee that Native Replace preempts an earlier ordinary pass.

The regression uses an identity evaluator on a real D3D12 device. It checks
separate and overlapping Color/Output regions, state restoration, failure
handling without Present retries, delayed effects, continuous native history
with Source = Present, and missing/stale optional inputs. The FOV oracle uses patterned depth,
masks, independent backbuffer/UI/alpha images and nonzero signed motion scales.
It checks mapped sample locations and previous-frame motion endpoints against a
double-precision density-integral inverse solved with bisection, including
off-screen endpoints. This proves GPU plumbing, not neural-model image quality.

## Build and run

Use PowerShell 7 from the repository root. After the normal release build,
enter the Visual Studio x64 developer environment and run:

~~~powershell
cmake --build build/release --target uplift_native_nr_regression uplift_native_nr_handle_probe
.\build\release\uplift_native_nr_regression.exe
.\build\release\uplift_native_nr_handle_probe.exe --self-test --frames 30
~~~

The probe's self-test uses GPU copies instead of NR. Its timing numbers measure
the fixture only and must never be presented as DLSS-NR performance results.

## What the real-runtime probe establishes

The probe creates **one** native feature at 1280x720, then evaluates it at
1280x720, 640x360 with separate Color/Output, 640x360 with aliased Color/Output,
and 1280x720 again. The handle and its create-time Width/Height remain unchanged.
A call-local parameter view overrides Color, Output, motion, their regions and
Reset; all other reads reach the original parameter block. Neither the original
block nor its unknown keys are overwritten.

The pre-pass converts a synthetic linear image to the existing model domain;
the post-pass extracts NR's change and upsamples/composes it back onto the
original image. No FOV, game hook, multi-pass or UI mode is added by this probe.
Each phase resets history once and discards four warm-up frames. GPU timestamps
report median pre/NR/post/total and p95 total milliseconds; available native
allocation statistics are also printed. This isolated benchmark submits and
waits for each sample, so it does not measure in-game queueing or input latency.

Supply an existing compatible runtime, and an NGX core if required:

~~~powershell
.\build\release\uplift_native_nr_handle_probe.exe --runtime 'D:\path\nvngx_dlssnr.dll' --core 'D:\path\_nvngx.dll' --frames 60
~~~

No runtime DLL is downloaded or assumed to be present. A missing or incompatible
runtime is a failed prerequisite, not a successful native test. A GPU error,
failed evaluate, constant/untouched or non-finite model output fails the probe.
Even a real-runtime pass only establishes this runtime/feature/configuration's
same-handle size and Color/Output-alias behavior: it does not validate a
game-owned handle or prove visual parity, arbitrary dynamic sizes, FOV support,
or a latency advantage.

Do not infer lower cost from smaller bound textures alone. Compare the NR and
total columns, repeat the run, and inspect the full-return phase for state/history
problems. The full-size total also includes this tool's wrapper: compare the
small-size total against full-size NR alone when estimating whether NR savings
could pay for the wrapper. The game's actual colour preparation can differ.

The panel keeps three exclusive native modes. Parameters overrides controls on
the game's NR handle; After runs Uplift after a successful game NR evaluate;
Replace runs Uplift at that call site and skips the original only on success.
The probe's same-handle experiment is distinct from Replace, which uses Uplift's
own runtime feature. A real-runtime pass does not replace game-owned-handle and
in-game validation.

## Game comparison still required

Compare original NR, replacement at full size, replacement at a fixed smaller
size, then replacement with FOV. Start with one pass, no extra face pass, and
matched runtime/model/settings where possible. Record which inputs actually
reached NR. Test SDR/HDR, camera and object motion, occlusion reveal, thin
geometry, UI transparency, resolution/FOV changes, pause/resume and scene cuts.
Use matched, warmed sequences; compare temporal artifacts, not screenshots alone.
Record GPU stage/total timings, frame-time distribution and memory. Measure
end-to-end input latency separately before making an input-latency claim.
