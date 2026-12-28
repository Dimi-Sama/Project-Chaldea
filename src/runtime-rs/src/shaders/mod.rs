//! The game's shaders for the Vulkan renderer: OpenGL GLSL written for NVIDIA's compiler, to SPIR-V with standard parts only.
//! What becomes what: `src/render/vulkan/vk_glsl.h`.
//!
//! `source` (with `pointers` and `interface`) rewrites the text, `glslang` compiles it, `cache` keeps the result, `int64`
//! and `copies` rewrite the module for devices that need it and `reflect` says what it declares. Nothing is simplified: what
//! the translator does not understand is a stage that does not compile, with the reason in its log.
pub(crate) mod cache;
mod copies;
pub mod ffi;
pub(crate) mod glslang;
mod inputs;
mod int64;
pub(crate) mod interface;
mod pointers;
pub(crate) mod reflect;
mod source;
mod spirv;
mod tokens;

use reflect::Reflection;
use source::Translation;
use std::{collections::BTreeMap, env};

pub(crate) use cache::stats as cache_stats;
pub(crate) use spirv::CAP_FLOAT32_ATOMIC_ADD as FLOAT32_ATOMIC_ADD;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Stage {
    Vertex,
    TessellationControl,
    TessellationEvaluation,
    Geometry,
    Fragment,
    Compute,
}
/// How to translate, from the device's features and the settings.
#[derive(Clone, Copy, Debug, Default)]
pub struct Rules {
    /// The device has no float atomic add on buffers.
    pub emulate_float_atomics: bool,
    /// The device has no 64-bit integers.
    pub lower_int64: bool,
    /// Texture handles that only come from uniforms are not marked as different within a draw.
    pub uniform_handles: bool,
    /// Every module goes through the SPIR-V validator, whose findings fail it; no cache.
    pub validate: bool,
    /// The stage-interface rewrites that may be used (`interface`).
    pub interface: u32,
}
/// A stage, translated and compiled or not.
#[derive(Clone, Debug, Default)]
pub struct Module {
    pub ok: bool,
    pub log: String,
    pub translation: Translation,
    pub words: Vec<u32>,
    pub reflection: Reflection,
    /// The module had 64-bit integers and no longer has.
    pub int64_lowered: bool,
    /// (struct id, member) that were 64-bit integers, to whether they were signed.
    pub int64_members: BTreeMap<(u32, u32), bool>,
}

/// A setting that is there and not empty.
pub(crate) fn option(name: &str) -> Option<String> {
    env::var_os(name).map(|v| v.to_string_lossy().into_owned()).filter(|v| !v.is_empty())
}
/// `NAME=1`, or whatever starts with 1.
fn on(name: &str) -> Option<bool> {
    option(name).map(|v| v.starts_with('1'))
}

pub fn compile(stage: Stage, source: &str, rules: &Rules) -> Module {
    let mut m = Module::default();
    m.ok = m.compile(stage, &without_effects(stage, source), rules).map_err(|e| m.log += &e).is_ok();
    m
}
impl Module {
    /// What it declares that it needs.
    pub fn capabilities(&self) -> Vec<u32> {
        let list = spirv::instructions(&self.words).into_iter().flatten().map_while(Result::ok);
        /* they come before the functions */
        list.take_while(|(_, op, _)| *op != spirv::op::FUNCTION).filter(|(_, op, _)| *op == spirv::op::CAPABILITY).map(|(_, _, a)| a[0]).collect()
    }
    pub fn free_of_int64(&self) -> bool {
        int64::free_of_int64(&self.words)
    }
    /// The words of the vertex stage with the inputs at these locations fetched as whole numbers, and converted by it.
    pub fn with_whole_inputs(&self, unsigned: u32, signed: u32) -> Result<Vec<u32>, String> {
        inputs::to_integers(&self.words, unsigned, signed).map_err(|e| format!("vertex input conversion: {e}\n"))
    }
    fn compile(&mut self, stage: Stage, source: &str, rules: &Rules) -> Result<(), String> {
        let entry = if rules.validate { None } else { cache::Entry::new(stage, source, rules) };
        if let Some(found) = entry.as_ref().and_then(cache::Entry::load) {
            (self.translation, self.words) = found;
            return self.finish(stage, rules);
        }
        let Some(translation) = source::translate(stage, source, rules, &mut self.log) else { return Err(String::new()) };
        self.translation = translation;
        let mut compiled = glslang::Compiled::new(stage, &self.translation.text, rules.validate)?;
        self.log += &compiled.log;
        if rules.validate && (compiled.log.contains("error") || compiled.log.contains("Error")) {
            return Err("SPIR-V validation failed\n".into());
        }
        self.words = std::mem::take(&mut compiled.words);
        if self.words.is_empty() {
            return Err("SPIR-V generation produced nothing\n".into());
        }
        if rules.validate && rules.lower_int64 {
            /* what a device without 64-bit integers is given is checked too */
            let mut lowered = self.words.clone();
            lower_for_device(&mut lowered)?;
            let found = compiled.validate(&lowered);
            if !found.is_empty() {
                self.log += &format!("lowered module: {found}");
            }
            if found.contains("rror") {
                return Err("SPIR-V validation of the 64-bit integer lowering failed\n".into());
            }
        }
        if let Some(entry) = entry {
            entry.store(&self.translation, &self.words);
        }
        self.finish(stage, rules)
    }

    /// What is done on a module just compiled and on one from the cache.
    fn finish(&mut self, stage: Stage, rules: &Rules) -> Result<(), String> {
        if rules.lower_int64 {
            let lowered = lower_for_device(&mut self.words)?;
            for (op, count) in &lowered.opcodes {
                self.log += &format!("int64-op {op} x{count}\n");
            }
            (self.int64_lowered, self.int64_members) = (lowered.changed, lowered.members);
        }
        if rules.emulate_float_atomics {
            /* the adds through pointers became loops; one the translator did not see must not reach the driver */
            for i in spirv::instructions(&self.words).map_err(line)? {
                let (_, op, a) = i.map_err(line)?;
                if op == spirv::op::CAPABILITY && a[0] == spirv::CAP_FLOAT32_ATOMIC_ADD {
                    return Err("float32 atomic add is not lowered for buffer CAS emulation\n".into());
                }
                if op == spirv::op::FUNCTION {
                    break;
                }
            }
        }
        self.reflection = reflect::reflect(stage, &mut self.words, &self.int64_members).map_err(|e| format!("reflection: {e}\n"))?;
        for u in &mut self.reflection.uniforms {
            /* the source's name, before it was changed for being a keyword */
            let original = |name: &str| name.strip_prefix("fgo_kw_").unwrap_or(name).to_string();
            u.name = original(&u.name);
            u.explicit_location = self.translation.locations.iter().rfind(|(name, _)| original(name) == u.name).map(|l| l.1);
        }
        Ok(())
    }
}
fn line(text: String) -> String {
    text + "\n"
}

/// 64-bit integers as pairs of words, and what the older drivers of the devices without them need as well.
fn lower_for_device(words: &mut Vec<u32>) -> Result<int64::Lowered, String> {
    let lowered = lower_int64(words)?;
    if !int64::free_of_int64(words) {
        return Err("64-bit integer lowering left a 64-bit integer type or capability\n".into());
    }
    if on("FGO_GLSL_SPLIT_COMPOSITE_STORES") == Some(true) {
        split_buffer_stores(words)?;
    }
    /* the Adreno 740's driver refuses or mistakes OpCopyLogical */
    if on("FGO_GLSL_EXPAND_COPY_LOGICAL") != Some(false) {
        expand_logical(words)?;
    }
    Ok(lowered)
}
fn lower_int64(words: &mut Vec<u32>) -> Result<int64::Lowered, String> {
    int64::lower(words, on("FGO_GLSL_SPLIT_INT64_STORES") == Some(true)).map_err(|e| format!("64-bit integer lowering: {e}\n"))
}
fn split_buffer_stores(words: &mut Vec<u32>) -> Result<u32, String> {
    copies::split_buffer_stores(words).map_err(|e| format!("composite store split: {e}\n"))
}
fn expand_logical(words: &mut Vec<u32>) -> Result<u32, String> {
    copies::expand_logical(words).map_err(|e| format!("logical copy expansion: {e}\n"))
}

/// The settings that switch an effect off: the shader of its last pass, known by what it reads, copies its input instead.
fn without_effects(stage: Stage, source: &str) -> std::borrow::Cow<'_, str> {
    const EFFECTS: [(&str, [&str; 2], &str); 3] = [
        (
            "FGO_MOTION_BLUR",
            ["g_velocity_neighbor_max_sampler", "g_per_pixel_velocity_sampler"],
            "\nresult = textureLod(g_color_sampler, frg.texcoord, 0.0); return;\n",
        ),
        (
            "FGO_DEPTH_OF_FIELD",
            ["g_full_res_color_sampler", "g_filtered_rgb_sampler"],
            "\nresult = textureLod(g_full_res_color_sampler, frg.texcoord.zw, 0.0); result.a = 1.0; return;\n",
        ),
        ("FGO_BLOOM", ["g_map_sampler[5]", "g_resolution_scale"], "\nresult = textureLod(g_map_sampler[4], frg.texcoord * g_resolution_scale, 0.0); return;\n"),
    ];
    let off = |(name, reads, _): &&(&str, [&str; 2], &str)| reads.iter().all(|r| source.contains(r)) && option(name).as_deref() == Some("0");
    let effect = EFFECTS.iter().find(off).filter(|_| stage == Stage::Fragment);
    let body = || {
        let main = source.find("void main()").or_else(|| source.find("void main ()"))?;
        Some(main + source[main..].find('{')? + 1)
    };
    match effect.zip(body()) {
        Some(((_, _, copy), at)) => [&source[..at], copy, &source[at..]].concat().into(),
        None => source.into(),
    }
}

/// OpenGL joins two stages by name and Vulkan by location: the location of each input that has one. One without an output
/// of its name gets a location above all of them, which reads as nothing written there.
pub fn joined<'a>(outputs: &[(&str, Option<u32>)], inputs: impl IntoIterator<Item = &'a str>) -> Vec<u32> {
    let mut free = outputs.iter().filter_map(|o| o.1).max().map_or(0, |top| top + 1) + 8;
    let location = |name: &str| {
        outputs.iter().find(|o| o.0 == name).and_then(|o| o.1).unwrap_or_else(|| {
            free += 1;
            free - 1
        })
    };
    inputs.into_iter().map(location).collect()
}
