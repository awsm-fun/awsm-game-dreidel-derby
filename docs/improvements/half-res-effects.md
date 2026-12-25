# Half-resolution effects

Some effects are soft by nature. Computing them at full resolution spends four
times the work on detail they blur away. SSR already runs at half resolution
here, and the bloom pyramid starts at half. Two big ones don't.

## Soft shadows (PCSS): 1.7 ms + 0.5 ms blur

The key spotlight's shadow is computed per pixel at full resolution: a 12-tap
blocker search and 16 filter taps into a 4096² shadow atlas, then a two-pass
denoise blur. A penumbra is wide and smooth, so:

- Compute shadow visibility at **half resolution** (a quarter of the pixels),
  then upsample with a depth- and normal-aware filter when shading reads it,
  so the shadow never bleeds across an object's silhouette.
- The denoise blur then runs at half resolution too.
- Contact edges (where a dreidel touches the table) are the one place this
  can show. The renderer's screen-space contact shadows can refine those at
  full resolution if needed.

Estimate: the 2.2 ms becomes about 0.6–0.8 ms. Needs a renderer change (the
prep pass writes the visibility at half size; one upsampling helper reads it).

A no-code alternative to try first: 8 PCSS taps instead of 16 measured
−0.4 ms, and a smaller `pcss_penumbra_scale` (5 today) narrows the blocker
search, which is cheaper on the texture cache.

## Depth of field: 2.6 ms (title screen only)

DoF gathers up to 84 taps a pixel over a 20-pixel radius, at full resolution.
Blurred regions don't need full resolution:

- Gather at **half resolution**, then combine: in-focus pixels keep the
  full-resolution image, blurred ones take the upsampled gather, blended by
  the circle of confusion. This is how most engines do it.
- The near-field (foreground) layer can stay as it is, because it is a small
  part of the screen.

Estimate: 2.6 ms becomes about 0.8–1.0 ms. Needs a renderer change in the
effects pass.

A game-side alternative: DoF only runs on the title screen, where frame rate
matters least, and the governor already lowers resolution there if needed.
Leaving it as is is defensible.

## Not worth it

- **SSR** is already half resolution.
- **Bloom** already works on a half-resolution pyramid.
- **Light culling, classify** cost under 0.2 ms each.
