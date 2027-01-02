# Windows ARM64 WARP aborted on the first canvas submission

**Optics resolved the reproduced failure in [fbf4d3da](https://github.com/formastack/optics/commit/fbf4d3dab2bfc3000a2e240ad8afe9763c2fc8e2).**
A clear of an empty offscreen surface was enough to reproduce a crash first
seen while sliding Wavora’s lyrics panel. Keeping one callable rounded
rectangle evaluator in the optimized compositor restored rendering on the
affected runner.

| Review field | Finding |
| --- | --- |
| Date | 2027-01-02 |
| Author | Codex, from the linked test runs and source revisions |
| Severity | Release blocker for Windows ARM64. No production incidence estimate. |
| Affected components | Optics native canvas compositor on Direct3D 12 and the Windows 11 ARM64 software rasterizer (WARP) |
| Impact | The process terminated before pixel readback. Wavora’s ARM64 package job failed and installation verification was skipped. The x64 package job passed. |
| Scope of resolution | Verified in Optics on system WARP. Downstream Windows verification remains open. Physical GPU behavior is unknown. |

## Symptoms and isolation

The [Wavora regression test](https://github.com/ming2k/wavora/blob/db9f6fff5ba0be41d57ee01f55bfbc9c97b322f9/crates/wavora-ui/src/ui/tests.rs#L5301)
last printed `submit frame` on the first slide at scale 1 and progress
0.05. The process exited with `0xc0000409`. That code alone cannot
locate the fault or establish a stack overwrite.

The [Optics reproducer](../../../libs/gfx/tests/canvas/test_offscreen_composite.c)
kept the 640 × 480 surface and moved clear, 512 × 288 image sampling and
rounded clipping into separate processes. Even `offscreen_clear` stopped
after printing `clear: submitting frame 0`. A small storage kernel passed on
the same runner. This narrowed the investigation to canvas submission
without requiring a window, a UI snapshot or the application’s visual effect.

## Evidence timeline

All times are UTC, from 2027-01-01 through 2027-01-02. The first affected
build and the start of user impact are unknown.

| UTC | Observation |
| --- | --- |
| Jan 1 18:48 | [Wavora ARM64](https://github.com/ming2k/wavora/actions/runs/53181806964/job/164687021381) aborted again on retry with Optics 0.0.143. |
| Jan 1 19:03 | [Optics alone](https://github.com/formastack/optics/actions/runs/53184550206/job/164695696140) passed `d3d12_storage` and failed all three offscreen cases. Both x64 jobs passed. |
| Jan 1 19:17 | A [clear-only shader](https://github.com/formastack/optics/actions/runs/53186018819/job/164700336425) passed the clear that failed with the full compositor. Shrinking the thread group and changing layer storage had failed. |
| Jan 2 07:12–07:13 | [Compiler comparison](https://github.com/formastack/optics/actions/runs/53264293392/job/164950125156) passed the offscreen cases with DXC `-Od` and `-O0` and failed with `-O1`, `-O2` and `-O3`. |
| Jan 2 07:20–07:21 | [Runtime comparison](https://github.com/formastack/optics/actions/runs/53265014582/job/164952372034) held the executable and validated DXIL hashes fixed. System WARP 10.0.26100.10248 failed the offscreen cases before and after Microsoft test packages 1.0.12 and 1.0.21 each passed all 16 integration tests. |
| Jan 2 07:37 | [Quad packets alone](https://github.com/formastack/optics/actions/runs/53266832813/job/164958116480) left 10 of 17 ARM64 integration tests failing. |
| Jan 2 07:46 | [First-clear probes](https://github.com/formastack/optics/actions/runs/53267656703/job/164960725006) still failed after combining changes to sampling, color conversion and corner loops. Sharing the distance function passed with both sampling implementations. These probes ran only the clear case. |
| Jan 2 07:51 | [The production shader on system WARP](https://github.com/formastack/optics/actions/runs/53268295576/job/164962752104) passed 51 headless and 17 integration tests. Both [x64 jobs](https://github.com/formastack/optics/actions/runs/53268295576) passed as well. |

The [runtime comparison source](https://github.com/formastack/optics/blob/7d09cdfe6b869a92d2765066dd6996ae634b40ad/tools/ci/probe-warp.py)
logged the loaded DLL path and compared SHA-256 digests of the offscreen
executable and shader. The [shader probe source](https://github.com/formastack/optics/blob/3d3dcb956729b885ffbd2895ea310a5591baddbd/tools/ci/probe-warp.py#L49)
preserves the exact variants. Both ran in disposable builds after a
failure. The permanent workflow runs the production code on system WARP.

## Trigger and limits of the evidence

A clear still dispatches the full tile compositor. Its compiled program
includes shape evaluation even when the command list contains no rounded
geometry. This explains why simplifying the scene and simplifying the
shader gave different results.

The failure depended on the combination of runtime and generated shader.
Sharing the distance evaluator was sufficient to make the failing probe
pass. Neither the precise failure inside WARP nor a general shader size
limit was established. Changing optimization produced a useful control.
Shipping unoptimized code or substituting a test runtime would have left
the optimized system configuration unverified.

## Who owns the next investigation?

| Evidence | Responsibility |
| --- | --- |
| An independent Optics offscreen draw fails | Optics gfx owns the command encoder, shader, dispatch and pixel readback. Keep the reproducer here. |
| Offscreen paths pass and a bare Optics swapchain fails | Optics gfx owns presentation to the supplied native window. Isolate swapchain creation, resize and presentation. |
| Both Optics paths pass and the host reproduces with a minimal scene | Portico investigates window lifetime, frame scheduling and translation of UI snapshots into canvas calls. |
| The failure requires application content or animation | Wavora reduces the scene and verifies the visual effect, clipping and repeated slides against the exact dependency revision. |

These are starting points. Transfer the smallest failing case with its
inputs, build identities and last successful operation when moving between
layers.

## Resolution and prevention

[ADR-0241](../../adr/0241-native-canvas-quad-packets.md) records the design
and trade-offs. The CPU prepares the four edges of each affine quad. The
GPU evaluates coverage, samples and blends in draw order. Fills, shadows,
layer clips and image clips share one `[noinline]` distance function.
Optimization stays enabled across architectures.

Review also exposed an independent rounding error. Under fractional shear,
opposite edges of one quad can round to different directions. Reusing the
opposite edge’s normal could make both quads blend the pixel centered at
`(12.5, 5.5)` on their shared edge from `(11.5, 3.5)` to `(13.5, 7.5)`.
Both quads now use the same endpoints and complementary inclusion tests.

The previous Windows matrix exercised x64 only. Valid DXIL and passing
x64 tests left ARM64 execution uncovered.

| Owner | Safeguard | Verification |
| --- | --- | --- |
| Optics CI | [Native CLANGARM64 alongside both x64 jobs](../../../.github/workflows/windows.yml) | Verified on the fixed commit with system WARP and required GPU execution. |
| Optics gfx | Independent clear, image and rounded readback processes | Run the [Windows isolation checks](../guides/testing.md#windows-d3d12-frame-submission). Each process must submit and read back four frames. |
| Optics gfx | [Quad ownership test](../../../libs/gfx/tests/canvas/test_quad_ownership.c) | Check pixel color and alpha at the shared edge, including fractional shear, and coverage under rotation, reflection and clipping. |
| Wavora | Existing lyrics curtain GPU regression in the Windows package job | Open at review time. Run on ARM64 with a dependency containing the fix and confirm repeated slides reach readback. |
