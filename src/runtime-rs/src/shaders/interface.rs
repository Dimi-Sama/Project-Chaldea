//! Optional rewrites of what the vertex stage passes to the fragment stage (FGO_SHADER_OPT, off by default). What each one
//! does and what it was measured to give: `src/render/vulkan/vk_glsl_opt.inc`.
//!
//! Each one recognises an exact pattern of the game's lit shaders in the preprocessed source and leaves the stage alone when
//! any part of it is missing or used in another way.
use super::{Stage, tokens::*};
use std::collections::BTreeSet;

pub const TANGENT_FRAME: u32 = 1;
pub const SHADOW_POSITION: u32 = 2;
pub const ATTRIBUTE_SELECT: u32 = 4;
/// Diagnostic: the original values stay and the fragment stage shows how far the rewritten ones are from them.
pub const VERIFY: u32 = 16;
pub const TEXCOORD: u32 = 32;
/// Those that the vertex and the fragment stage must both have taken.
pub const BETWEEN_STAGES: u32 = TANGENT_FRAME | SHADOW_POSITION | VERIFY | TEXCOORD;

pub fn parse(list: &str) -> u32 {
    list.split(',').fold(0, |mask, name| {
        mask | match name {
            "tangent-frame" => TANGENT_FRAME,
            "shadow-from-position" => SHADOW_POSITION,
            "attr-select" => ATTRIBUTE_SELECT,
            "texcoord-in-fragment" => TEXCOORD,
            "verify" => VERIFY,
            "all" => TANGENT_FRAME | SHADOW_POSITION,
            _ => 0,
        }
    })
}

/// A pattern is words with spaces between them; `$` is any one token and `@` the name of the block's instance.
fn matches(t: &[Token], at: usize, pattern: &[&str]) -> bool {
    t.get(at..at + pattern.len()).is_some_and(|t| t.iter().zip(pattern).all(|(t, p)| *p == "$" || t.is(p)))
}
struct Pattern {
    text: String,
}
impl Pattern {
    fn new(text: &str, instance: &str) -> Self {
        Self { text: text.replace('@', instance) }
    }
    fn len(&self) -> usize {
        self.text.split_whitespace().count()
    }
    fn all(&self, t: &[Token]) -> Vec<usize> {
        let words: Vec<&str> = self.text.split_whitespace().collect();
        (0..t.len()).filter(|at| matches(t, *at, &words)).collect()
    }
    /// Where it is, when that is one place.
    fn only(&self, t: &[Token]) -> Option<usize> {
        match self.all(t)[..] {
            [at] => Some(at),
            _ => None,
        }
    }
    fn missing(&self, t: &[Token]) -> bool {
        self.all(t).is_empty()
    }
}

/// `in|out Name { ... } instance ;` at file scope.
struct Block<'t> {
    open: usize,
    close: usize,
    instance: &'t str,
}
/// A member's declaration, `type name [n] ;`: its tokens, type and array size ("" when it is none).
struct Member<'t> {
    begin: usize,
    end: usize,
    kind: &'t str,
    array: String,
}
impl<'t> Block<'t> {
    fn find(t: &'t [Token], direction: &str, members: &[&str]) -> Option<Self> {
        let mut depth = 0;
        for at in 0..t.len() {
            if t[at].is("{") {
                if depth == 0 && at >= 2 && t[at - 1].name() && t[at - 2].is(direction) {
                    let close = closing(t, at + 1, "{", "}");
                    let has = |m: &&str| (at + 1..close).any(|k| t[k].name() && t[k].is(m) && t[k + 1].any(&[";", "["]));
                    if close + 2 < t.len() && t[close + 1].name() && t[close + 2].is(";") && members.iter().all(has) {
                        return Some(Self { open: at, close, instance: &t[close + 1].text });
                    }
                }
                depth += 1;
            } else if t[at].is("}") {
                depth -= 1;
            }
        }
        None
    }
    fn member(&self, t: &'t [Token], name: &str) -> Option<Member<'t>> {
        let at = (self.open + 2..self.close).find(|k| t[*k].name() && t[*k].is(name) && t[*k - 1].name())?;
        let (mut end, mut array) = (at + 1, String::new());
        if t[end].is("[") {
            let close = (end..self.close).find(|k| t[*k].is("]"))?;
            array = t[end + 1..close].iter().map(|t| &*t.text).collect();
            end = close + 1;
        }
        /* a qualified one is not the expected form */
        let qualified = at - 1 > self.open + 1 && t[at - 2].any(&["flat", "smooth", "noperspective", "highp", "mediump"]);
        (t[end].is(";") && !qualified).then(|| Member { begin: at - 1, end: end + 1, kind: &t[at - 1].text, array })
    }
    /// Where `instance.member` is outside of the block's declaration.
    fn uses(&self, t: &[Token], member: &str) -> Vec<usize> {
        (0..t.len().saturating_sub(2))
            .filter(|at| !(self.open..=self.close + 2).contains(at))
            .filter(|at| matches(t, *at, &[self.instance, ".", member]) && !(*at > 0 && t[*at - 1].is(".")))
            .collect()
    }
}
/// Whether `type name [` comes before token `before`.
fn declared(t: &[Token], kind: &str, name: &str, before: usize) -> bool {
    (1..t.len().saturating_sub(1).min(before)).any(|k| t[k].is(name) && t[k - 1].is(kind) && t[k + 1].is("["))
}

/// Tokens `begin..end` replaced by a text; an empty range is an insertion.
struct Edit {
    begin: usize,
    end: usize,
    text: String,
}
#[derive(Default)]
struct Edits(Vec<Edit>);
impl Edits {
    fn replace(&mut self, begin: usize, end: usize, text: impl Into<String>) {
        self.0.push(Edit { begin, end, text: text.into() });
    }
    fn insert(&mut self, at: usize, text: impl Into<String>) {
        self.replace(at, at, text);
    }
    fn apply(mut self, t: &[Token]) -> Result<String, String> {
        self.0.sort_by_key(|e| (e.begin, e.end));
        if self.0.windows(2).any(|w| w[1].begin < w[0].end) {
            return Err("overlapping interface edits".into());
        }
        let mut out = String::new();
        let mut at = 0;
        for edit in self.0 {
            t[at..edit.begin].iter().for_each(|t| t.write(&mut out));
            if edit.end > edit.begin {
                out.push_str(&t[edit.begin].space);
            }
            out.push_str(&edit.text);
            at = edit.end;
        }
        t[at..].iter().for_each(|t| t.write(&mut out));
        Ok(out)
    }
}

#[derive(Default)]
pub struct Rewritten {
    /// `None`: as it was.
    pub source: Option<String>,
    pub applied: u32,
    pub log: String,
}
pub fn rewrite(stage: Stage, source: &str, allowed: u32) -> Rewritten {
    let vertex = stage == Stage::Vertex;
    let mut out = Rewritten::default();
    if allowed == 0 || !(vertex || stage == Stage::Fragment) {
        return out;
    }
    let t = tokenize(source);
    let direction = if vertex { "out" } else { "in" };
    let verify = allowed & VERIFY != 0;
    let mut edits = Edits::default();
    let mut blocks: [Option<Block>; 3] = [None, None, None];
    type Rewrite = fn(&[Token], &Block, bool, bool) -> Option<Edits>;
    let rewrites: [(u32, &str, &[&str], Rewrite); 3] = [
        (TANGENT_FRAME, "tangent-frame", &["tangents", "binormals"], tangent_frame),
        (SHADOW_POSITION, "shadow-from-position", &["shadow_texcoords", "view_distance", "position"], shadow_position),
        (TEXCOORD, "texcoord-in-fragment", &TEXCOORDS, texcoord),
    ];
    for ((bit, name, members, rewrite), kept) in rewrites.into_iter().zip(&mut blocks) {
        let Some(block) = (allowed & bit != 0).then(|| Block::find(&t, direction, members)).flatten() else { continue };
        if let Some(mut more) = rewrite(&t, &block, vertex, verify) {
            edits.0.append(&mut more.0);
            out.applied |= bit;
        } else {
            out.log += &format!("shader-opt: {name} pattern not complete\n");
        }
        *kept = Some(block);
    }
    if verify && out.applied != 0 {
        if !vertex {
            match show_differences(&t, &blocks, out.applied) {
                Some((at, text)) => edits.insert(at, text),
                None => {
                    out.log += "shader-opt: verify needs main and colour output 0\n";
                    out.applied = 0;
                }
            }
        }
        if out.applied != 0 {
            out.applied |= VERIFY;
        }
    }
    if allowed & ATTRIBUTE_SELECT != 0 && vertex && attribute_select(&t, &mut edits) {
        out.applied |= ATTRIBUTE_SELECT;
    }
    if out.applied != 0 {
        match edits.apply(&t) {
            Ok(text) => out.source = Some(text),
            Err(e) => {
                out.applied = 0;
                out.log += &format!("shader-opt: {e}\n");
            }
        }
    }
    out
}

/// The tangent and binormal once, instead of the four pairs `g_tangent_transforms` makes of them.
fn tangent_frame(t: &[Token], block: &Block, vertex: bool, verify: bool) -> Option<Edits> {
    const LOOP: &str = "for ( int i = 0 ; i < 4 ; ++ i ) { vec4 t = g_tangent_transforms [ i ] ; tangents [ i ] = t . x * tangent + t . y * binormal ; \
        binormals [ i ] = t . z * tangent + t . w * binormal ; }";
    let (tangents, binormals) = (block.member(t, "tangents")?, block.member(t, "binormals")?);
    let expected = [&tangents, &binormals].iter().all(|m| m.kind == "vec3" && matches!(&*m.array, "4" | "(4)"));
    if !expected || tangents.array != binormals.array || binormals.begin != tangents.end {
        return None;
    }
    let r = block.instance;
    let mut e = Edits::default();
    let members = |e: &mut Edits| {
        if verify {
            e.insert(binormals.end, " vec3 fgo_tangent; vec3 fgo_binormal;");
        } else {
            e.replace(tangents.begin, tangents.end, "vec3 fgo_tangent;");
            e.replace(binormals.begin, binormals.end, "vec3 fgo_binormal;");
        }
    };
    let (tangent_uses, binormal_uses) = (block.uses(t, "tangents"), block.uses(t, "binormals"));
    if vertex {
        let maps = Pattern::new(LOOP, r);
        let after = maps.only(t)? + maps.len();
        let mut statements = Vec::new();
        for k in 0..4 {
            for name in ["tangents", "binormals"] {
                let statement = Pattern::new(&format!("@ . {name} [ {k} ] = {name} [ {k} ] ;"), r);
                statements.push((statement.only(t)?, statement.len()));
            }
        }
        if tangent_uses.len() != 4 || binormal_uses.len() != 4 {
            return None;
        }
        members(&mut e);
        if !verify {
            statements.iter().for_each(|(at, length)| e.replace(*at, at + length, ""));
        }
        e.insert(after, format!(" {r}.fgo_tangent = tangent; {r}.fgo_binormal = binormal;"));
        return Some(e);
    }
    let both = || tangent_uses.iter().chain(&binormal_uses);
    let first = both().min().copied().unwrap_or(usize::MAX);
    let element = |at: &usize| at + 6 < t.len() && t[at + 3].is("[") && matches!(t[at + 4].kind, Kind::Name | Kind::Number) && t[at + 5].is("]");
    if !declared(t, "vec4", "g_tangent_transforms", first) || !both().all(element) {
        return None;
    }
    members(&mut e);
    if verify {
        return Some(e);
    }
    /* sum += F.tangents[X] * A.c ; sum += F.binormals[X] * A.d ;  ->  T * (t.x a + t.z b) + B * (t.y a + t.w b) */
    let mut done = BTreeSet::new();
    let sum = Pattern::new("$ += @ . tangents [ $ ] * $ . $ ; $ += @ . binormals [ $ ] * $ . $ ;", r);
    for at in sum.all(t) {
        let text = |k: usize| &*t[at + k].text;
        if text(0) != text(13) || text(6) != text(19) || text(9) != text(22) || !t[at].name() || !t[at + 9].name() {
            continue;
        }
        let (to, map, a, c, d) = (text(0), format!("g_tangent_transforms[{}]", text(6)), text(9), text(11), text(24));
        e.replace(
            at,
            at + sum.len(),
            format!("{to} += {r}.fgo_tangent * ({map}.x * {a}.{c} + {map}.z * {a}.{d}); {to} += {r}.fgo_binormal * ({map}.y * {a}.{c} + {map}.w * {a}.{d});"),
        );
        done.extend([at + 2, at + 15]);
    }
    for (uses, x, y) in [(&tangent_uses, "x", "y"), (&binormal_uses, "z", "w")] {
        for at in uses.iter().filter(|at| !done.contains(at)) {
            let map = format!("g_tangent_transforms[{}]", t[at + 4].text);
            e.replace(*at, at + 6, format!("({map}.{x} * {r}.fgo_tangent + {map}.{y} * {r}.fgo_binormal)"));
        }
    }
    Some(e)
}

/// The shadow coordinates and the view distance made from the world position, where they are read.
fn shadow_position(t: &[Token], block: &Block, vertex: bool, verify: bool) -> Option<Edits> {
    let (shadows, distance, position) = (block.member(t, "shadow_texcoords")?, block.member(t, "view_distance")?, block.member(t, "position")?);
    let types = shadows.kind == "vec4" && distance.kind == "float" && position.kind == "vec4";
    if !types || shadows.array.is_empty() || !distance.array.is_empty() || !position.array.is_empty() {
        return None;
    }
    let r = block.instance;
    let mut e = Edits::default();
    e.replace(shadows.begin, shadows.end, "");
    e.replace(distance.begin, distance.end, "");
    let (shadow_uses, distance_uses) = (block.uses(t, "shadow_texcoords"), block.uses(t, "view_distance"));
    if vertex {
        let pattern = |text: &str| Pattern::new(text, r);
        pattern("@ . position . xyz = w ; vec4 p = vec4 ( w , 1.f ) ;").only(t)?;
        /* a number, or a macro that was (3) */
        let size: String = tokenize(&shadows.array).iter().map(|t| format!("{} ", t.text)).collect();
        let mut maps = format!("for ( int i = 0 ; i < {size}; ++ i ) {{ ");
        for (k, axis) in ["x", "y", "z"].iter().enumerate() {
            maps += &format!("@ . shadow_texcoords [ i ] . {axis} = dot ( g_shadow_fetches [ i * 3 + {k} ] , p ) ; ");
        }
        let maps = pattern(&(maps + "@ . shadow_texcoords [ i ] . w = 1.f ; }"));
        let passed = pattern("@ . view_distance = gl_Position . w ;");
        let (maps_at, passed_at) = (maps.only(t)?, passed.only(t)?);
        /* the position is projection_view * world, written in one of these two ways and in no other */
        let ways = ["gl_Position . w = dot ( g_transforms [ 6 + 3 ] , a_position ) ;", "gl_Position . w = dot ( g_projection_view [ 3 ] , p ) ;"];
        let written: Vec<usize> = ways.iter().flat_map(|w| pattern(w).all(t)).collect();
        let once = written.len() == 1 && written[0] < passed_at && pattern("gl_Position . w =").only(t).is_some();
        if !once || !pattern("gl_Position =").missing(t) || shadow_uses.len() != 4 || distance_uses.len() != 1 {
            return None;
        }
        e.replace(maps_at, maps_at + maps.len(), "");
        e.replace(passed_at, passed_at + passed.len(), "");
    } else {
        let first = shadow_uses.iter().chain(&distance_uses).min().copied().unwrap_or(usize::MAX);
        let constant = |at: &usize| at + 6 < t.len() && t[at + 3].is("[") && t[at + 4].kind == Kind::Number && t[at + 5].is("]");
        let changed = |at: &usize| t.get(at + 3).is_some_and(|t| t.any(&["=", "."]));
        let known = declared(t, "vec4", "g_shadow_fetches", first) && declared(t, "vec4", "g_projection_view", first);
        if !known || !shadow_uses.iter().all(constant) || distance_uses.iter().any(changed) {
            return None;
        }
        let world = format!("vec4({r}.position.xyz, 1.f)");
        for at in shadow_uses {
            let row = |k: u32| format!("dot(g_shadow_fetches[({}) * 3 + {k}], {world})", t[at + 4].text);
            e.replace(at, at + 6, format!("vec4({}, {}, {}, 1.f)", row(0), row(1), row(2)));
        }
        for at in distance_uses {
            e.replace(at, at + 3, format!("dot(g_projection_view[3], {world})"));
        }
    }
    Some(if verify { Edits::default() } else { e })
}

const TEXCOORDS: [&str; 5] = ["opacity_texcoord", "texcoords0", "texcoords1", "texcoords2", "texcoords3"];
/// The four texture coordinate sets as they are, instead of the ten maps `g_texcoord_transforms` makes of them.
fn texcoord(t: &[Token], block: &Block, vertex: bool, verify: bool) -> Option<Edits> {
    let mut members = Vec::new();
    for name in TEXCOORDS {
        let m = block.member(t, name)?;
        let follows = members.last().is_none_or(|before: &Member| before.end == m.begin);
        if m.kind != "vec4" || !m.array.is_empty() || !follows {
            return None;
        }
        members.push(m);
    }
    let (begin, end) = (members[0].begin, members[4].end);
    let r = block.instance;
    let uses = TEXCOORDS.map(|name| block.uses(t, name));
    let mut e = Edits::default();
    if verify {
        e.insert(end, " vec4 fgo_uv01; vec4 fgo_uv23;");
    } else {
        e.replace(begin, end, "vec4 fgo_uv01; vec4 fgo_uv23;");
    }
    if vertex {
        let section = Pattern::new(&texcoord_section(), r);
        let after = section.only(t)? + section.len();
        let sets = Pattern::new("in vec2 a_texcoords [ 4 ]", r);
        if sets.missing(t) || uses.iter().any(|u| u.len() != 1) {
            return None;
        }
        if !verify {
            uses.iter().for_each(|u| e.replace(u[0], u[0] + 6, "")); /* "R . member = member ;" */
        }
        e.insert(after, format!(" {r}.fgo_uv01 = vec4(a_texcoords[0], a_texcoords[1]); {r}.fgo_uv23 = vec4(a_texcoords[2], a_texcoords[3]);"));
        return Some(e);
    }
    /* seen by the functions put after the block */
    let known = declared(t, "vec4", "g_texcoord_transforms", block.open) && declared(t, "ivec4", "g_texcoord_indices", block.open);
    if !known || uses.iter().flatten().any(|at| t.get(at + 3).is_some_and(|t| t.is("="))) {
        return None;
    }
    if !verify {
        for (uses, name) in uses.iter().zip(["opacity", "0", "1", "2", "3"]) {
            let call = if name == "opacity" { "fgo_tc_opacity()".to_string() } else { format!("fgo_tc{name}()") };
            uses.iter().for_each(|at| e.replace(*at, at + 3, &*call));
        }
    }
    e.insert(
        block.close + 3,
        "\nvec2 fgo_uv(int i) { return i == 1 ? @.fgo_uv01.zw : i == 2 ? @.fgo_uv23.xy : i == 3 ? @.fgo_uv23.zw : @.fgo_uv01.xy; }
float fgo_tcx(int k, vec2 st) { return dot(vec3(g_texcoord_transforms[k].xyz), vec3(st, float(1.f))); }
vec4 fgo_tc_opacity() { vec2 a = fgo_uv(g_texcoord_indices[1].x), b = fgo_uv(g_texcoord_indices[1].y); return vec4(fgo_tcx(14, a), fgo_tcx(15, a), fgo_tcx(16, b), fgo_tcx(17, b)); }
vec4 fgo_tc0() { vec2 a = @.fgo_uv01.xy; return vec4(fgo_tcx(0, a), fgo_tcx(1, a), fgo_tcx(2, a), fgo_tcx(3, a)); }
vec4 fgo_tc1() { vec2 a = @.fgo_uv01.xy; return vec4(fgo_tcx(4, a), fgo_tcx(5, a), fgo_tcx(6, a), fgo_tcx(7, a)); }
vec4 fgo_tc2() { vec2 a = fgo_uv(g_texcoord_indices[0].y), b = fgo_uv(g_texcoord_indices[0].z); return vec4(fgo_tcx(8, a), fgo_tcx(9, a), fgo_tcx(10, b), fgo_tcx(11, b)); }
vec4 fgo_tc3() { vec2 a = fgo_uv(g_texcoord_indices[0].w), b = fgo_uv(g_texcoord_indices[1].z); return vec4(fgo_tcx(12, a), fgo_tcx(13, a), fgo_tcx(18, b), fgo_tcx(19, b)); }
"
        .replace('@', r),
    );
    Some(e)
}
/// The guest's texture coordinate section: ten maps `g_texcoord_transforms[k] . (a_texcoords[i], 1)`.
fn texcoord_section() -> String {
    let map = |k: u32| format!("dot ( vec3 ( g_texcoord_transforms [ {k} ] . xyz ) , uv )");
    let set = |index: &str| format!("uv . xy = vec2 ( a_texcoords [ {index} ] ) ; ");
    let chosen = |row: u32, axis: &str| set(&format!("g_texcoord_indices [ {row} ] . {axis}"));
    let two = |name: &str, axes: [&str; 2], k: u32| format!("{name} . {} = {} ; {name} . {} = {} ; ", axes[0], map(k), axes[1], map(k + 1));
    let four = |name: &str, k: u32| format!("vec4 {name} = vec4 ( {} , {} , {} , {} ) ; ", map(k), map(k + 1), map(k + 2), map(k + 3));
    let mut section = "uv . z = float ( 1.f ) ; vec4 opacity_texcoord ; ".to_string();
    section += &(chosen(1, "x") + &two(TEXCOORDS[0], ["x", "y"], 14) + &chosen(1, "y") + &two(TEXCOORDS[0], ["z", "w"], 16));
    section += "@ . opacity_texcoord = opacity_texcoord ; ";
    section += &(set("0") + &four(TEXCOORDS[1], 0) + &four(TEXCOORDS[2], 4));
    section += &(chosen(0, "y") + "vec4 texcoords2 ; " + &two(TEXCOORDS[3], ["x", "y"], 8));
    section += &(chosen(0, "z") + &two(TEXCOORDS[3], ["z", "w"], 10));
    section += &(chosen(0, "w") + "vec4 texcoords3 ; " + &two(TEXCOORDS[4], ["x", "y"], 12));
    section += &(chosen(1, "z") + &two(TEXCOORDS[4], ["z", "w"], 18));
    for name in &TEXCOORDS[1..] {
        section += &format!("@ . {name} = {name} ; ");
    }
    section
}

/// Where and what the fragment stage writes to colour output 0 in place of its colour: the largest difference of the tangent
/// frames, of the shadow coordinates, and of the view distance or texture coordinates; -1 marks such a pixel.
fn show_differences(t: &[Token], blocks: &[Option<Block>; 3], applied: u32) -> Option<(usize, String)> {
    let main = (0..t.len()).find(|at| matches(t, *at, &["void", "main", "("]) && at + 3 < t.len())?;
    let open = (main + 3..t.len()).find(|k| t[*k].is("{"))?;
    let end = Some(closing(t, open + 1, "{", "}")).filter(|end| *end < t.len())?;
    let mut output = None;
    for form in ["layout ( location = 0 ) out vec4 $ ;", "layout ( location = ( 0 ) ) out vec4 $ ;"] {
        let form = Pattern::new(form, "");
        output = form.only(t).map(|at| &t[at + form.len() - 2].text).or(output);
    }
    let output = output?;
    let instance = |k: usize| blocks[k].as_ref().map_or("", |b| b.instance);
    let mut v = "\n { float fgo_e0 = 0.f, fgo_e1 = 0.f, fgo_e2 = 0.f;\n".to_string();
    if applied & TANGENT_FRAME != 0 {
        v += &"  for (int k = 0; k < 4; ++k) { vec4 q = g_tangent_transforms[k];
   vec3 a = abs(@.tangents[k] - (q.x * @.fgo_tangent + q.y * @.fgo_binormal)); vec3 b = abs(@.binormals[k] - (q.z * @.fgo_tangent + q.w * @.fgo_binormal));
   fgo_e0 = max(fgo_e0, max(max(max(a.x, a.y), a.z), max(max(b.x, b.y), b.z))); }
"
        .replace('@', instance(0));
    }
    if applied & SHADOW_POSITION != 0 {
        v += &"  for (int k = 0; k < 3; ++k) { vec3 c = vec3(dot(g_shadow_fetches[k * 3 + 0], #), dot(g_shadow_fetches[k * 3 + 1], #), dot(g_shadow_fetches[k * 3 + 2], #));
   vec3 a = abs(@.shadow_texcoords[k].xyz - c); fgo_e1 = max(fgo_e1, max(max(a.x, a.y), a.z)); }
  fgo_e2 = abs(@.view_distance - dot(g_projection_view[3], #)) / max(abs(@.view_distance), 1e-6);
"
        .replace('#', "vec4(@.position.xyz, 1.f)")
        .replace('@', instance(1));
    }
    if applied & TEXCOORD != 0 {
        v += &"  { vec4 o[5] = vec4[5](@.opacity_texcoord, @.texcoords0, @.texcoords1, @.texcoords2, @.texcoords3);
   vec4 c[5] = vec4[5](fgo_tc_opacity(), fgo_tc0(), fgo_tc1(), fgo_tc2(), fgo_tc3());
   for (int k = 0; k < 5; ++k) { vec4 a = abs(o[k] - c[k]) / max(vec4(1.f), abs(o[k])); fgo_e2 = max(fgo_e2, max(max(a.x, a.y), max(a.z, a.w))); } }
"
        .replace('@', instance(2));
    }
    v += &format!("  {output} = vec4(fgo_e0, fgo_e1, fgo_e2, -1.f); }}\n");
    Some((end, v))
}

/// A vertex input array read with an index that is not constant, as a choice among its elements. Whether there was one.
fn attribute_select(t: &[Token], edits: &mut Edits) -> bool {
    let mut functions = String::new();
    let mut chosen = Vec::new();
    let mut depth = 0;
    for at in 0..t.len().saturating_sub(5) {
        depth += i32::from(t[at].is("{")) - i32::from(t[at].is("}"));
        let array = matches(t, at, &["in", "$", "$", "[", "$", "]"]) && t[at + 2].name() && t[at + 4].kind == Kind::Number;
        if depth != 0 || !array || !t[at + 1].any(&["vec2", "vec3", "vec4", "float"]) {
            continue;
        }
        let (kind, name, count) = (&t[at + 1].text, &*t[at + 2].text, number(&t[at + 4].text));
        let Some(dynamic) = (2..=8).contains(&count).then(|| dynamic_reads(t, name, at + 2)).flatten().filter(|d| !d.is_empty()) else { continue };
        functions += &format!("{kind} fgo_attr_{name}(int fgo_i) {{ return ");
        (1..count).for_each(|k| functions += &format!("fgo_i == {k} ? {name}[{k}] : "));
        functions += &format!("{name}[0]; }}\n");
        for (begin, close) in dynamic {
            if !edits.0.iter().chain(&chosen).any(|e: &Edit| e.begin < close + 1 && begin < e.end) {
                chosen.push(Edit { begin, end: close + 1, text: format!("fgo_attr_{name}(int({}))", join(&t[begin + 2..close])) });
            }
        }
    }
    let main = (0..t.len()).find(|at| matches(t, *at, &["void", "main", "("]));
    let free = |main: &usize| !edits.0.iter().chain(&chosen).any(|e| (e.begin..e.end).contains(main));
    match main.filter(free) {
        Some(main) if !functions.is_empty() => {
            edits.0.append(&mut chosen);
            edits.insert(main, functions);
            true
        }
        _ => false,
    }
}
/// The reads of the array `name`, declared at `declaration`, whose index is not a number: their first token and closing
/// bracket. `None` when it is used in another way.
fn dynamic_reads(t: &[Token], name: &str, declaration: usize) -> Option<Vec<(usize, usize)>> {
    let mut reads = Vec::new();
    for at in 0..t.len() - 1 {
        if at == declaration || !t[at].is(name) || (at > 0 && t[at - 1].is(".")) {
            continue;
        }
        if !t[at + 1].is("[") {
            return None;
        }
        let close = closing(t, at + 2, "[", "]");
        if close == t.len() {
            return None;
        }
        if close == at + 3 && t[at + 2].kind == Kind::Number {
            continue;
        }
        if t.get(close + 1).is_some_and(|t| t.any(&["=", "+=", "-=", "*=", "/=", "++", "--"])) {
            return None;
        }
        reads.push((at, close));
    }
    Some(reads)
}
