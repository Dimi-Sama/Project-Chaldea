//! From the game's OpenGL GLSL to Vulkan GLSL, on the text (what becomes what: `src/render/vulkan/vk_glsl.h`).
use super::{Rules, Stage, glslang, interface, pointers, tokens::*};
use std::collections::{BTreeSet, HashSet};

/// What the translated text is and does.
#[derive(Clone, Debug, Default)]
pub struct Translation {
    pub text: String,
    pub uses_draw_id: bool,
    pub writes_clip_distance: bool,
    pub uses_pointers: bool,
    /// The kinds of bindless textures it reads ("2D", "Cube"...).
    pub bindless: Vec<String>,
    /// Loose uniforms with a location of their own.
    pub locations: Vec<(String, i32)>,
    /// The stage-interface rewrites it took (`interface`).
    pub interface: u32,
}

const PREAMBLE: &str = "#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_ARB_shader_draw_parameters : require
#extension GL_KHR_shader_subgroup_basic : require
#extension GL_KHR_shader_subgroup_vote : require
#extension GL_KHR_shader_subgroup_ballot : require
#extension GL_EXT_shader_atomic_float : enable
";

/// Translates a stage; why it cannot be is appended to `log`, as notes about it are.
pub fn translate(stage: Stage, source: &str, rules: &Rules, log: &mut String) -> Option<Translation> {
    let expanded = preprocess(stage, source, log)?;
    translate_expanded(stage, expanded, rules, log).map_err(|e| *log += &format!("translation: {e}\n")).ok().flatten()
}

fn translate_expanded(stage: Stage, mut source: String, rules: &Rules, log: &mut String) -> Result<Option<Translation>, String> {
    let mut out = Translation::default();
    if rules.interface != 0 {
        let rewritten = interface::rewrite(stage, &source, rules.interface);
        *log += &rewritten.log;
        out.interface = rewritten.applied;
        source = rewritten.source.unwrap_or(source);
    }
    let Some(version) = source.find("#version") else {
        *log += "preprocessed source lost #version\n";
        return Ok(None);
    };
    let rest = source[version..].find('\n').map_or(source.len(), |n| version + n + 1);
    let source = [&source[..version], PREAMBLE, &small_types(&source), &source[rest..]].concat();

    let tokens = lenient(tokenize(&source));
    let lowered = pointers::lower(&tokens, rules.emulate_float_atomics)?;
    out.uses_pointers = lowered.has_pointers;
    let mut kinds = BTreeSet::new();
    let text = bindless(&lowered.text, rules.uniform_handles, &mut kinds)?;
    let (mut text, subgroups) = builtins(&text, &mut out)?;
    if stage != Stage::Compute {
        text = wide_varyings(text);
    }

    let mut declarations = lowered.declarations;
    for kind in &kinds {
        let (prefix, base) = match kind.as_bytes() {
            [b'i' | b'u', c, ..] if c.is_ascii_digit() || matches!(c, b'B' | b'C') => kind.split_at(1),
            _ => ("", &**kind),
        };
        declarations += &format!("layout(set = 1, binding = 0) uniform {prefix}sampler{base} fgo_tex_{kind}[];\n");
    }
    if !kinds.is_empty() {
        declarations += "uint fgo_hidx(uint64_t h){ return uint(h); }\nuint fgo_hidx(uvec2 h){ return h.x; }\nuint fgo_hidx(uint h){ return h; }\n";
    }
    if out.uses_draw_id {
        declarations += "layout(push_constant) uniform fgo_PushConstants { int draw_id; int fgo_pad0; int fgo_pad1; int fgo_pad2; } fgo_pc;\n";
    }
    if out.writes_clip_distance {
        declarations += "layout(constant_id = 0) const uint fgo_clip_mask = 255u;\n";
    }
    if subgroups {
        declarations += "uint64_t fgo_ballot64(bool b){ uvec4 v = subgroupBallot(b); return packUint2x32(v.xy); }\n\
            uint fgo_ballot32(bool b){ return subgroupBallot(b).x; }\nuint fgo_active32(){ return subgroupBallot(true).x; }\n";
    }
    out.bindless = kinds.into_iter().collect();
    /* after the version, the extensions and the line markers at the top */
    let tokens = tokenize(&text);
    out.locations = locations(&tokens);
    let (head, body) = tokens.split_at(tokens.iter().take_while(|t| t.kind == Kind::Directive).count());
    out.text = [&join(head), "\n", &declarations, &join(body)].concat();
    Ok(Some(out))
}

/* ---- before the tokens: whole lines */

/// The name of a directive line, "" for another one.
fn directive(line: &str) -> &str {
    let blank = [' ', '\t'];
    let Some(rest) = line.trim_start_matches(blank).strip_prefix('#') else { return "" };
    let rest = rest.trim_start_matches(blank);
    &rest[..rest.bytes().take_while(u8::is_ascii_alphabetic).count()]
}

/// Macros and conditionals resolved and comments gone, as the OpenGL driver does it: `VULKAN` is not defined (the game's
/// sources have their own `#if VULKAN` parts, which it never compiles).
fn preprocess(stage: Stage, source: &str, log: &mut String) -> Option<String> {
    /* extensions whose constructs are rewritten here; the ones this translation needs come with the preamble */
    const DROPPED: [&str; 10] = [
        "GL_NV_gpu_shader5",
        "GL_NV_shader_buffer_load",
        "GL_NV_shader_thread_group",
        "GL_ARB_shader_ballot",
        "GL_ARB_shader_group_vote",
        "GL_NV_shader_atomic_float",
        "GL_ARB_shader_draw_parameters",
        "GL_ARB_bindless_texture",
        "GL_NV_bindless_texture",
        "GL_ARB_gpu_shader_int64",
    ];
    let mut lines: Vec<&str> = source.split('\n').collect();
    if !lines.iter().any(|l| directive(l) == "version") {
        *log += "source has no #version line\n";
        return None;
    }
    for line in &mut lines {
        if directive(line) == "extension" && DROPPED.iter().any(|name| line.contains(name)) {
            *line = "";
        }
    }
    let first_else = one_else(&mut lines);
    if !first_else.is_empty() {
        /* the first #else of such a conditional must not be taken: the device's compiler stops there */
        let marked: Vec<String> = lines
            .iter()
            .enumerate()
            .map(|(k, line)| format!("{line}{}\n", if first_else.contains(&k) { "\n#error FGO_FIRST_ELSE_GROUP_ACTIVE" } else { "" }))
            .collect();
        if glslang::preprocess(stage, &marked.concat()).is_err() {
            *log += "a conditional with two #else groups takes its first #else group: the OpenGL compiler rejects that form\n";
            return None;
        }
    }
    let text = lines.iter().flat_map(|line| [*line, "\n"]).collect::<String>();
    glslang::preprocess(stage, &text).map_err(|e| *log += &(e + "preprocessing failed\n")).ok()
}
/// A conditional with more than one `#else`, as the device's OpenGL compiler reads it (measured, `tests/guest_gl_else_probe.c`):
/// once a part was taken every later `#else` is skipped, and nothing compiles when none was before the first. The later
/// `#else` lines are blanked, so that what they start joins the first one's part. Returns the lines of these first ones.
fn one_else(lines: &mut [&str]) -> BTreeSet<usize> {
    let mut first = BTreeSet::new();
    let mut open: Vec<Option<usize>> = Vec::new();
    for (k, line) in lines.iter_mut().enumerate() {
        match directive(line) {
            "if" | "ifdef" | "ifndef" => open.push(None),
            "else" => match open.last_mut() {
                Some(Some(earlier)) => {
                    first.insert(*earlier);
                    *line = "";
                }
                Some(none) => *none = Some(k),
                None => {}
            },
            "endif" => _ = open.pop(),
            _ => {}
        }
    }
    first
}

/// The extensions of the 8 and 16-bit types a stage has. Not for every stage: their implicit conversions make a float
/// function of an integer vector (`length(ivec2)`) ambiguous, which the original compiler takes as the float one.
fn small_types(source: &str) -> String {
    let mut found: Vec<&str> = Vec::new();
    for token in tokenize(source).iter().filter(|t| t.name()) {
        let name = &*token.text;
        let starts = |prefixes: &[&str]| prefixes.iter().any(|p| name.starts_with(p));
        let kinds = [
            ("float16", name == "float16_t" || starts(&["f16vec", "f16mat"])),
            ("int16", matches!(name, "int16_t" | "uint16_t") || starts(&["i16vec", "u16vec"])),
            ("int8", matches!(name, "int8_t" | "uint8_t") || starts(&["i8vec", "u8vec"])),
        ];
        for (kind, _) in kinds.iter().filter(|k| k.1) {
            if !found.contains(kind) {
                found.push(kind);
            }
        }
    }
    found.iter().map(|kind| format!("#extension GL_EXT_shader_explicit_arithmetic_types_{kind} : require\n")).collect()
}

/* ---- NVIDIA's lenient forms as standard GLSL, each with the same meaning */

/// Names that are keywords in Vulkan GLSL only.
fn vulkan_keyword(name: &str) -> bool {
    let base = name.strip_prefix(['i', 'u']).unwrap_or(name);
    let texture = matches!(
        base,
        "texture1D"
            | "texture2D"
            | "texture3D"
            | "textureCube"
            | "texture2DRect"
            | "texture1DArray"
            | "texture2DArray"
            | "textureCubeArray"
            | "textureBuffer"
            | "texture2DMS"
            | "texture2DMSArray"
            | "subpassInput"
            | "subpassInputMS"
    );
    texture || matches!(name, "sampler" | "samplerShadow")
}
fn standard_name(name: &str) -> Option<&'static str> {
    Some(match name {
        /* the explicit 32-bit types are the plain ones, whose overloads the original compiler uses */
        "uint32_t" => "uint",
        "int32_t" => "int",
        "float32_t" => "float",
        "u32vec2" => "uvec2",
        "u32vec3" => "uvec3",
        "u32vec4" => "uvec4",
        "i32vec2" => "ivec2",
        "i32vec3" => "ivec3",
        "i32vec4" => "ivec4",
        "f32vec2" => "vec2",
        "f32vec3" => "vec3",
        "f32vec4" => "vec4",
        /* built in with an AMD extension, defined by the stages themselves */
        "min3" => "fgo_fn_min3",
        "max3" => "fgo_fn_max3",
        "mid3" => "fgo_fn_mid3",
        _ => return None,
    })
}

fn lenient(tokens: Vec<Token<'_>>) -> Vec<Token<'_>> {
    hoist_structs(std430_blocks(without_parameter_const(standard_tokens(tokens))))
}
fn standard_tokens(tokens: Vec<Token<'_>>) -> Vec<Token<'_>> {
    let mut out: Vec<Token> = Vec::with_capacity(tokens.len() + 64);
    let mut tokens = tokens.into_iter().peekable();
    while let Some(t) = tokens.next() {
        if t.is("-") && tokens.next_if(|n| n.is(">") && !n.space.contains('\n')).is_some() {
            /* the preprocessor writes "->" in two parts */
            out.push(t.with("->"));
        } else if t.name() {
            /* precision means nothing on the desktop, and a prototype may differ from its function in it */
            match &*t.text {
                "precision" => _ = tokens.find(|t| t.is(";")),
                "highp" | "mediump" | "lowp" => {}
                name => match standard_name(name) {
                    Some(name) => out.push(t.with(name)),
                    None if vulkan_keyword(name) => out.push(t.with(format!("fgo_kw_{name}"))),
                    None => out.push(t),
                },
            }
        } else {
            out.push(t);
        }
    }
    out
}
/// A prototype and its function may differ in the `const` of a parameter there; it only forbids an assignment.
fn without_parameter_const(mut t: Vec<Token<'_>>) -> Vec<Token<'_>> {
    let (mut depth, mut at) = (0, 0);
    let mut dropped = Vec::new();
    while at < t.len() {
        depth += i32::from(t[at].is("{")) - i32::from(t[at].is("}"));
        let function = depth == 0 && at + 2 < t.len() && t[at].name() && t[at + 1].name() && t[at + 2].is("(");
        if function && !t[at].any(&["layout", "return"]) {
            let mut inside = 1;
            at += 3;
            while at < t.len() {
                inside += i32::from(t[at].is("(")) - i32::from(t[at].is(")"));
                if inside == 0 {
                    break;
                }
                if inside == 1 && t[at].is("const") {
                    dropped.push(at);
                }
                at += 1;
            }
        }
        at += 1;
    }
    /* the next token takes the space in front of it */
    for at in dropped.into_iter().rev() {
        let gone = t.remove(at);
        if let Some(next) = t.get_mut(at) {
            next.space = [&*gone.space, &*next.space].concat().into();
        }
    }
    t
}
/// The device's OpenGL compiler lays out a uniform block without a packing, or a "shared" or "packed" one, with the std430
/// rules (measured, `tests/guest_gl_layout_probe.c`); glslang would take std140. A std140 block stays one.
fn std430_blocks(t: Vec<Token<'_>>) -> Vec<Token<'_>> {
    let mut out: Vec<Token> = Vec::with_capacity(t.len() + 64);
    let blocks: Vec<bool> = (0..t.len()).map(|k| t[k].is("uniform") && k + 2 < t.len() && t[k + 1].name() && t[k + 2].is("{")).collect();
    let mut depth = 0;
    for (mut token, block) in t.into_iter().zip(blocks) {
        depth += i32::from(token.is("{")) - i32::from(token.is("}"));
        if depth == 0 && block {
            if let Some(open) = layout_before(&out) {
                let mut packing = false;
                let end = out.len() - 1;
                for word in &mut out[open + 1..end] {
                    if word.any(&["shared", "packed"]) {
                        word.text = "std430".into();
                    }
                    packing |= word.any(&["std140", "std430", "scalar"]);
                }
                if !packing {
                    out.splice(open + 1..open + 1, [Token::new(Kind::Name, "std430", ""), Token::new(Kind::Sign, ",", "")]);
                }
            } else {
                out.push(Token::new(Kind::Name, "layout", std::mem::replace(&mut token.space, " ".into())));
                out.extend([Token::new(Kind::Sign, "(", ""), Token::new(Kind::Name, "std430", ""), Token::new(Kind::Sign, ")", "")]);
            }
        }
        out.push(token);
    }
    out
}
/// The parenthesis of a `layout(...)` the tokens end with.
fn layout_before(t: &[Token]) -> Option<usize> {
    if !t.last()?.is(")") {
        return None;
    }
    let mut depth = 0;
    let open = t.iter().rposition(|t| {
        depth += i32::from(t.is(")")) - i32::from(t.is("("));
        depth == 0
    })?;
    (open > 0 && t[open - 1].is("layout")).then_some(open)
}
/// Structs defined inside a struct or a block go in front of the declaration around them.
fn hoist_structs(t: Vec<Token<'_>>) -> Vec<Token<'_>> {
    let mut out: Vec<Token> = Vec::with_capacity(t.len());
    let mut bodies: Vec<bool> = Vec::new(); /* the open braces: of a struct or block, or not */
    let (mut declaration, mut nameless, mut at) = (0, 0, 0);
    while at < t.len() {
        let token = &t[at];
        at += 1;
        if token.is("struct") && bodies.last() == Some(&true) {
            let named = t.get(at).is_some_and(Token::name);
            let open = at + usize::from(named);
            let name = if named {
                t[at].text.clone()
            } else {
                nameless += 1;
                format!("fgo_nested_{}", nameless - 1).into()
            };
            if t.get(open).is_some_and(|t| t.is("{")) {
                let end = (closing(&t, open + 1, "{", "}") + 1).min(t.len());
                let mut definition = vec![Token::new(Kind::Name, "struct", "\n"), Token::new(Kind::Name, name.clone(), " ")];
                definition.extend_from_slice(&t[open..end]);
                definition.push(Token::new(Kind::Sign, ";", ""));
                let length = definition.len();
                out.splice(declaration..declaration, definition);
                declaration += length;
                out.push(Token::new(Kind::Name, name, token.space.clone()));
                at = end;
                continue;
            }
        }
        out.push(token.clone());
        if token.is("{") {
            let before = |n: usize| if at > n { &t[at - 1 - n] } else { &NOTHING };
            let named = before(1).name() && before(2).any(&["struct", "uniform", "buffer", "in", "out"]);
            bodies.push(at > 2 && (named || before(1).is("struct")));
        } else {
            if token.is("}") {
                bodies.pop();
            }
            if bodies.is_empty() && (token.kind == Kind::Directive || token.any(&[";", "}"])) {
                declaration = out.len();
            }
        }
    }
    out
}

/* ---- textures by handle */

/// Of `sampler2D(`: "2D"; of `usamplerCube(`: "uCube".
fn sampler_kind(name: &str) -> Option<String> {
    const SHAPES: [&str; 11] = ["1D", "2D", "3D", "Cube", "2DRect", "1DArray", "2DArray", "CubeArray", "Buffer", "2DMS", "2DMSArray"];
    let (prefix, rest) = name.split_at(usize::from(name.starts_with(['i', 'u'])));
    let shape = rest.strip_prefix("sampler")?;
    let base = shape.strip_suffix("Shadow").filter(|b| !b.is_empty()).unwrap_or(shape);
    SHAPES.contains(&base).then(|| format!("{prefix}{shape}"))
}

/// `sampler2D(handle)` as an element of the array of every 2D texture. With `uniform_handles` an index that only reads
/// uniforms, the same for a whole draw, is not marked as one that may differ.
fn bindless(source: &str, uniform_handles: bool, used: &mut BTreeSet<String>) -> Result<String, String> {
    let t = tokenize(source);
    let uniforms = if uniform_handles { uniform_names(&t) } else { HashSet::new() };
    let mut out = String::with_capacity(source.len() + source.len() / 8);
    let mut at = 0;
    while at < t.len() {
        let token = &t[at];
        let constructor = token.name() && t.get(at + 1).is_some_and(|t| t.is("(")) && !(at > 0 && t[at - 1].is("uniform"));
        if let Some(kind) = constructor.then(|| sampler_kind(&token.text)).flatten() {
            let (mut depth, mut comma, mut end) = (1, false, at + 2);
            loop {
                match t.get(end).map(|t| &*t.text) {
                    None => return Err("unbalanced sampler constructor".into()),
                    Some("(" | "[") => depth += 1,
                    Some(")" | "]") => depth -= 1,
                    Some(",") => comma |= depth == 1,
                    _ => {}
                }
                if depth == 0 {
                    break;
                }
                end += 1;
            }
            if !comma {
                let handle = &t[at + 2..end];
                let index = format!("fgo_hidx({})", join(handle));
                let index = if uniform_handles && only_uniforms(handle, &uniforms) { index } else { format!("nonuniformEXT({index})") };
                out += &format!("{}fgo_tex_{kind}[{index}]", token.space);
                used.insert(kind);
                at = end + 1;
                continue;
            }
        }
        token.write(&mut out);
        at += 1;
    }
    Ok(out)
}
/// The names of the uniforms and the uniform blocks' members, without those declared a second time elsewhere (which could
/// hide them).
fn uniform_names<'t>(t: &'t [Token]) -> HashSet<&'t str> {
    let mut names = HashSet::new();
    let mut declaring = vec![false; t.len()];
    let is = |at: usize, texts: &[&str]| t.get(at).is_some_and(|t| t.any(texts));
    let name = |at: usize| t.get(at).is_some_and(Token::name);
    for at in (0..t.len()).filter(|at| t[*at].is("uniform")) {
        declaring[at] = true;
        if name(at + 1) && is(at + 2, &["{"]) {
            /* a block: its members, and the name of the instance */
            declaring[at + 1] = true;
            let end = closing(t, at + 3, "{", "}");
            let mut depth = 1;
            for k in at + 3..end {
                declaring[k] = true;
                depth += i32::from(t[k].is("{")) - i32::from(t[k].is("}"));
                if depth == 1 && name(k) && is(k + 1, &[";", "[", ","]) && (name(k - 1) || is(k - 1, &[","])) {
                    names.insert(&*t[k].text);
                }
            }
            if end < t.len() {
                declaring[end] = true;
                if name(end + 1) {
                    names.insert(&*t[end + 1].text);
                    declaring[end + 1] = true;
                }
            }
            continue;
        }
        for k in (at + 1..t.len()).take_while(|k| !is(*k, &[";", "{"])) {
            declaring[k] = true;
            if name(k) && is(k + 1, &[";", "[", "=", ","]) && name(k - 1) {
                names.insert(&*t[k].text);
            }
        }
    }
    /* <type> <name> followed by ; = [ , ) */
    const NOT_TYPES: [&str; 10] = ["return", "else", "case", "uniform", "in", "out", "inout", "const", "flat", "layout"];
    for k in 1..t.len().saturating_sub(1) {
        if !declaring[k] && name(k) && name(k - 1) && !is(k - 1, &NOT_TYPES) && is(k + 1, &[";", "=", "[", ",", ")"]) {
            names.remove(&*t[k].text);
        }
    }
    names
}
fn only_uniforms(t: &[Token], uniforms: &HashSet<&str>) -> bool {
    !t.is_empty()
        && t.iter().enumerate().all(|(k, token)| match token.kind {
            Kind::Number => true,
            /* a member of a block's instance, or a uniform */
            Kind::Name => (k > 0 && t[k - 1].is(".")) || uniforms.contains(&*token.text),
            _ => token.any(&["(", ")", "[", "]", "+", "-", "*", "."]),
        })
}

/* ---- built-in names */

/// The text and whether it uses subgroups.
fn builtins(source: &str, flags: &mut Translation) -> Result<(String, bool), String> {
    let t = tokenize(source);
    let mut out = String::with_capacity(source.len() + 256);
    let mut subgroups = false;
    let mut at = 0;
    while at < t.len() {
        let token = &t[at];
        at += 1;
        if !token.name() {
            token.write(&mut out);
            continue;
        }
        let name = match &*token.text {
            "gl_VertexID" => "gl_VertexIndex",
            "gl_InstanceID" => "(gl_InstanceIndex - gl_BaseInstanceARB)",
            "gl_DrawIDARB" => {
                flags.uses_draw_id = true;
                "fgo_pc.draw_id"
            }
            "gl_ClipDistance" => {
                if let Some(end) = clip_distance(&t, at - 1, &mut out) {
                    flags.writes_clip_distance = true;
                    at = end;
                    continue;
                }
                "gl_ClipDistance"
            }
            "gl_WarpIDNV"
            | "gl_SMIDNV"
            | "gl_WarpsPerSMNV"
            | "gl_SMCountNV"
            | "readInvocationARB"
            | "gl_ThreadEqMaskNV"
            | "gl_ThreadGeMaskNV"
            | "gl_ThreadGtMaskNV"
            | "gl_ThreadLeMaskNV"
            | "gl_ThreadLtMaskNV"
            | "gl_SubGroupEqMaskARB"
            | "gl_SubGroupGeMaskARB"
            | "gl_SubGroupGtMaskARB"
            | "gl_SubGroupLeMaskARB"
            | "gl_SubGroupLtMaskARB" => {
                return Err(format!("unsupported vendor built-in {}", token.text));
            }
            name => {
                let subgroup = match name {
                    "gl_ThreadInWarpNV" | "gl_SubGroupInvocationARB" => "gl_SubgroupInvocationID",
                    "gl_WarpSizeNV" | "gl_SubGroupSizeARB" => "gl_SubgroupSize",
                    "anyInvocationARB" | "anyThreadNV" => "subgroupAny",
                    "allInvocationsARB" | "allThreadsNV" => "subgroupAll",
                    "allInvocationsEqualARB" => "subgroupAllEqual",
                    "readFirstInvocationARB" => "subgroupBroadcastFirst",
                    "ballotARB" => "fgo_ballot64",
                    "ballotThreadNV" => "fgo_ballot32",
                    "activeThreadsNV" => "fgo_active32",
                    _ => "",
                };
                subgroups |= !subgroup.is_empty();
                if subgroup.is_empty() { name } else { subgroup }
            }
        };
        out.push_str(&token.space);
        out.push_str(name);
    }
    Ok((out, subgroups))
}
/// `gl_ClipDistance[N] = value`, written only when plane N is on (glEnable). Returns where the statement's `;` is.
fn clip_distance(t: &[Token], at: usize, out: &mut String) -> Option<usize> {
    if at + 3 >= t.len() || !t[at + 1].is("[") {
        return None;
    }
    let close = closing(t, at + 2, "[", "]");
    if !t.get(close + 1)?.is("=") {
        return None;
    }
    let value = close + 2;
    let mut depth = 0;
    let end = t[value..].iter().position(|t| {
        depth += i32::from(t.any(&["(", "[", "{"])) - i32::from(t.any(&[")", "]", "}"]));
        depth == 0 && t.is(";")
    });
    let end = end.map_or(t.len(), |n| value + n);
    let (index, value) = (join(&t[at + 2..close]), join(&t[value..end]));
    *out += &format!("{} = ((fgo_clip_mask & (1u << uint({index}))) != 0u) ? ({value}) : 1.0", join(&t[at..=close]));
    Some(end)
}

/* ---- between stages */

struct Varying<'t> {
    /// "" for a loose one.
    instance: &'t str,
    member: &'t str,
    signed: bool,
}
/// 64-bit scalars passed between stages (texture handles) travel as `uvec2`, bit for bit the same: the Adreno 830's driver
/// refuses a pipeline with a 64-bit varying. Only plain members of blocks and plain variables that are read and assigned; any
/// other use leaves the whole source as it is.
fn wide_varyings(source: String) -> String {
    let t = tokenize(&source);
    let wide = |at: usize| t.get(at).is_some_and(|t| t.any(&["uint64_t", "int64_t"]));
    let name = |at: usize| t.get(at).is_some_and(Token::name);
    let is = |at: usize, text: &str| t.get(at).is_some_and(|t| t.is(text));
    let mut varyings: Vec<Varying> = Vec::new();
    let mut types = HashSet::new(); /* where their types are */
    let (mut depth, mut at) = (0, 0);
    while at < t.len() {
        depth += i32::from(t[at].is("{")) - i32::from(t[at].is("}"));
        if depth == 0 && t[at].any(&["in", "out"]) {
            if name(at + 1) && is(at + 2, "{") {
                let end = closing(&t, at + 3, "{", "}");
                if name(end + 1) && is(end + 2, ";") {
                    let mut inside = 1;
                    for k in at + 3..end {
                        inside += i32::from(t[k].is("{")) - i32::from(t[k].is("}"));
                        if inside == 1 && wide(k) && name(k + 1) && is(k + 2, ";") {
                            varyings.push(Varying { instance: &t[end + 1].text, member: &t[k + 1].text, signed: t[k].is("int64_t") });
                            types.insert(k);
                        }
                    }
                    at = end;
                }
            } else if wide(at + 1) && name(at + 2) && is(at + 3, ";") {
                varyings.push(Varying { instance: "", member: &t[at + 2].text, signed: t[at + 1].is("int64_t") });
                types.insert(at + 1);
            }
        }
        at += 1;
    }
    match uses_as_pairs(&t, &varyings, &types) {
        Some(text) if !varyings.is_empty() => text,
        _ => source,
    }
}
fn uses_as_pairs(t: &[Token], varyings: &[Varying], types: &HashSet<usize>) -> Option<String> {
    let mut out = String::new();
    let mut at = 0;
    while at < t.len() {
        let token = &t[at];
        if types.contains(&at) {
            token.with("uvec2").write(&mut out);
            at += 1;
            continue;
        }
        let used = varyings.iter().find(|v| match v.instance {
            "" => token.name() && token.is(v.member) && !(at > 0 && t[at - 1].is(".")),
            instance => token.is(instance) && at + 2 < t.len() && t[at + 1].is(".") && t[at + 2].is(v.member),
        });
        let Some(v) = used.filter(|v| !(v.instance.is_empty() && at > 0 && types.contains(&(at - 1)))) else {
            token.write(&mut out);
            at += 1;
            continue;
        };
        let after = at + if v.instance.is_empty() { 1 } else { 3 };
        let place: String = t[at..after].iter().map(|t| &*t.text).collect();
        let next = t.get(after).unwrap_or(&NOTHING);
        if next.is("=") {
            let mut depth = 0;
            let end = after
                + 1
                + t[after + 1..].iter().position(|t| {
                    let ends = depth == 0 && t.is(";");
                    depth += i32::from(t.any(&["(", "["])) - i32::from(t.any(&[")", "]"]));
                    ends
                })?;
            token.with(format!("{place} = unpackUint2x32(uint64_t({}))", join(&t[after + 1..end]))).write(&mut out);
            at = end;
            continue;
        }
        let changed = next.any(&["+=", "-=", "++", "--", "*=", "|=", "&=", "^=", "<<=", ">>="]);
        if changed || (at > 0 && t[at - 1].any(&["++", "--"])) {
            return None;
        }
        token.with(format!("{}(packUint2x32({place}))", if v.signed { "int64_t" } else { "uint64_t" })).write(&mut out);
        at = after;
    }
    Some(out)
}

/// `layout(location = N) uniform T name`: glslang drops the location of a loose uniform, which the game may use without
/// asking for it.
fn locations(t: &[Token]) -> Vec<(String, i32)> {
    let mut found = Vec::new();
    let mut depth = 0;
    for at in 0..t.len() {
        depth += i32::from(t[at].is("{")) - i32::from(t[at].is("}"));
        if depth != 0 || !t[at].is("layout") || !t.get(at + 1).is_some_and(|t| t.is("(")) {
            continue;
        }
        let (mut location, mut inside, mut k) = (None, 0, at + 2);
        while k < t.len() && (inside != 0 || !t[k].is(")")) {
            if t[k].is("location") && k + 2 < t.len() && t[k + 1].is("=") {
                /* N, or a macro that was (N) */
                let open = t[k + 2..].iter().take_while(|t| t.is("(")).count();
                let value = k + 2 + open;
                let closed = t.get(value + 1..value + 1 + open).is_some_and(|t| t.iter().all(|t| t.is(")")));
                if closed && t[value].kind == Kind::Number {
                    location = Some(number(&t[value].text) as i32);
                    k = value + 1 + open;
                    continue;
                }
            }
            inside += i32::from(t[k].is("(")) - i32::from(t[k].is(")"));
            k += 1;
        }
        if let (Some(location), Some([uniform, kind, name, ..])) = (location, t.get(k + 1..))
            && uniform.is("uniform")
            && kind.name()
            && name.name()
        {
            found.push((name.text.to_string(), location));
        }
    }
    found
}
