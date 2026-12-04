# Native NR replacement checks

## What is implemented

The native hook follows DLSSNR.Enabled. Replacement trusts the game's native
input contract and forwards depth, motion, control mask, backbuffer, UI, UI alpha
and DLSSNR.UICorrection without a separate per-resource eligibility filter or
status report. Panel-disabled motion still selects the zero-vector fallback.
For both After and Replace, Depth direction = Game uses the captured
DLSSNR.DepthInverted value, including an explicit false. An absent native flag
falls back to the DLSS create flag. The panel's Normal/Inverted choices override
both game values. Ordinary DLSS still uses its create flag in Game mode.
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
with Source = Present, and missing/stale optional inputs. Depth-direction checks
cover both native modes, conflicting create/evaluate flags, signed/unsigned
capture, missing flags and explicit overrides, including the value and depth
binding reaching the runtime in a two-pass chain. The FOV oracle uses patterned depth,
masks, independent backbuffer/UI/alpha images and nonzero signed motion scales.
It checks mapped sample locations and previous-frame motion endpoints against a
double-precision density-integral inverse solved with bisection, including
off-screen endpoints. This proves GPU plumbing, not neural-model image quality.

## Build and run

Use PowerShell 7 from the repository root. After the normal release build,
enter the Visual Studio x64 developer environment and run:

~~~powershell
cmake --build build/release --target uplift_native_nr_regression
.\build\release\uplift_native_nr_regression.exe
~~~

The panel keeps three exclusive native modes. Parameters overrides controls on
the game's NR handle; After runs Uplift after a successful game NR evaluate;
Replace runs Uplift at that call site and skips the original only on success.
Replace uses Uplift's own runtime feature. The identity regression does not
establish game-owned-handle compatibility, neural image quality or latency.

## Game comparison still required

Compare original NR, replacement at full size, replacement at a fixed smaller
size, then replacement with FOV. Start with one pass, no extra face pass, and
matched runtime/model/settings where possible. Record which inputs actually
reached NR. Test SDR/HDR, camera and object motion, occlusion reveal, thin
geometry, UI transparency, resolution/FOV changes, pause/resume and scene cuts.
Use matched, warmed sequences; compare temporal artifacts, not screenshots alone.
Record GPU stage/total timings, frame-time distribution and memory. Measure
end-to-end input latency separately before making an input-latency claim.
