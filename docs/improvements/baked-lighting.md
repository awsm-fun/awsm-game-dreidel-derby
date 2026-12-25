# Baked lighting

The scene has 17 punctual lights and a directional moon. After 0.45 culls the
switched-off ones, about 10 still reach each pixel, because the room lights
have ranges of 8–45 m and the table sits in the middle of the room. Walking
them through the clearcoat material costs **about 2 ms** a frame (measured
twice by switching punctual lights off in the shader: 10.5 → 8.4 ms and
10.8 → 9.2 ms). Most of those
lights never move and never change.

## Which lights could be baked

| Light | Moves or changes? | Bake? |
|---|---|---|
| `L_key` (spot, the only shadow caster) | No, but the dreidels' shadows move | **Keep**: it casts the moving shadows |
| `L_pot`, `L_impact`, `L_miracle` | Game-driven | **Keep** |
| `L_candle_*` (5) | Flicker (`diorama_idle` clip) | Keep, but with shorter ranges; or bake their average and keep one flickering light per group |
| `L_window_cool`, `L_front_fill`, `L_curtain_cool` (spots) | Static | **Bake** |
| `L_lamp`, `L_fairy_spill_sill`, `L_fairy_spill_window` (points) | Static | **Bake** |
| `L_moon_fill` (directional, no shadow) | Static | **Bake** (or keep: one directional is cheap) |
| `L_skins_key`, `L_skins_kick` | Intensity 0 | Already culled since 0.45 |

That is 6–7 lights out of the per-pixel loop for every pixel, and the candles
can lose most of their reach. Estimate: about 1–1.5 ms.

## Three ways to bake, simplest first

1. **Bake into the environment probe.** In Blender, render a cubemap from
   the table's centre with the static room lights on, convert it with
   `awsm-renderer-env-bake` (specular + irradiance), and set it as the scene's
   box-projected IBL. The dreidels and table then get the room's light as
   ambient and reflections, at the IBL's fixed cost (0.7 ms, paid already).
   Then switch those lights off. Works today, no renderer change. Weak spot:
   one probe is one point of view, so the room's own walls get less precise
   light than the table. That matters little, because the camera looks at the
   table.
2. **Shorter ranges.** No baking: give each room light a range that ends at
   the room's surfaces instead of reaching the table, and let the probe
   carry the rest. The cull then drops them for the table's pixels. A
   five-minute experiment in the editor.
3. **Lightmaps for the room geometry.** Bake the static lights into a texture
   per room mesh (Blender Cycles, second UV set) and shade those meshes with
   it. Best quality, but the renderer has no lightmap support today. The mesh
   format already carries a second UV set (`TEXCOORD_1`), so the work is a
   material input plus the shading term. A renderer feature, worth it if more
   games have static rooms.

Recommended: 2, then 1. Judge in the editor against screenshots of the
current look; the goal is "no visible change".

## What to watch

- **Specular highlights from the room lights** on the dreidels' clearcoat (the
  window and lamp reflected in a dreidel) would move into the IBL's
  reflections. Box projection keeps them roughly in place. Check the
  dreidels up close.
- **The candles' flicker on the table** is part of the mood. Keep at least
  the menorah's flicker live.
