# TAA + upscaling

Render fewer pixels, jitter them by a sub-pixel amount each frame, and rebuild
the full-resolution image from this frame plus the reprojected history of
earlier ones. It replaces MSAA.

## Why it is the biggest lever here

- **MSAA costs about 4 ms** in this scene (14.9 against 10.7 ms mid-round).
  TAA anti-aliases edges *and* specular / shading aliasing for a resolve
  pass of roughly half a millisecond (estimate).
- Nearly everything else **scales with pixel count**: shading, the shadow
  prep and blur, SSR. At a render scale of 0.67 the scene shades 45% of the
  pixels and TAA rebuilds the rest.
- The resolution governor gets better at its job: it can move the render
  scale every few seconds without a visible pop, because TAA's history lives
  at the output resolution.

Rough target from the renderer plan: mid-round around 7.5 ms at 0.67 against
14.9 ms with MSAA today. That is an estimate until it is built and measured.

## Why it has failed before, and the plan

Earlier TAA attempts in awsm-renderer ghosted. The renderer now has a full
plan in `awsm-renderer/docs/plans/taa-upscaling/`, including a post-mortem of
the old implementation (its motion vectors compared two different surfaces,
and the jitter leaked into them), and tests that judge ghosting by numbers.

## What it means for this game

- **Spinning dreidels** are the hardest case: fast rotation, sharp clearcoat
  highlights, and letters on their faces. They are exactly what the plan's
  motion-vector and flicker tests have to pass on.
- **Particles and sparkles** (ram impact, Miracle Spin) have no motion vectors
  and are marked "reactive": they stay sharp but get less anti-aliasing.
- **The table and room barely move**, so they converge to a very clean image,
  better than MSAA on the wood grain and the string lights.
- The game itself changes very little. The settings page gains a TAA option
  (and presets: Quality 0.67, Balanced 0.58, Performance 0.5), and the
  governor drives `TaaConfig::render_scale` instead of the canvas size. A
  camera cut (title → play) calls `reset_temporal_history()`.
