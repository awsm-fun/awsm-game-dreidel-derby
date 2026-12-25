# Improvements: frame cost

Where Dreidel Derby's GPU time goes, and three ways to cut it. None of them
is started.

## Today (awsm-renderer 0.45.0, M1 Max, Chrome, 1920×1435)

| | No AA | MSAA 4× |
|---|--:|--:|
| Mid-round | 10.7 ms | 14.9 ms |
| Title screen (adds depth of field) | 14.0 ms | 19.8 ms |

With the default settings the resolution governor renders a Retina window at
about 65% and holds 60 fps (10.6 ms mid-round). So the game is playable. But
it is not "well under budget", MSAA at full resolution doesn't fit, and a
120 Hz display (8.3 ms) is out of reach.

The mid-round 10.7 ms (no AA), by pass:

| Pass | ms | Notes |
|---|--:|---|
| Opaque shading | 5.0 | of which: punctual lights ~2, IBL 0.7 |
| Shadow prep (PCSS, key light) | 1.7 | full resolution, 16 taps + 12-tap blocker search |
| SSR | 1.1 | already half resolution |
| Shadow denoise blur | 0.5 | two passes, full resolution |
| Transparent | 0.5 | |
| Bloom | 0.4 | |
| Light culling, classify, geometry, the rest | < 0.2 each | |

The light loop runs close to the GPU's arithmetic limit: it is not wasting
time, there is just a lot of it. What is left is **how much work** the frame
asks for: how many pixels, how many lights, how many samples. That is what the
three ideas change.

## The three ideas

| | Saves (estimate) | Look | Where the work is |
|---|---|---|---|
| [TAA + upscaling](taa-upscaling.md) | the most: most passes scale with pixels, and MSAA's ~4 ms goes | better edges than MSAA, softer when upscaled | awsm-renderer (planned in detail) |
| [Half-resolution effects](half-res-effects.md) | ~1–1.5 ms in play, ~2 ms more on the title | near-identical | awsm-renderer, small |
| [Baked lighting](baked-lighting.md) | up to ~1.5 ms | identical if done right | the scene (Blender), some renderer support |

The savings are estimates from the measured cost of each pass, not
measurements of the change. Measure each change the way the 0.45 work did
(see the renderer's release notes), because savings don't add up linearly on
this GPU.

Suggested order: half-res effects first (small and contained), then baked
lighting for the room (a content change you can judge in the editor), then
TAA (the big one, and the best result, but it needs the renderer plan carried
out carefully).
