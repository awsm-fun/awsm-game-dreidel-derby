// MATTE: the room's shading (scene.rs `apply_shading`, 2026-12-04). A lean stand-in for built-in PBR on the room around
// the board: the authored base colour, metal-roughness and normal maps (each only where the material has one), every
// light with its shadow, the environment's diffuse light, one cheap Blinn-Phong highlight sized by the roughness, a cheap
// fabric sheen (Charlie distribution, Neubelt visibility) where the material had KHR sheen, and the emissive. No
// occlusion map, clearcoat, or PBR's full material evaluation (all five texture slots unpacked up front, extensions): that
// evaluation is what made the room cost what the board does. Measured on the play camera (M1 Max, 3024x1890): see scene.rs.
// includes: textures, ibl, light_access, normal_map   inputs: normals, tangents, view_dir, uv, lights
let M = input.material;
let PI = 3.14159265;
var albedo = M.base_color;
if (M.has_base > 0.5) {
    albedo = albedo * material_sample_base(M, material_uv(input, M.base_uv)).rgb;
}
var emissive = M.emissive;
if (M.has_emissive > 0.5) {
    emissive = emissive * material_sample_emissive(M, material_uv(input, M.emissive_uv)).rgb;
}
var rough = M.rough;
var metal = M.metal;
if (M.has_mr > 0.5) {
    let mr = material_sample_mr(M, material_uv(input, M.mr_uv));
    rough = rough * mr.g;
    metal = metal * mr.b;
}
rough = clamp(rough, 0.05, 1.0);
var n = normalize(input.world_normal);
if (M.has_normal > 0.5) {
    let t = material_sample_normal(M, material_uv(input, M.normal_uv));
    // The two-channel packings (BC5 / EAC-RG11: x,y in .rg; or x in .rgb, y in .a): z from x and y.
    var xy = t.rg * 2.0 - vec2<f32>(1.0);
    if (M.normal_packing == 2u) {
        xy = vec2<f32>(t.r, t.a) * 2.0 - vec2<f32>(1.0);
    }
    var tn = t.rgb * 2.0 - vec3<f32>(1.0);
    if (M.normal_packing != 0u) {
        tn = vec3<f32>(xy, sqrt(max(1.0 - dot(xy, xy), 0.0)));
    }
    tn = vec3<f32>(tn.xy * M.normal_scale, tn.z);
    n = normalize(material_tbn(input) * normalize(tn));
}
let v = normalize(input.surface_to_camera);
let ndv = clamp(dot(n, v), 0.001, 1.0);
let diff = albedo * (1.0 - metal);
let f0 = mix(vec3<f32>(0.04), albedo, metal);
// GGX roughness as a Blinn-Phong exponent (a = rough^2): e = 2 / a^2 - 2, energy-normalised.
let a = rough * rough;
let e = min(2.0 / (a * a) - 2.0, 2048.0);
let spec_norm = (e + 8.0) / (8.0 * PI);
// The highlight is cheap enough to keep everywhere: at grazing angles even rough cloth reflects (Fresnel), which is
// what gives the runner its soft veil.
let spec_on = true;
let sheen_on = M.sheen_rough > 0.0;
let sr = max(M.sheen_rough, 0.07);
var direct = vec3<f32>(0.0);
let count = material_pixel_light_count(input);
for (var i = 0u; i < count; i = i + 1u) {
    let light = material_pixel_light(input, i);
    let s = light_sample(light, n, input.world_position);
    let ndl = clamp(dot(n, s.light_dir), 0.0, 1.0);
    if (ndl <= 0.0) {
        continue;
    }
    var term = diff / PI;
    if (spec_on || sheen_on) {
        let h = normalize(v + s.light_dir);
        let ndh = clamp(dot(n, h), 0.0, 1.0);
        if (spec_on) {
            let fres = f0 + (vec3<f32>(1.0) - f0) * pow(1.0 - clamp(dot(v, h), 0.0, 1.0), 5.0);
            term += fres * (spec_norm * pow(ndh, e));
        }
        if (sheen_on) {
            let d = (2.0 + 1.0 / sr) * pow(max(1.0 - ndh * ndh, 0.0), 0.5 / sr) / (2.0 * PI);
            let vis = 1.0 / (4.0 * (ndl + ndv - ndl * ndv));
            term += M.sheen_color * (d * vis);
        }
    }
    direct += term * ndl * s.radiance * material_pixel_light_shadow(input, i);
}
let irradiance = sample_ibl_diffuse(n);
var ambient = irradiance * diff;
if (spec_on) {
    // Karis' analytic fit of the split-sum environment BRDF (no LUT fetch).
    let c0 = vec4<f32>(-1.0, -0.0275, -0.572, 0.022);
    let c1 = vec4<f32>(1.0, 0.0425, 1.04, -0.04);
    let rr = rough * c0 + c1;
    let a004 = min(rr.x * rr.x, exp2(-9.28 * ndv)) * rr.x + rr.y;
    let ab = vec2<f32>(-1.04, 1.04) * a004 + rr.zw;
    ambient += sample_ibl_specular(reflect(-v, n), rough) * (f0 * ab.x + vec3<f32>(ab.y));
}
if (sheen_on) {
    ambient += irradiance * M.sheen_color * 0.2;
}
return OpaqueShadingOutput(direct + ambient + emissive * M.emissive_strength, 1.0);
