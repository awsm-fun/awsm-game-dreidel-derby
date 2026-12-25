//! Loading the scene bundle, and working out what the app can address in it.
//!
//! The scene is an editor export: `bundle/scene.toml` plus `bundle/assets/…`.
//! The renderer loads it and then tells the app two things about it, by name
//! hash (strings never cross the bridge):
//!
//! * its COLLIDERS, so the app can build its world from the authored scene;
//! * which nodes are DRIVABLE, i.e. can be the target of a `BIND` or the
//!   source of a `SPAWN`.
//!
//! What a collider or a node MEANS (floor, wall, player…) is not decided here.
//! The renderer reports names; the app gives them meaning.

use std::collections::HashMap;

use awsm_renderer::lights::{Light, LightKey};
use awsm_renderer::materials::Material;
use awsm_renderer::materials::MaterialKey;
use awsm_renderer::meshes::MeshKey;
use awsm_renderer::transforms::{Transform, TransformKey};
use awsm_renderer::AwsmRenderer;
use awsm_renderer_materials::dynamic_layout::UniformValue;
use awsm_renderer_scene::{ColliderShape, EditorNode, NodeId, NodeKind, Trs};
use awsm_renderer_scene_loader::{
    load_scene_for_player, set_node_visible, LoadedScene, NodeHandles, ParticleDriver,
};
use awsm_renderer_settings::scene_anti_aliasing;
use glam::{Mat4, Quat, Vec3};

use crate::bridge::{bridge_hash, Collider, Shape};
use crate::early::{self, EarlyAssets};
use crate::page;

/// Everything about the loaded scene that the bridge talks about. The default
/// is an empty scene: what the renderer holds between wiping the old scene
/// and loading it again.
#[derive(Default)]
pub struct SceneIndex {
    /// Every collider node of the scene, in world space.
    pub colliders: Vec<Collider>,
    nodes: Vec<DrivableNode>,
    /// Name hash → index into `nodes`. Several names can lead to the same
    /// entry: a group and the mesh inside it both resolve to that mesh.
    by_name: HashMap<u32, usize>,
    /// The scene's particle emitters. The loader builds them; they only move
    /// when ticked, once per frame.
    pub particles: ParticleDriver,
    /// Every scene node, by the hash of its name and of its path from the top
    /// level (`"actors/dreidel_player/contact_shadow"`), for the commands that
    /// act on a whole subtree (SET_VISIBLE, SET_UNIFORM, SET_LIGHT). The first
    /// node in document order wins a name.
    by_any_name: HashMap<u32, NodeId>,
    /// Each node's renderer handles, authored visibility and children.
    tree: HashMap<NodeId, TreeNode>,
    /// Every light with the transform it hangs from: lights store a world
    /// position of their own, so they are moved after their node each frame
    /// (see [`SceneIndex::sync_lights`]).
    lights: Vec<(LightKey, TransformKey, Option<Vec3>)>,
    /// Depth of field of the gameplay camera (`cam_gameplay`, else the active
    /// camera): its f-stop. The app owns the view; the lens comes from here.
    pub aperture: Option<f32>,
}

pub struct TreeNode {
    pub handles: NodeHandles,
    pub visible: bool,
    pub children: Vec<NodeId>,
}

/// A scene node with renderable meshes, plus everything needed to put it back
/// the way it was authored after the app has driven it.
pub struct DrivableNode {
    /// The transform the node's meshes hang from.
    pub transform: TransformKey,
    /// That transform's authored parent.
    pub parent: Option<TransformKey>,
    /// Its authored transform relative to that parent.
    pub local: Transform,
    /// Its authored transform in world space.
    pub world: Transform,
    pub meshes: Vec<NodeMesh>,
    /// The node's material variants: (hash of the variant's name, material).
    variants: Vec<(u32, MaterialKey)>,
}

pub struct NodeMesh {
    pub key: MeshKey,
    /// The material the mesh was loaded with.
    pub material: MaterialKey,
    /// Where the mesh sits relative to the node, for meshes that hang from a
    /// transform of their own below it (the parts of an imported model).
    /// `None` when the mesh hangs directly from the node's transform.
    pub offset: Option<Transform>,
}

impl SceneIndex {
    /// The drivable node a name hash refers to: the first node with that name
    /// in document order whose subtree contains a mesh.
    pub fn find(&self, name_hash: u32) -> Option<usize> {
        self.by_name.get(&name_hash).copied()
    }

    pub fn node(&self, index: usize) -> &DrivableNode {
        &self.nodes[index]
    }

    /// Calls `f` on the node named (or pathed) `name_hash` and every node
    /// below it. With `skip_hidden`, descendants that were authored hidden
    /// (and everything under them) are left out: showing a prefab must not
    /// also show a hidden effect nested inside it.
    fn for_subtree(&self, name_hash: u32, skip_hidden: bool, mut f: impl FnMut(&TreeNode)) -> bool {
        let Some(&root) = self.by_any_name.get(&name_hash) else {
            return false;
        };
        let mut stack = vec![root];
        while let Some(id) = stack.pop() {
            let Some(node) = self.tree.get(&id) else {
                continue;
            };
            if skip_hidden && id != root && !node.visible {
                continue;
            }
            f(node);
            stack.extend(node.children.iter().copied());
        }
        true
    }

    /// `BRIDGE_CMD_SET_VISIBLE`: shows or hides a node's whole subtree
    /// (meshes, lights, particle emitters).
    pub fn set_visible(&self, renderer: &mut AwsmRenderer, name_hash: u32, visible: bool) {
        let found = self.for_subtree(name_hash, visible, |node| {
            set_node_visible(renderer, &node.handles, visible)
        });
        if !found {
            tracing::warn!("SET_VISIBLE: no scene node has the name hash {name_hash:#010x}");
        }
    }

    /// `BRIDGE_CMD_SET_UNIFORM`: sets the f32 uniform named `uniform_hash` on
    /// every custom-material mesh in a node's subtree that has one. Custom
    /// materials are per mesh in the player, so this touches only that node.
    pub fn set_uniform(
        &self,
        renderer: &mut AwsmRenderer,
        name_hash: u32,
        uniform_hash: u32,
        value: f32,
    ) {
        let mut meshes = Vec::new();
        let found = self.for_subtree(name_hash, false, |node| {
            meshes.extend(node.handles.meshes.iter().copied())
        });
        if !found {
            tracing::warn!("SET_UNIFORM: no scene node has the name hash {name_hash:#010x}");
            return;
        }
        for mesh in meshes {
            set_mesh_uniform(renderer, mesh, uniform_hash, value);
        }
    }

    /// `BRIDGE_CMD_SET_LIGHT`: sets the intensity of every light in a node's
    /// subtree.
    pub fn set_light(&self, renderer: &mut AwsmRenderer, name_hash: u32, intensity: f32) {
        let mut lights = Vec::new();
        let found = self.for_subtree(name_hash, false, |node| lights.extend(node.handles.light));
        if !found {
            tracing::warn!("SET_LIGHT: no scene node has the name hash {name_hash:#010x}");
        }
        for key in lights {
            let _ = renderer.update_light(key, |light| match light {
                Light::Directional { intensity: i, .. }
                | Light::Point { intensity: i, .. }
                | Light::Spot { intensity: i, .. } => *i = intensity,
            });
        }
    }

    /// Moves every point and spot light to where its node now is. Call after
    /// `update_transforms`. A light whose node has not moved costs a compare.
    pub fn sync_lights(&mut self, renderer: &mut AwsmRenderer) {
        for (light, transform, last) in &mut self.lights {
            let Ok(world) = renderer.transforms.get_world(*transform) else {
                continue;
            };
            let (_, rotation, position) = world.to_scale_rotation_translation();
            if last.is_some_and(|p| p.distance_squared(position) < 1e-10) {
                continue;
            }
            *last = Some(position);
            let direction = (rotation * Vec3::NEG_Z).to_array();
            let _ = renderer.update_light(*light, |l| match l {
                Light::Point { position: p, .. } => *p = position.to_array(),
                Light::Spot {
                    position: p,
                    direction: d,
                    ..
                } => {
                    *p = position.to_array();
                    *d = direction;
                }
                Light::Directional { .. } => {}
            });
        }
    }
}

impl DrivableNode {
    /// The material of the variant with this name hash, if the node has one.
    pub fn variant(&self, name_hash: u32) -> Option<MaterialKey> {
        self.variants
            .iter()
            .find(|(hash, _)| *hash == name_hash)
            .map(|(_, material)| *material)
    }
}

thread_local! {
    /// The lighter graphics profile, set once by `init` (see `set_lite`).
    static LITE: std::cell::Cell<bool> = const { std::cell::Cell::new(false) };
    /// `?dev&mat=…` (see `set_dev_mat`).
    static DEV_MAT: std::cell::RefCell<String> = const { std::cell::RefCell::new(String::new()) };
    /// `?dev&hide=…` (see `set_hide`).
    static HIDE: std::cell::RefCell<Vec<String>> = const { std::cell::RefCell::new(Vec::new()) };
}

/// For measuring what costs what (`?dev&hide=glow,window_glass,ssr`): node
/// names to hide, and the effects `ssr`, `dof`, `bloom`, `sscs` to switch
/// off. Empty (the default) changes nothing.
pub fn set_hide(list: &str) {
    let names = list
        .split(',')
        .map(str::trim)
        .filter(|name| !name.is_empty())
        .map(str::to_owned)
        .collect();
    HIDE.with(|cell| *cell.borrow_mut() = names);
}

/// The game's shading policy, applied on every load (2026-12-04). Measured on
/// the play camera (M1 Max, 3024x1890, TAA Quality; `?dev&mat=…` above): the
/// room is 52% of the screen and the board 36%, and per-material shading is
/// about 4 ms of a 16 ms frame. So:
///
/// * the room (`room/…`) shades with `matte` (matte.frag.wgsl): its base and
///   emissive textures and factors, every light with its shadow, the
///   environment's diffuse light and one cheap highlight sized by roughness,
///   without normal, metal-roughness or occlusion maps, clearcoat or sheen;
/// * everything else drops clearcoat and sheen (two PBR variants fewer, so
///   fewer pipelines to compile at start-up too). A clear coat's gloss moves
///   into the base roughness, blended by the coat's strength.
///
/// The scene stays authored as PBR (the editor shows it so); this is how the
/// game draws it. `?dev&mat=pbr` loads it as authored, to compare.
async fn apply_shading(renderer: &mut AwsmRenderer, nodes: &[EditorNode], index: &SceneIndex) {
    use awsm_renderer::core::texture::mipmap::MipmapTextureKind;
    use awsm_renderer::dynamic_materials::MaterialRegistration;
    use awsm_renderer_materials::dynamic::{DynamicMaterial, DynamicTextureBinding};
    use awsm_renderer_materials::dynamic_layout::{
        FieldType, MaterialLayout, TextureSlotRuntime, UniformFieldRuntime,
    };
    use awsm_renderer_materials::{FragmentInputs, MaterialAlphaMode, ShaderIncludes};

    const WGSL: &str = include_str!("matte.frag.wgsl");
    let uniforms = [
        ("base_color", FieldType::Vec3),
        ("emissive", FieldType::Vec3),
        ("sheen_color", FieldType::Vec3),
        ("emissive_strength", FieldType::F32),
        ("metal", FieldType::F32),
        ("rough", FieldType::F32),
        ("sheen_rough", FieldType::F32),
        ("normal_scale", FieldType::F32),
        ("has_base", FieldType::F32),
        ("has_emissive", FieldType::F32),
        ("has_mr", FieldType::F32),
        ("has_normal", FieldType::F32),
        ("base_uv", FieldType::U32),
        ("emissive_uv", FieldType::U32),
        ("mr_uv", FieldType::U32),
        ("normal_uv", FieldType::U32),
        ("normal_packing", FieldType::U32),
    ];
    let slots = [
        ("base", true, MipmapTextureKind::Albedo),
        ("emissive", true, MipmapTextureKind::Albedo),
        ("mr", false, MipmapTextureKind::MetallicRoughness),
        ("normal", false, MipmapTextureKind::Normal),
    ];
    let layout = MaterialLayout {
        uniforms: uniforms
            .iter()
            .map(|(name, ty)| UniformFieldRuntime {
                name: (*name).to_owned(),
                ty: *ty,
            })
            .collect(),
        textures: slots
            .iter()
            .map(|(name, srgb, mipmap_kind)| TextureSlotRuntime {
                name: (*name).to_owned(),
                srgb: *srgb,
                mipmap_kind: *mipmap_kind,
            })
            .collect(),
        buffers: Vec::new(),
    };
    let hash = |text: &str| {
        use std::hash::{Hash, Hasher};
        let mut h = std::collections::hash_map::DefaultHasher::new();
        text.hash(&mut h);
        h.finish()
    };
    let mut includes = ShaderIncludes::empty();
    for key in ["textures", "ibl", "light_access", "normal_map"] {
        includes =
            includes.union(ShaderIncludes::from_key(key).unwrap_or_else(ShaderIncludes::empty));
    }
    let registration = MaterialRegistration {
        name: "dreidel_derby_matte".to_owned(),
        alpha_mode: MaterialAlphaMode::Opaque,
        double_sided: false,
        layout_hash: hash(&format!("{uniforms:?} {slots:?}")),
        wgsl_hash: hash(WGSL),
        layout,
        wgsl_fragment: WGSL.to_owned(),
        buffer_defaults: Vec::new(),
        uniform_defaults: Vec::new(),
        shader_includes: includes,
        fragment_inputs: FragmentInputs::NORMALS
            .union(FragmentInputs::TANGENTS)
            .union(FragmentInputs::VIEW_DIR)
            .union(FragmentInputs::UV)
            .union(FragmentInputs::LIGHTS),
        alpha_wgsl: None,
        wgsl_vertex: None,
        wgsl_helpers: None,
    };
    let matte = match renderer.register_material(registration) {
        Ok(id) => Some(id),
        Err(err) => {
            page::post_error(&format!("the matte material did not register: {err}"));
            None
        }
    };

    fn walk(
        nodes: &[EditorNode],
        prefix: &str,
        index: &SceneIndex,
        out: &mut Vec<(String, MeshKey)>,
    ) {
        for node in nodes {
            let path = if prefix.is_empty() {
                node.name.clone()
            } else {
                format!("{prefix}/{}", node.name)
            };
            if let Some(tree) = index.tree.get(&node.id) {
                out.extend(tree.handles.meshes.iter().map(|m| (path.clone(), *m)));
            }
            walk(&node.children, &path, index, out);
        }
    }
    let mut meshes = Vec::new();
    walk(nodes, "", index, &mut meshes);

    let mut made: HashMap<(MaterialKey, bool), MaterialKey> = HashMap::new();
    let (mut to_matte, mut to_plain, mut kept) = (0, 0, 0);
    for (path, mesh) in &meshes {
        let Ok(key) = renderer.meshes.get(*mesh).map(|m| m.material_key) else {
            continue;
        };
        if renderer.materials.is_transparency_pass(key) {
            continue;
        }
        let Ok(Material::Pbr(pbr)) = renderer.materials.get(key) else {
            continue;
        };
        let room = path == "room" || path.starts_with("room/");
        // The matte shader samples a texture as it is: none with a UV
        // transform or the default sampler (none of the room's have either).
        let simple = |t: &Option<awsm_renderer_materials::MaterialTexture>| {
            t.as_ref()
                .is_none_or(|t| t.transform_key.is_none() && t.sampler_key.is_some())
        };
        let as_matte = room
            && matte.is_some()
            && simple(&pbr.base_color_tex)
            && simple(&pbr.emissive_tex)
            && simple(&pbr.metallic_roughness_tex)
            && simple(&pbr.normal_tex);
        if !as_matte && pbr.clearcoat.is_none() && pbr.sheen.is_none() {
            if room {
                kept += 1;
            }
            continue;
        }
        let new_key = match made.get(&(key, as_matte)) {
            Some(k) => *k,
            None => {
                let material = if as_matte {
                    let bind = |t: &Option<awsm_renderer_materials::MaterialTexture>| {
                        t.as_ref().and_then(|t| {
                            t.sampler_key.map(|sampler| DynamicTextureBinding::Pooled {
                                texture: t.key,
                                sampler,
                            })
                        })
                    };
                    let uv = |t: &Option<awsm_renderer_materials::MaterialTexture>| {
                        t.as_ref().and_then(|t| t.uv_index).unwrap_or(0)
                    };
                    let [r, g, b, _] = pbr.base_color_factor;
                    let has = |t: &Option<awsm_renderer_materials::MaterialTexture>| {
                        UniformValue::F32(if t.is_some() { 1.0 } else { 0.0 })
                    };
                    let (sheen_color, sheen_rough) =
                        pbr.sheen.as_ref().map_or(([0.0; 3], 0.0), |sh| {
                            (sh.color_factor, sh.roughness_factor.max(0.01))
                        });
                    let values = vec![
                        UniformValue::Vec3([r, g, b]),
                        UniformValue::Vec3(pbr.emissive_factor),
                        UniformValue::Vec3(sheen_color),
                        UniformValue::F32(
                            pbr.emissive_strength.as_ref().map_or(1.0, |e| e.strength),
                        ),
                        UniformValue::F32(pbr.metallic_factor),
                        UniformValue::F32(pbr.roughness_factor),
                        UniformValue::F32(sheen_rough),
                        UniformValue::F32(pbr.normal_scale),
                        has(&pbr.base_color_tex),
                        has(&pbr.emissive_tex),
                        has(&pbr.metallic_roughness_tex),
                        has(&pbr.normal_tex),
                        UniformValue::U32(uv(&pbr.base_color_tex)),
                        UniformValue::U32(uv(&pbr.emissive_tex)),
                        UniformValue::U32(uv(&pbr.metallic_roughness_tex)),
                        UniformValue::U32(uv(&pbr.normal_tex)),
                        UniformValue::U32(pbr.normal_packing & 3),
                    ];
                    Material::Custom(Box::new(DynamicMaterial {
                        shader_id: matte.expect("as_matte implies a matte id"),
                        alpha_mode: MaterialAlphaMode::Opaque,
                        double_sided: pbr.double_sided(),
                        uniform_overridden: vec![false; values.len()],
                        values,
                        textures: vec![
                            bind(&pbr.base_color_tex),
                            bind(&pbr.emissive_tex),
                            bind(&pbr.metallic_roughness_tex),
                            bind(&pbr.normal_tex),
                        ],
                        buffers: Vec::new(),
                    }))
                } else {
                    let mut plain = (**pbr).clone();
                    if let Some(coat) = plain.clearcoat.take() {
                        let k = coat.factor.clamp(0.0, 1.0);
                        plain.roughness_factor =
                            plain.roughness_factor * (1.0 - k) + coat.roughness_factor * k;
                    }
                    plain.sheen = None;
                    Material::Pbr(Box::new(plain))
                };
                let k = renderer.materials.insert(
                    material,
                    &renderer.textures,
                    &renderer.dynamic_materials,
                    &renderer.extras_pool,
                );
                made.insert((key, as_matte), k);
                k
            }
        };
        if renderer.set_mesh_material(*mesh, new_key).is_ok() {
            if as_matte {
                to_matte += 1;
            } else {
                to_plain += 1;
            }
        }
    }
    if let Err(err) = renderer.commit_load(|_| {}).await {
        page::post_error(&format!("shading: {err}"));
    }
    page::post_progress(&format!(
        "shading: {to_matte} room meshes matte ({kept} kept PBR), {to_plain} without clearcoat or sheen"
    ));
}

/// A dev probe of what the materials cost (`?dev&mat=…`, 2026-12-04):
///
/// * `dump` lists every material with its shading model, PBR features and
///   texture slots, and the meshes (by scene path) that use it.
/// * `unlit:a,b` turns the PBR meshes under the named nodes unlit (their base
///   colour and texture kept): the most a cheaper shader there could save.
/// * `toon:a,b` gives them the built-in Toon shader instead: lit by every
///   light, but no PBR material evaluation (a stand-in for a cheap matte one).
/// * `plain:a,b` keeps their PBR but drops clearcoat, sheen and specular.
/// * `mask:a,b` paints the opaque meshes under the named nodes white and every
///   other opaque mesh black, all unlit, to measure their screen coverage.
pub fn set_dev_mat(spec: &str) {
    DEV_MAT.with(|cell| *cell.borrow_mut() = spec.trim().to_owned());
}

fn describe_material(renderer: &AwsmRenderer, key: MaterialKey) -> String {
    use awsm_renderer_materials::pbr::PbrFeatures;
    match renderer.materials.get(key) {
        Ok(Material::Pbr(m)) => {
            let slots = [
                ("base", m.base_color_tex.is_some()),
                ("mr", m.metallic_roughness_tex.is_some()),
                ("normal", m.normal_tex.is_some()),
                ("occl", m.occlusion_tex.is_some()),
                ("emis", m.emissive_tex.is_some()),
            ]
            .iter()
            .filter(|(_, on)| *on)
            .map(|(name, _)| *name)
            .collect::<Vec<_>>()
            .join("+");
            format!(
                "PBR features {:#x} tex [{slots}] metal {:.2} rough {:.2}{}",
                PbrFeatures::from_material(m).bits(),
                m.metallic_factor,
                m.roughness_factor,
                if renderer.materials.is_transparency_pass(key) {
                    " TRANSPARENT"
                } else {
                    ""
                }
            )
        }
        Ok(Material::Unlit(_)) => "UNLIT".to_owned(),
        Ok(Material::Toon(_)) => "TOON".to_owned(),
        Ok(Material::FlipBook(_)) => "FLIPBOOK".to_owned(),
        Ok(Material::Custom(dm)) => format!(
            "CUSTOM {}",
            renderer
                .dynamic_material_registration(dm.shader_id)
                .map_or_else(|| format!("{:?}", dm.shader_id), |r| r.name.clone())
        ),
        Err(_) => "?".to_owned(),
    }
}

async fn apply_dev_mat(
    renderer: &mut AwsmRenderer,
    nodes: &[EditorNode],
    index: &SceneIndex,
    spec: &str,
) {
    use awsm_renderer_materials::unlit::UnlitMaterial;
    use awsm_renderer_materials::MaterialAlphaMode;
    // Every mesh with its scene path.
    fn walk(
        nodes: &[EditorNode],
        prefix: &str,
        index: &SceneIndex,
        out: &mut Vec<(String, MeshKey)>,
    ) {
        for node in nodes {
            let path = if prefix.is_empty() {
                node.name.clone()
            } else {
                format!("{prefix}/{}", node.name)
            };
            if let Some(tree) = index.tree.get(&node.id) {
                out.extend(tree.handles.meshes.iter().map(|m| (path.clone(), *m)));
            }
            walk(&node.children, &path, index, out);
        }
    }
    let mut meshes = Vec::new();
    walk(nodes, "", index, &mut meshes);
    let (mode, names) = spec.split_once(':').unwrap_or((spec, ""));
    let picked: std::collections::HashSet<MeshKey> = names
        .split(',')
        .filter(|n| !n.is_empty())
        .flat_map(|name| {
            let mut found = Vec::new();
            index.for_subtree(bridge_hash(name), false, |node| {
                found.extend(node.handles.meshes.iter().copied())
            });
            found
        })
        .collect();
    let material_of = |renderer: &AwsmRenderer, mesh: MeshKey| {
        renderer.meshes.get(mesh).map(|m| m.material_key).ok()
    };
    match mode {
        "dump" => {
            let mut by_material: Vec<(MaterialKey, Vec<String>)> = Vec::new();
            for (path, mesh) in &meshes {
                let Some(key) = material_of(renderer, *mesh) else {
                    continue;
                };
                match by_material.iter_mut().find(|(k, _)| *k == key) {
                    Some((_, paths)) => paths.push(path.clone()),
                    None => by_material.push((key, vec![path.clone()])),
                }
            }
            for (key, mut paths) in by_material {
                paths.dedup();
                page::post_progress(&format!(
                    "[mat] {} :: {} mesh(es): {}",
                    describe_material(renderer, key),
                    paths.len(),
                    paths.join(" | ")
                ));
            }
        }
        "unlit" | "toon" | "plain" | "mask" => {
            let mut made: HashMap<MaterialKey, MaterialKey> = HashMap::new();
            let mut white = None;
            let mut black = None;
            let mut swapped = 0;
            for (_, mesh) in &meshes {
                let Some(key) = material_of(renderer, *mesh) else {
                    continue;
                };
                let Ok(material) = renderer.materials.get(key) else {
                    continue;
                };
                if material.is_transparency_pass() {
                    continue;
                }
                let inside = picked.contains(mesh);
                let new_key = if mode == "plain" {
                    // Full PBR, without the extensions that cost a second
                    // lobe (clearcoat, sheen) or extra terms (specular).
                    let Material::Pbr(pbr) = material else {
                        continue;
                    };
                    if !inside
                        || (pbr.clearcoat.is_none()
                            && pbr.sheen.is_none()
                            && pbr.specular.is_none())
                    {
                        continue;
                    }
                    match made.get(&key) {
                        Some(k) => *k,
                        None => {
                            let mut plain = (**pbr).clone();
                            plain.clearcoat = None;
                            plain.sheen = None;
                            plain.specular = None;
                            let k = renderer.materials.insert(
                                Material::Pbr(Box::new(plain)),
                                &renderer.textures,
                                &renderer.dynamic_materials,
                                &renderer.extras_pool,
                            );
                            made.insert(key, k);
                            k
                        }
                    }
                } else if mode == "unlit" || mode == "toon" {
                    let Material::Pbr(pbr) = material else {
                        continue;
                    };
                    if !inside {
                        continue;
                    }
                    match made.get(&key) {
                        Some(k) => *k,
                        None => {
                            let swapped_material = if mode == "toon" {
                                // A lit, cheap stand-in: smooth diffuse, a soft highlight.
                                let mut toon = awsm_renderer_materials::toon::ToonMaterial::new(
                                    MaterialAlphaMode::Opaque,
                                    pbr.double_sided(),
                                );
                                toon.base_color_factor = pbr.base_color_factor;
                                toon.base_color_tex = pbr.base_color_tex.clone();
                                toon.emissive_factor = pbr.emissive_factor;
                                toon.emissive_tex = pbr.emissive_tex.clone();
                                toon.diffuse_bands = 0;
                                toon.rim_strength = 0.0;
                                Material::Toon(Box::new(toon))
                            } else {
                                let mut unlit = UnlitMaterial::new(
                                    MaterialAlphaMode::Opaque,
                                    pbr.double_sided(),
                                );
                                unlit.base_color_factor = pbr.base_color_factor;
                                unlit.base_color_tex = pbr.base_color_tex.clone();
                                Material::Unlit(unlit)
                            };
                            let k = renderer.materials.insert(
                                swapped_material,
                                &renderer.textures,
                                &renderer.dynamic_materials,
                                &renderer.extras_pool,
                            );
                            made.insert(key, k);
                            k
                        }
                    }
                } else {
                    let slot = if inside { &mut white } else { &mut black };
                    *slot.get_or_insert_with(|| {
                        let mut unlit = UnlitMaterial::new(MaterialAlphaMode::Opaque, true);
                        let v = if inside { 1.0 } else { 0.0 };
                        unlit.base_color_factor = [v, v, v, 1.0];
                        renderer.materials.insert(
                            Material::Unlit(unlit),
                            &renderer.textures,
                            &renderer.dynamic_materials,
                            &renderer.extras_pool,
                        )
                    })
                };
                if renderer.set_mesh_material(*mesh, new_key).is_ok() {
                    swapped += 1;
                }
            }
            if let Err(err) = renderer.commit_load(|_| {}).await {
                page::post_error(&format!("dev mat: {err}"));
            }
            page::post_progress(&format!(
                "dev mat {mode}: {swapped} meshes swapped ({} picked)",
                picked.len()
            ));
        }
        _ => tracing::warn!("dev mat: unknown mode {mode:?} (dump, unlit:a,b, mask:a,b)"),
    }
}

fn apply_hide(scene: &mut awsm_renderer_scene::Scene, hide: &[String]) {
    fn walk(node: &mut EditorNode, hide: &[String], hidden: &mut usize) {
        if hide.contains(&node.name) {
            node.visible = false;
            *hidden += 1;
        }
        for child in &mut node.children {
            walk(child, hide, hidden);
        }
    }
    let has = |token: &str| hide.iter().any(|name| name.as_str() == token);
    if has("ssr") {
        scene.post_process.ssr.enabled = false;
    }
    if has("dof") {
        scene.post_process.dof = false;
    }
    if has("bloom") {
        scene.post_process.bloom = false;
    }
    if has("sscs") {
        scene.shadows.sscs_enabled = false;
    }
    let mut hidden = 0;
    for node in &mut scene.nodes {
        walk(node, hide, &mut hidden);
    }
    page::post_progress(&format!("dev: hid {hidden} nodes ({})", hide.join(", ")));
}

/// Phones and weak GPUs: every load (and reload) of the scene trims its most
/// expensive passes. The scene as authored is the desktop's; this changes
/// nothing unless the page asks for it (Settings → Graphics, a touch screen's
/// default).
pub fn set_lite(lite: bool) {
    LITE.with(|cell| cell.set(lite));
}

/// The lite profile on the scene already on screen (2026-12-04): the page's
/// automatic last resort, so a struggling device does not wait for a reload.
/// The same trims as [`apply_lite`], made through the renderer's live API:
/// no light casts, no contact shadows, SSR or depth of field. A later scene
/// reload keeps it (`LITE` is set). Returns how many lights stopped casting.
pub async fn go_lite(renderer: &mut AwsmRenderer, index: &SceneIndex) -> Result<usize, String> {
    set_lite(true);
    let mut casters = 0;
    for (key, _, _) in &index.lights {
        let _ = renderer.update_light_shadow(*key, |params| {
            if params.cast {
                params.cast = false;
                casters += 1;
            }
        });
    }
    let mut shadows = renderer.shadows_config().clone();
    shadows.sscs_enabled = false;
    renderer.set_shadows_config(shadows);
    let mut post = renderer.post_processing.clone();
    post.ssr.enabled = false;
    post.dof = false;
    renderer
        .set_post_processing(post)
        .await
        .map_err(|err| format!("lite graphics: post-processing: {err}"))?;
    // The contact shadows are a compile-time switch of the material
    // pipelines: they rebuild here.
    renderer
        .commit_load(|_| {})
        .await
        .map_err(|err| format!("lite graphics: pipelines: {err}"))?;
    Ok(casters)
}

/// The lite profile (2026-12-03): no shadow maps at all (no light casts;
/// the dreidels keep their blob shadows, which are meshes), no contact
/// shadows, no screen-space reflections, no depth of field. Bloom stays: the
/// candles' glow is the look.
fn apply_lite(scene: &mut awsm_renderer_scene::Scene) {
    use awsm_renderer_scene::{LightConfig, NodeKind};
    fn walk(node: &mut EditorNode, casters: &mut usize) {
        if let NodeKind::Light(light) = &mut node.kind {
            let shadow = match light {
                LightConfig::Directional { shadow, .. }
                | LightConfig::Point { shadow, .. }
                | LightConfig::Spot { shadow, .. } => shadow,
            };
            if shadow.cast {
                shadow.cast = false;
                *casters += 1;
            }
        }
        for child in &mut node.children {
            walk(child, casters);
        }
    }
    let mut casters = 0;
    for node in &mut scene.nodes {
        walk(node, &mut casters);
    }
    scene.shadows.sscs_enabled = false;
    scene.post_process.ssr.enabled = false;
    scene.post_process.dof = false;
    page::post_progress(&format!(
        "graphics: lite ({casters} shadow-casting lights off)"
    ));
}

/// Fetches the bundle under `base_url` (the absolute URL of the site root,
/// ending in `/`), loads it into the renderer, and indexes it.
pub async fn load(renderer: &mut AwsmRenderer, base_url: &str) -> Result<SceneIndex, String> {
    let bundle_url = format!("{base_url}bundle");
    let scene_url = format!("{bundle_url}/scene.toml");

    // The renderer built no pipelines yet, it only reserved them. Compiling
    // them is GPU-driver work and fetching the scene is network work, so the
    // two run side by side instead of one after the other.
    page::post_progress(
        "compiling core render pipelines + fetching scene… \
         (first visit can take a while — cached after)",
    );
    let (compiled, scene) =
        futures::join!(renderer.ensure_config_pipelines(), fetch_scene(&scene_url));
    let compiled =
        compiled.map_err(|err| format!("could not compile the render pipelines: {err}"))?;
    let mut scene = scene?;
    let hide = HIDE.with(|cell| cell.borrow().clone());
    if !hide.is_empty() {
        apply_hide(&mut scene, &hide);
    }
    if LITE.with(std::cell::Cell::get) {
        apply_lite(&mut scene);
        page::post_progress("graphics: lite (no shadow maps, reflections or depth of field)");
    }
    page::post_progress(&format!(
        "core pipelines ready ({compiled}) · scene parsed ({} nodes)",
        scene.nodes.len()
    ));

    // The anti-aliasing is the page's choice (its Settings), and the renderer
    // already runs it. The loader applies the scene's authored anti-aliasing,
    // so the scene is given the renderer's: the loader then changes nothing,
    // and nothing is compiled for a mode this session does not use.
    scene.post_process.anti_aliasing = scene_anti_aliasing(&renderer.anti_aliasing);

    // The loader asks for bundle-relative paths (`assets/<id>.png`, …) and
    // this fetches them from next to `scene.toml`, or takes them from the
    // worker's script, which started downloading the packs at once (see
    // crate::early).
    let assets = EarlyAssets::new(bundle_url);
    // Several load phases report the same counts back to back; only pass on
    // lines that changed, and skip empty phases.
    let mut last_line = String::new();
    let loaded = load_scene_for_player(renderer, &scene, &assets, |phase| {
        let line = phase.label();
        if line != last_line && !line.contains("0/0") {
            page::post_progress(&line);
            last_line = line;
        }
    })
    .await
    .map_err(|err| format!("could not load the scene: {err:#}"))?;

    // The loader only stores each node's transform relative to its parent.
    // This resolves the hierarchy, so that world transforms can be read below.
    renderer.update_transforms();

    let mut colliders = Vec::new();
    for node in &scene.nodes {
        collect_colliders(
            node,
            Mat4::IDENTITY,
            bridge_hash(&node.name),
            &mut colliders,
        );
    }

    let mut index = SceneIndex {
        colliders,
        nodes: Vec::new(),
        by_name: HashMap::new(),
        particles: ParticleDriver::new(&loaded),
        by_any_name: HashMap::new(),
        tree: HashMap::new(),
        lights: Vec::new(),
        aperture: None,
    };
    index_nodes(&scene.nodes, "", renderer, &loaded, &mut index);
    index.aperture = find_aperture(&scene);
    let dev_mat = DEV_MAT.with(|cell| cell.borrow().clone());
    if dev_mat != "pbr" {
        apply_shading(renderer, &scene.nodes, &index).await;
    }
    if !dev_mat.is_empty() && dev_mat != "pbr" {
        apply_dev_mat(renderer, &scene.nodes, &index, &dev_mat).await;
    }
    tracing::info!(
        "scene loaded: {} colliders, {} drivable nodes, {} particle emitters",
        index.colliders.len(),
        index.nodes.len(),
        index.particles.len()
    );
    Ok(index)
}

async fn fetch_scene(url: &str) -> Result<awsm_renderer_scene::Scene, String> {
    // Started by the worker's script when the worker started (crate::early),
    // revalidated as below.
    if let Some(bytes) = early::take(url).await {
        let text =
            String::from_utf8(bytes).map_err(|err| format!("could not read {url}: {err}"))?;
        return awsm_renderer_scene::scene_from_toml(&text)
            .map_err(|err| format!("could not parse {url}: {err}"));
    }
    // `NoCache` still uses the HTTP cache but revalidates first, so a
    // re-exported scene is picked up by a plain page reload.
    let response = gloo_net::http::Request::get(url)
        .cache(web_sys::RequestCache::NoCache)
        .send()
        .await
        .map_err(|err| format!("could not fetch {url}: {err}"))?;
    if !response.ok() {
        return Err(format!("could not fetch {url}: HTTP {}", response.status()));
    }
    let text = response
        .text()
        .await
        .map_err(|err| format!("could not read {url}: {err}"))?;
    awsm_renderer_scene::scene_from_toml(&text)
        .map_err(|err| format!("could not parse {url}: {err}"))
}

/// Walks `node`'s subtree and records every collider in world space.
///
/// World transforms are composed here from the authored data (parent × local
/// down the tree) rather than read back from the renderer, so this depends on
/// nothing but the scene file.
fn collect_colliders(node: &EditorNode, parent_world: Mat4, root: u32, out: &mut Vec<Collider>) {
    // A prefab subtree is a template for instances, not part of the world.
    if node.prefab {
        return;
    }
    let world = parent_world * trs_matrix(&node.transform);

    if let NodeKind::Collider(collider) = &node.kind {
        let (scale, rotation, translation) = world.to_scale_rotation_translation();
        match scaled_shape(collider, scale) {
            Some(shape) => out.push(Collider {
                name: bridge_hash(&node.name),
                root,
                shape,
                translation: translation.to_array(),
                rotation: rotation.to_array(),
            }),
            None => tracing::warn!(
                "collider '{}' has a shape the bridge has no record for; it is not reported",
                node.name
            ),
        }
    }

    for child in &node.children {
        collect_colliders(child, world, root, out);
    }
}

/// A scene collider shape as the bridge describes shapes, or `None` for the
/// kinds the bridge does not carry.
///
/// A collider has no scale of its own on the other side of the bridge, so the
/// node's accumulated world scale is folded into the dimensions. That is exact
/// for uniform scale and for axis-aligned boxes; for a round shape under
/// non-uniform scale the largest affected axis is used, which errs on the side
/// of a collider that is too big rather than too small.
fn scaled_shape(collider: &ColliderShape, scale: Vec3) -> Option<Shape> {
    let scale = scale.abs();
    // Capsules, cylinders and cones stand along local Y.
    let radial = scale.x.max(scale.z);
    Some(match *collider {
        ColliderShape::Box { half_extents } => Shape::Box {
            half_extents: (Vec3::from_array(half_extents) * scale).to_array(),
        },
        ColliderShape::Sphere { radius } => Shape::Sphere {
            radius: radius * scale.max_element(),
        },
        ColliderShape::Capsule {
            half_height,
            radius,
        } => Shape::Capsule {
            half_height: half_height * scale.y,
            radius: radius * radial,
        },
        ColliderShape::Cylinder {
            half_height,
            radius,
        } => Shape::Cylinder {
            half_height: half_height * scale.y,
            radius: radius * radial,
        },
        ColliderShape::Cone {
            half_height,
            radius,
        } => Shape::Cone {
            half_height: half_height * scale.y,
            radius: radius * radial,
        },
        _ => return None,
    })
}

/// Registers every node in `nodes` (and below) by name and by path.
///
/// A name addresses the node ITSELF, group or mesh: binding a group drives the
/// group's transform, so everything under it (child meshes, effects, the
/// clips animating its children) comes along. The first node with a name, in
/// document order, wins; a path (`"actors/dreidel_player/wobble"`) is unique.
fn index_nodes(
    nodes: &[EditorNode],
    parent_path: &str,
    renderer: &AwsmRenderer,
    loaded: &LoadedScene,
    index: &mut SceneIndex,
) {
    for node in nodes {
        // The loader keeps prefab subtrees out of the live world.
        if node.prefab {
            continue;
        }
        let path = if parent_path.is_empty() {
            node.name.clone()
        } else {
            format!("{parent_path}/{}", node.name)
        };
        let Some(handles) = loaded.nodes.get(&node.id) else {
            continue;
        };
        index.tree.insert(
            node.id,
            TreeNode {
                handles: handles.clone(),
                visible: node.visible,
                children: node
                    .children
                    .iter()
                    .filter(|c| !c.prefab)
                    .map(|c| c.id)
                    .collect(),
            },
        );
        if let Some(light) = handles.light {
            index.lights.push((light, handles.transform, None));
        }

        let mut keys = vec![bridge_hash(&node.name)];
        if path != node.name {
            keys.push(bridge_hash(&path));
        }
        // 0 means "none" on the bridge.
        keys.retain(|&k| k != 0);
        for &key in &keys {
            index.by_any_name.entry(key).or_insert(node.id);
        }
        let wanted: Vec<u32> = keys
            .into_iter()
            .filter(|k| !index.by_name.contains_key(k))
            .collect();
        if !wanted.is_empty() {
            if let Some(drivable) = capture(node, renderer, loaded) {
                index.nodes.push(drivable);
                let slot = index.nodes.len() - 1;
                for key in wanted {
                    index.by_name.insert(key, slot);
                }
            }
        }
        index_nodes(&node.children, &path, renderer, loaded, index);
    }
}

/// Every plain mesh in `node`'s subtree (itself included).
///
/// Skinned and cluster-LOD meshes are left out on purpose: posing one takes
/// more than a transform (a skeleton, per-mesh paging state), which the bind /
/// spawn commands do not carry.
fn subtree_meshes<'a>(node: &'a EditorNode, out: &mut Vec<&'a EditorNode>) {
    if node.prefab {
        return;
    }
    if matches!(node.kind, NodeKind::Mesh { .. }) {
        out.push(node);
    }
    for child in &node.children {
        subtree_meshes(child, out);
    }
}

/// Records a node's renderer handles and its authored state. Must run while
/// the scene is still exactly as loaded.
fn capture(
    node: &EditorNode,
    renderer: &AwsmRenderer,
    loaded: &LoadedScene,
) -> Option<DrivableNode> {
    let handles = loaded.nodes.get(&node.id)?;
    let transforms = &renderer.transforms;
    let world = *transforms.get_world(handles.transform).ok()?;

    let mut mesh_nodes = Vec::new();
    subtree_meshes(node, &mut mesh_nodes);
    let mut meshes = Vec::new();
    let mut variants: Vec<(u32, MaterialKey)> = Vec::new();
    for mesh_node in mesh_nodes {
        let Some(mesh_handles) = loaded.nodes.get(&mesh_node.id) else {
            continue;
        };
        for &key in &mesh_handles.meshes {
            let Ok(mesh) = renderer.meshes.get(key) else {
                continue;
            };
            let offset = if mesh.transform_key == handles.transform {
                None
            } else {
                let Ok(mesh_world) = transforms.get_world(mesh.transform_key) else {
                    continue;
                };
                Some(Transform::from(world.inverse() * *mesh_world))
            };
            meshes.push(NodeMesh {
                key,
                material: mesh.material_key,
                offset,
            });
        }
        // Variants are a mesh node's; a group offers its first mesh's.
        if variants.is_empty() {
            if let Some(list) = loaded.node_material_variants.get(&mesh_node.id) {
                variants = list
                    .iter()
                    .map(|variant| (bridge_hash(&variant.name), variant.key))
                    .collect();
            }
        }
    }

    Some(DrivableNode {
        transform: handles.transform,
        parent: transforms.get_parent(handles.transform).ok(),
        local: transforms.get_local(handles.transform).ok()?.clone(),
        world: Transform::from(world),
        meshes,
        variants,
    })
}

/// The f-stop of the camera called `cam_gameplay`, else of the scene's
/// active camera.
fn find_aperture(scene: &awsm_renderer_scene::Scene) -> Option<f32> {
    fn find<'a>(
        nodes: &'a [EditorNode],
        f: &dyn Fn(&EditorNode) -> bool,
    ) -> Option<&'a EditorNode> {
        nodes
            .iter()
            .find_map(|n| if f(n) { Some(n) } else { find(&n.children, f) })
    }
    let camera = find(&scene.nodes, &|n| n.name == "cam_gameplay").or_else(|| {
        let active = scene.active_camera?;
        find(&scene.nodes, &|n| n.id == active)
    })?;
    match &camera.kind {
        NodeKind::Camera(config) => config.aperture,
        _ => None,
    }
}

fn trs_matrix(trs: &Trs) -> Mat4 {
    Mat4::from_scale_rotation_translation(
        Vec3::from_array(trs.scale),
        Quat::from_array(trs.rotation),
        Vec3::from_array(trs.translation),
    )
}

/// Sets the f32 uniform named `uniform_hash` on `mesh`'s material, if it is a
/// custom material with such a uniform (SET_UNIFORM, SET_SLOT_UNIFORM).
pub fn set_mesh_uniform(renderer: &mut AwsmRenderer, mesh: MeshKey, uniform_hash: u32, value: f32) {
    let Ok(material_key) = renderer.meshes.get(mesh).map(|m| m.material_key) else {
        return;
    };
    let Ok(Material::Custom(dm)) = renderer.materials.get(material_key) else {
        return;
    };
    let Some(index) = renderer
        .dynamic_material_registration(dm.shader_id)
        .and_then(|reg| {
            reg.layout
                .uniforms
                .iter()
                .position(|u| bridge_hash(&u.name) == uniform_hash)
        })
    else {
        return;
    };
    renderer.update_material(material_key, |m| {
        if let Material::Custom(dm) = m {
            if let Some(slot) = dm.values.get_mut(index) {
                *slot = UniformValue::F32(value);
            }
        }
    });
}
