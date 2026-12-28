//! The game's temporal reconstruction stage (`vk_temporal.cpp` is the C++ version).
//!
//! The game runs its own TAA (`temporal_aa_f`) as one full-target draw after the 3D passes: it reads the 3D colour, the
//! previous TAA output, the linear depth and the velocity, and writes the target that the post-processing and the interface
//! are then drawn on. That draw is where a temporal upscaler can work (`upscale`).
//!
//! Programs are recognised when they link, by their GLSL, never by a name of OpenGL's or the order of the draws. A program has
//! a role only when all the names of its interface are there; the TAA, the composite and the copy are replaced only when, in
//! addition, their whole source is one that was measured in this game. The other roles are only looked at: they give the
//! frame's jitter, its camera and what its depth means.
//!
//! `FGO_VK_TEMPORAL_LOG=<every>`: one row for each sampled frame in `<run>/temporal-inputs.tsv`, and the fragment sources of the
//! programs drawn after the TAA in `<run>/temporal-shaders/` (private: they are the game's, never to be committed).
use super::{
    descriptors::Digits,
    device::setting,
    draws::Calls,
    images::Texture,
    programs::{self, ProgramState, ShaderState},
    state::COLORS,
    upscale::Upscale,
};
use std::{
    cell::RefCell,
    collections::HashSet,
    fmt::Write as _,
    fs::{self, File},
    io::{BufWriter, Write as _},
};

/* `Program::temporal_role` */
const NONE: u8 = 0;
pub const TAA: u8 = 1;
const VELOCITY: u8 = 2;
const CAMERA: u8 = 3;
const LINEAR_DEPTH: u8 = 4;
const COMPOSITE: u8 = 5;
pub const COPY: u8 = 6;
const NAMES: [&str; 7] =
    ["none", "temporal_aa_f", "velocity_v", "velocity_camera_f", "sao_resolve_depth_f", "the final composite (tone map, LUT)", "the frame copy"];
/* FNV-1a of the whole fragment source, as the game links it */
const TAA_SOURCES: [u64; 1] = [0x47a5_f46a_31f5_7641];
/// Frame, glare and diffusion, tone map, LUT.
const COMPOSITE_SOURCES: [u64; 2] = [0x11e2_617e_7fed_2b9d, 0x5d2c_80ed_d373_ddc4];
/// The plain copy that stretches the region of the composite to the frame.
const COPY_SOURCES: [u64; 1] = [0xc809_4f4c_3dd0_6320];

fn hash(bytes: &[u8]) -> u64 {
    bytes.iter().fold(0xcbf2_9ce4_8422_2325, |h, &c| (h ^ u64::from(c)).wrapping_mul(0x100_0000_01b3))
}
/// The role of a program with these stages, when its names tell it. `any`: a copy of any revision is one.
fn role(vertex: Option<&str>, fragment: Option<&str>, fragment_hash: u64, any: bool) -> u8 {
    let has = |stage: Option<&str>, names: &[&str]| stage.is_some_and(|s| names.iter().all(|n| s.contains(n)));
    let taa = [
        "g_current_sampler",
        "g_prev_sampler",
        "g_linear_depth_sampler",
        "g_velocity_sampler",
        "g_prev_proj_from_proj_row0",
        "g_history_resolution_scale",
        "g_constants",
    ];
    if has(fragment, &taa) {
        TAA
    } else if has(vertex, &["g_transform_prev", "g_jitter", "a_position1", "a_position0"]) {
        VELOCITY
    } else if has(fragment, &["g_view_from_w_div_proj", "calculate_prev_projection", "g_fconstants"]) {
        CAMERA
    } else if has(fragment, &["result_linear_depth", "g_linear_z_params", "g_depth_sampler"]) {
        LINEAR_DEPTH
    } else if has(fragment, &["g_frame_sampler", "g_glare_sampler", "g_diffusion_sampler", "g_lut_sampler0"]) {
        COMPOSITE
    } else if has(fragment, &["g_color_sampler", "result = texture(g_color_sampler, frg.texcoord);"]) && (any || COPY_SOURCES.contains(&fragment_hash)) {
        COPY
    } else {
        NONE
    }
}

/// A texture as it was when a draw used it.
#[derive(Clone, Copy, Default)]
struct Used {
    name: u32,
    levels: u32,
    width: u32,
    height: u32,
    format: i32,
}
impl std::fmt::Display for Used {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        write!(f, "\t{}:{}:{}x{}:{}", self.name, self.format, self.width, self.height, self.levels)
    }
}
/// What was seen of the current frame. What `over` does not clear stays from the last frame that had it.
#[derive(Default)]
pub struct Seen {
    pub taa_draws: u32,
    velocity_draws: u32,
    pub camera_draws: u32,
    pub depth_draws: u32,
    /// Which draw of the frame the TAA was, and in which pass.
    taa_at: [u32; 2],
    after_taa: u32,
    taa: [f32; 20],
    pub camera: [f32; 24],
    pub depth: [f32; 4],
    jitter: [f32; 4],
    depth_modifier: f32,
    /// 0 nothing, 1 the velocity pass's block, 2 that block cannot be read.
    jitter_from: u32,
    taa_viewport: [i32; 4],
    depth_viewport: [i32; 4],
    velocity_viewport: [i32; 4],
    camera_viewport: [i32; 4],
    camera_area: i64,
    /* the final composite */
    pub composite_draws: u32,
    pub composite_target: u32,
    pub composite_viewport: [i32; 4],
    /// Its draws did not have one target and one region.
    pub composite_mixed: bool,
    pub composites: String,
    taa_inputs: [Used; 4],
    taa_output: Used,
    depth_input: Used,
    depth_output: Used,
    velocity_output: Used,
    /// The draws after the TAA: program, source, target and textures.
    after: String,
    after_listed: u32,
    taa_targets: String,
    taa_blend: bool,
    taa_scissor: bool,
}
impl Seen {
    /// The depth texture that the linear depth was made from.
    pub fn depth_source(&self) -> u32 {
        self.depth_input.name
    }
}
/// The rows that `FGO_VK_TEMPORAL_LOG` asks for.
struct Rows {
    every: u64,
    from: u64,
    count: u64,
    file: Option<BufWriter<File>>,
    shaders: HashSet<u64>,
}
/// What the renderer keeps of the stage, from the first program with a role on.
pub struct Temporal {
    /// `FGO_VK_TEMPORAL_ANY_REVISION=1` (diagnostics): sources that were never measured count as the known ones.
    any_revision: bool,
    pub seen: RefCell<Seen>,
    rows: RefCell<Rows>,
    pub upscale: RefCell<Option<Box<Upscale>>>,
}
impl Temporal {
    fn new() -> Self {
        let number = |name: &str| setting(name).and_then(|v| v.trim().parse::<u64>().ok()).unwrap_or(0);
        let every = Some(number("FGO_VK_TEMPORAL_LOG")).filter(|n| *n <= 100_000).unwrap_or(0);
        let rows = Rows { every, from: number("FGO_VK_TEMPORAL_LOG_FROM"), count: 0, file: None, shaders: HashSet::new() };
        Self {
            any_revision: setting("FGO_VK_TEMPORAL_ANY_REVISION").is_some_and(|v| v.starts_with('1')),
            seen: RefCell::default(),
            rows: RefCell::new(rows),
            upscale: RefCell::default(),
        }
    }
}
const HEADER: &str = "present\ttaa_draws\ttaa_draw_index\ttaa_pass\tdraws_frame\tdraws_after_taa\tvel_draws\tcam_draws\tdepth_draws\ttaa_viewport\tvel_viewport\tdepth_viewport\ttaa_current\ttaa_prev\ttaa_linear_depth\ttaa_velocity\ttaa_output\tdepth_source\tdepth_output\tvel_output\ttaa_targets\ttaa_blend\ttaa_scissor\tjitter_src\tjitter_cur_x\tjitter_cur_y\tjitter_prev_x\tjitter_prev_y\tdepth_modifier\ttaa_constants\tcam_constants\tdepth_constants\tafter_taa_programs\n";
const MOST_ROWS: u64 = 4000;
const MOST_SHADERS: usize = 96;

/// The sources of a program: its vertex and its fragment stage, the last of each.
///
/// # Safety
/// A program that lives, whose sources do not change meanwhile.
unsafe fn stages<'a>(p: *const ProgramState) -> [Option<&'a [u8]>; 2] {
    let mut found = [None; 2];
    // SAFETY: the caller's; a program keeps its shaders.
    for s in unsafe { (*p).attached.list() } {
        let s: &ShaderState = unsafe { &**s };
        match s.kind {
            0x8B31 => found[0] = Some(unsafe { &*std::ptr::from_ref(s.source.list()) }),
            0x8B30 => found[1] = Some(unsafe { &*std::ptr::from_ref(s.source.list()) }),
            _ => {}
        }
    }
    found
}

impl<'a> Calls<'a> {
    /// None until a program with a role was linked.
    pub(super) fn stage(&self) -> Option<&'a Temporal> {
        // SAFETY: the executor's, on its thread; the box is made once, and stays until `close_stage`.
        unsafe { (*self.x.v.watching).temporal.as_deref() }
    }
    fn stage_made(&self) -> &'a Temporal {
        if self.stage().is_none() {
            // SAFETY: as above; nobody has a reference to what is not there.
            unsafe { (*self.x.v.watching).temporal = Some(Box::new(Temporal::new())) }
        }
        self.stage().expect("made above")
    }
    /// A program was linked: its role, if it has one.
    ///
    /// # Safety
    /// A program that lives.
    pub(super) unsafe fn stage_linked(&self, p: *mut ProgramState) {
        // SAFETY: the caller's; here and below only plain values are changed.
        let [vertex, fragment] = unsafe { stages(p) };
        let fragment_hash = fragment.map_or(0, hash);
        let texts = [vertex, fragment].map(|s| s.map(String::from_utf8_lossy));
        let [v, f] = texts.each_ref().map(|s| s.as_deref());
        let role = role(v, f, fragment_hash, self.stage().is_some_and(|t| t.any_revision));
        let role_hash = match role {
            NONE => 0,
            VELOCITY => vertex.map_or(0, hash),
            _ => fragment_hash,
        };
        // SAFETY: the caller's.
        let name = unsafe {
            ((*p).role, (*p).role_hash, (*p).fragment_hash, (*p).known) = (role, role_hash, fragment_hash, false);
            (*p).name
        };
        let log = |severity, text: String| self.x.gpu.log(severity, &text);
        if role == NONE {
            if f.is_some_and(|f| f.contains("g_frame_sampler") && f.contains("g_glare_sampler")) {
                log(1, format!("temporal: program {name} has a composite-like fragment stage {fragment_hash:016x} without every composite name"));
            }
            return;
        }
        let any = self.stage_made().any_revision;
        let measured = match role {
            TAA => Some(any || TAA_SOURCES.contains(&role_hash)),
            COMPOSITE => Some(any || COMPOSITE_SOURCES.contains(&role_hash)),
            _ => None,
        };
        // SAFETY: the caller's.
        unsafe { (*p).known = measured.unwrap_or(true) }
        let (severity, said) = match measured {
            None => (1, ""),
            Some(true) => (1, ", a measured revision"),
            Some(false) => (2, ", an UNKNOWN revision: left to the game"),
        };
        log(severity, format!("temporal: program {name} is {} (source {role_hash:016x}{said})", NAMES[usize::from(role)]));
    }

    pub(super) fn texture_named(&self, name: u32) -> Option<&'a Texture> {
        // SAFETY: the executor's textures, on its thread; one lives until the game deletes it, which no caller waits for.
        unsafe { self.c.objects().address(name).as_ref() }
    }
    fn used(&self, name: u32) -> Used {
        match self.texture_named(name).filter(|t| name != 0 && t.allocated) {
            Some(t) => Used { name, levels: t.levels, width: t.width, height: t.height, format: t.format.as_raw() },
            None => Used { name, ..Used::default() },
        }
    }
    fn target_names(&self) -> Option<([u32; COLORS], u32)> {
        self.p.colors(self.state(|s| s.draw_framebuffer))
    }
    /// The texture that the first colour goes to; 0: none, or the default framebuffer.
    pub(super) fn stage_target(&self) -> u32 {
        if self.state(|s| s.draw_framebuffer) == 0 { 0 } else { self.target_names().map_or(0, |(names, _)| names[0]) }
    }
    /// The 2D texture of a unit.
    pub(super) fn bound_texture(&self, n: usize) -> u32 {
        self.state(|s| s.textures[n][1])
    }
    fn sampled(&self, r: &Rows) -> bool {
        let n = self.presents() + 1;
        r.every != 0 && self.folder().is_some() && n >= r.from && n.is_multiple_of(r.every) && r.count < MOST_ROWS
    }
    /// A draw of a program after the TAA, for the rows.
    ///
    /// # Safety
    /// A program that lives.
    unsafe fn list_after(&self, t: &Temporal, p: *mut ProgramState) {
        let (mut rows, mut seen) = (t.rows.borrow_mut(), t.seen.borrow_mut());
        if !self.sampled(&rows) || seen.after_listed >= 64 {
            return;
        }
        // SAFETY: the caller's.
        let (name, source) = unsafe { ((*p).name, (*p).fragment_hash) };
        let ([x, y, w, h], target) = (self.state(|s| s.viewport), self.stage_target());
        let comma = if seen.after_listed != 0 { "," } else { "" };
        let textures: Vec<String> = (0..6).map(|k| self.bound_texture(k).to_string()).collect();
        _ = write!(seen.after, "{comma}{name}:{source:016x}:{target}@{x},{y},{w},{h}>{}", textures.join("/"));
        seen.after_listed += 1;
        if rows.shaders.len() < MOST_SHADERS && rows.shaders.insert(source) {
            let folder = format!("{}/temporal-shaders", self.folder().unwrap_or_default());
            _ = fs::create_dir(&folder);
            // SAFETY: the caller's.
            if let [_, Some(text)] = unsafe { stages(p) } {
                _ = fs::write(format!("{folder}/8b30_{source:016x}.glsl"), text);
            }
        }
    }
    /// A draw with this program is ready. Nothing is changed but what is kept of the frame.
    ///
    /// # Safety
    /// A program that lives and is linked.
    pub(super) unsafe fn stage_noted(&self, t: &Temporal, p: *mut ProgramState) {
        // SAFETY: the caller's; here and below.
        let (role, name, source) = unsafe { ((*p).role, (*p).name, (*p).fragment_hash) };
        if t.seen.borrow().taa_draws != 0 && role != TAA {
            t.seen.borrow_mut().after_taa += 1;
            // SAFETY: as above.
            unsafe { self.list_after(t, p) }
        }
        let viewport = self.state(|s| s.viewport);
        let mut seen = t.seen.borrow_mut();
        let seen = &mut *seen;
        match role {
            TAA => {
                seen.taa_draws += 1;
                (seen.taa_at, seen.taa_viewport) = ([self.drawing(|d| d.frame_draws) as u32, self.passes_begun()], viewport);
                // SAFETY: as above.
                unsafe { programs::loose_floats(p, "g_constants", &mut seen.taa) };
                seen.taa_inputs = std::array::from_fn(|k| self.used(self.bound_texture(k)));
                seen.taa_output = self.used(self.stage_target());
                seen.taa_targets = match (self.state(|s| s.draw_framebuffer), self.target_names()) {
                    (0, _) => "fb0".into(),
                    (_, None) => "?".into(),
                    (_, Some((names, count))) => names.iter().take(count as usize).map(u32::to_string).collect::<Vec<_>>().join("/"),
                };
                (seen.taa_blend, seen.taa_scissor) = self.state(|s| (s.blend[0].enable, s.scissor_test));
            }
            VELOCITY => {
                seen.velocity_draws += 1;
                if seen.velocity_draws == 1 {
                    (seen.velocity_viewport, seen.velocity_output) = (viewport, self.used(self.stage_target()));
                    seen.jitter_from = 2;
                    if let Some(values) = self.velocity_block() {
                        seen.jitter.copy_from_slice(&values[..4]);
                        (seen.depth_modifier, seen.jitter_from) = (values[4], 1);
                    }
                }
            }
            CAMERA => {
                /* the main camera is that of the frame's largest view: the panes of a cut-in are narrower */
                let area = i64::from(viewport[2]) * i64::from(viewport[3]);
                seen.camera_draws += 1;
                if seen.camera_draws == 1 || area >= seen.camera_area {
                    // SAFETY: as above.
                    unsafe { programs::loose_floats(p, "g_fconstants", &mut seen.camera) };
                    (seen.camera_area, seen.camera_viewport) = (area, viewport);
                }
            }
            COMPOSITE => {
                let target = self.stage_target();
                if seen.composite_draws != 0 && (target, viewport) != (seen.composite_target, seen.composite_viewport) {
                    seen.composite_mixed = true;
                }
                if seen.composites.len() < 200 {
                    _ = write!(seen.composites, " {name}:{source:016x}>{target}@{}x{}", viewport[2], viewport[3]);
                }
                seen.composite_draws += 1;
                (seen.composite_target, seen.composite_viewport) = (target, viewport);
            }
            LINEAR_DEPTH => {
                seen.depth_draws += 1;
                if seen.depth_draws == 1 {
                    // SAFETY: as above.
                    unsafe { programs::loose_floats(p, "g_constants", &mut seen.depth) };
                    (seen.depth_input, seen.depth_output) = (self.used(self.bound_texture(0)), self.used(self.stage_target()));
                    seen.depth_viewport = viewport;
                }
            }
            _ => {}
        }
    }
    /// `g_jitter`, and the number after it: in the velocity pass's first block, after two transforms of four rows each.
    fn velocity_block(&self) -> Option<[f32; 5]> {
        let (by_address, range, block) = self.state(|s| (s.uniforms_by_address, s.uniform_addresses[0], s.uniform_blocks[0]));
        let found = if by_address { self.by_address(range.address, range.length) } else { self.by_name(block.buffer, block.offset) }?;
        // SAFETY: a live buffer of the device, on its thread.
        let at = unsafe { (*found.of).seen_by_cpu(found.offset) }.filter(|_| found.size >= 160)?;
        // SAFETY: memory the CPU sees, as much as was asked for above.
        Some(unsafe { at.add(128).cast::<[f32; 5]>().read_unaligned() })
    }

    /// The frame is on its way: its row, and what is kept of it starts again.
    pub(super) fn stage_over(&self) {
        let Some(t) = self.stage() else { return };
        self.upscale_over(t);
        let mut seen = t.seen.borrow_mut();
        let seen = &mut *seen;
        let mut rows = t.rows.borrow_mut();
        if self.sampled(&rows) && (seen.taa_draws | seen.velocity_draws | seen.depth_draws) != 0 {
            self.write_row(&mut rows, seen);
        }
        (seen.taa_draws, seen.velocity_draws, seen.camera_draws, seen.depth_draws) = (0, 0, 0, 0);
        (seen.after_taa, seen.after_listed, seen.camera_area, seen.jitter_from) = (0, 0, 0, 0);
        (seen.composite_draws, seen.composite_target, seen.composite_mixed) = (0, 0, false);
        seen.composites.clear();
        seen.after.clear();
    }
    fn write_row(&self, rows: &mut Rows, s: &Seen) {
        if rows.file.is_none() {
            let path = format!("{}/temporal-inputs.tsv", self.folder().unwrap_or_default());
            rows.file = File::create(path).ok().map(BufWriter::new);
            if let Some(f) = &mut rows.file {
                _ = f.write_all(HEADER.as_bytes());
            }
        }
        let Some(f) = &mut rows.file else { return };
        let list = |v: &[i32]| v.iter().map(i32::to_string).collect::<Vec<_>>().join(",");
        let floats = |v: &[f32], by: &str| v.iter().map(|&x| Digits(x.into(), 9).to_string()).collect::<Vec<_>>().join(by);
        let mut row = format!("{}\t{}\t{}\t{}\t{}", self.presents() + 1, s.taa_draws, s.taa_at[0], s.taa_at[1], self.drawing(|d| d.frame_draws));
        _ = write!(row, "\t{}\t{}\t{}\t{}", s.after_taa, s.velocity_draws, s.camera_draws, s.depth_draws);
        _ = write!(row, "\t{}\t{}\t{}", list(&s.taa_viewport), list(&s.velocity_viewport), list(&s.depth_viewport));
        for used in s.taa_inputs.iter().chain([&s.taa_output, &s.depth_input, &s.depth_output, &s.velocity_output]) {
            _ = write!(row, "{used}");
        }
        _ = write!(row, "\t{}\t{}\t{}\t{}", s.taa_targets, u32::from(s.taa_blend), u32::from(s.taa_scissor), s.jitter_from);
        _ = write!(row, "\t{}\t{}", floats(&s.jitter, "\t"), floats(&[s.depth_modifier], ""));
        _ = write!(row, "\t{}\t{}\t{}", floats(&s.taa, ","), floats(&s.camera, ","), floats(&s.depth, ","));
        _ = writeln!(row, "\t{}", if s.after.is_empty() { "-" } else { &s.after });
        _ = f.write_all(row.as_bytes());
        rows.count += 1;
        if rows.count.is_multiple_of(16) {
            _ = f.flush();
        }
    }
    /// The GPU is done with everything.
    pub(super) fn close_stage(&self) {
        // SAFETY: the executor's, on its thread; nobody has a reference to it now.
        if let Some(t) = unsafe { (*self.x.v.watching).temporal.take() }
            && let Some(upscale) = t.upscale.take()
        {
            upscale.close(&self.x);
        }
    }
}
