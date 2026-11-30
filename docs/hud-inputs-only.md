# HUD inputs without frame generation (experimental)

`FGHudInputsOnly=1` under `[Uplift]`, or **HUD inputs only (experimental)** in the
DLSS / Reflex tab, submits `DLSSGMode::eOff` to the wrapped Streamline backend.
It does not set the generated-frame count to zero, discard generated frames,
skip NGX evaluation, or falsify a successful result/presentation count.

## Trying it in a game

1. Exit the game, replace `gitc-uplift.addon64`, then restart.
2. Keep frame generation enabled in the game's own menu.
3. Enable **HUD inputs only (experimental)**. It takes priority over multiplier,
   Dynamic MFG, XMX and the FG-preset drain while enabled.
4. Check **Currently**: the backend must have accepted Off. The HUD-less and
   opacity counters must continue increasing, with **recent tags 1/1**.
5. Set **UI correction** to **On** to protect the HUD during NR at Present.
   **Source = Present** selects that stage explicitly.

Counters are lifetime non-empty tag submissions. Recent means a tag arrived
within two seconds; it does not prove the two textures belong to one frame or
meet size/format/lifetime requirements. Explicitly invalidating tags clears freshness;
normal consumption preserves the last arrival time until it ages out.

Tag collection is independent of **UI correction**. With **HUD inputs only**
enabled and **UI correction On**, Present NR uses valid same-frame HUD-less and
opacity tags while the game's original FG request is On, Auto or Dynamic, even
when the backend is Off and no FG evaluate reads its output.
It copies the HUD-less scene into N, runs NR there, then composes the change onto
the presented frame with the HUD's opacity. Opaque HUD stays unchanged and
partially transparent HUD receives the corresponding blend.

When the game itself requests Off (for example in a menu), ordinary Present NR
runs directly on the full frame including its HUD. It skips the HUD-less copy
and alpha composition, so opaque menu alpha cannot cancel NR's visible change.
Before a supported enabled game request is observed, it also uses the full frame.
The original request is checked at the actual NR callback, including deferred
`OnBeginEffects`. Off consumes that callback's tags without using them; collection
continues, and a later enabled game request resumes correction with fresh valid
tags. Panel/preset replays and the experiment's backend Off do not change this gate.

This mode corrects the HUD only when NR actually runs at ordinary Present.
The ordinary before-effects trigger can run in the Present event or wait for
`OnBeginEffects`. Both prepare HUD inputs at the callback that actually runs NR;
no HUD recording scope remains open across callbacks. Composition restores the
back buffer to Present or render-target state/layout respectively, while N is
always passed to NR in Present state/layout. ReShade effects being enabled does
not by itself reject this ordinary before-effects correction. Technique/early-marker
execution keeps its existing timing and does not use this correction.
It does not activate Before Framegen, arm an outer Present handoff, change Source,
or move pre/post-upscaling NR to Present. FG Off never selects the Before Framegen
mounting point. With the experiment disabled, correction still requires actual
FG reads, the DX12 early path requires FG not Off, and Before Framegen routing
requires active FG. Resource validation remains in force, as do Before Framegen's
early effect/technique timing checks. Ordinary Vulkan correction requires the presenting and effect
runtime queues to be the same; other-queue NR retains its existing path.
Missing or invalid tags fall back for that frame; valid inputs resume immediately,
without a warm-up count or a repeated-dropout lockout.
When NR switches between the presented image and the HUD-less target, the D3D12
and native Vulkan recording contexts reset history before that frame's NR pass.
The mode advances only after a successful evaluation (and native Vulkan
submission), so a failed pass retains the reset for recovery. The Vulkan helper
protocol does not carry this history-reset signal.

With inputs-only correction enabled, an outer D3D12 Present callback that does
not select Before FG recording leaves the tags for ordinary Present or its
deferred begin-effects callback. An active Before FG attempt takes its snapshot
before resource validation or composer creation, including rejected attempts.
With inputs-only correction disabled, outer tag consumption remains unchanged. HUD
image allocation failures and Vulkan composer initialization failures allow
later frames to retry at the same size and format.

The backend's real last `numFramesActuallyPresented` answer and observed NGX FG
Evaluate call count are reported separately. An Evaluate call is not a GPU
dispatch measurement; accepted Off alone is not a measured power saving.

## Failure and restoration

Some games stop producing HUD-less/opacity inputs when the backend is Off.
This mode cannot manufacture those images or force game render passes to run.
If tags stop, disable the experiment; do not infer success from the menu toggle.

Backend refusal is returned and displayed honestly, without falling back to
an enabled request. Unknown options ABI versions are refused without submitting
a guessed structure. Toggle the game FG setting or the experiment to retry.

Disabling replays the game's latest known request, including a game-side Off;
an old enabled request must not revive FG. Requests with caller-owned extension
chains are forwarded during the call but are not cached for later replay. In
that case toggle game FG to supply a new request. A rejected restore keeps the
accepted-Off state visible until the backend accepts a later game request.

The experiment does not eliminate the game's cost of preparing HUD inputs.
Whether inputs survive and how much power is saved require an in-game test.

## Regression

`uplift_fg_hud_inputs_regression` compiles the real Streamline wrapper against
a controlled backend, covering options ABI versions 1–5, repeated requests,
override priority, live switching, game-side Off, refusal/retry, unknown ABI,
extension-chain lifetime, real presentation counts, config and Chinese text.
It also distinguishes original On/Off/On requests from forced backend Off and
panel/preset replays, and resets the original request at shutdown without
allowing stale wrappers to revive correction.
The original-game-request gate covers Off/On recovery, Auto/Dynamic, backend
refusal, unsupported ABI and panel replays that must not revive correction.
`uplift_hud_present_regression` covers D3D12 tag freshness with and without FG
reads, the Before Framegen alpha blend, immediate recovery after repeated missing
opacity, early effect/technique rejection, same-frame target-switch resets,
failed-evaluate recovery, and native-NR status. It also verifies that FG Off cannot
select Before Framegen or arm an outer handoff across DX12 and Vulkan routes,
preserves normal FG-On routing, and checks clear, partial and opaque
HUD pixels without simulating any FG read. `uplift_vk_nr_regression` checks the
same three pixel cases with Vulkan GPU composition and injects
first and partial HUD image-allocation failures and checks cleanup and recovery
with unchanged dimensions and format under Vulkan validation when available.
Both GPU composition regressions also cover a render-target entry at the deferred
begin-effects callback, including clear/partial/opaque HUD pixels and restored
back-buffer state/layout.
The D3D12 regression also exercises outer tag consumption before ordinary
immediate/deferred correction, exclusive ownership when Before FG records, and
the original consumption rules when inputs-only correction is disabled.
