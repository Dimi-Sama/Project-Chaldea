//! GPU pointers (`float *p`, GL_NV_shader_buffer_load) as 64-bit addresses read through buffer references.
//!
//! The pass goes over the statements and copies what has no pointer in it. Where an expression starts that may have one, it
//! is parsed and written again with every step in bytes, scaled by the std430 size of what the pointer points to.
use super::tokens::*;
use std::{
    collections::{BTreeSet, HashMap, HashSet},
    rc::Rc,
};

type Answer<T> = Result<T, String>;
fn fail<T>(why: impl Into<String>) -> Answer<T> {
    Err(why.into())
}

const BUILTIN_TYPES: [&str; 77] = [
    "void",
    "bool",
    "int",
    "uint",
    "float",
    "double",
    "vec2",
    "vec3",
    "vec4",
    "ivec2",
    "ivec3",
    "ivec4",
    "uvec2",
    "uvec3",
    "uvec4",
    "bvec2",
    "bvec3",
    "bvec4",
    "dvec2",
    "dvec3",
    "dvec4",
    "mat2",
    "mat3",
    "mat4",
    "mat2x2",
    "mat2x3",
    "mat2x4",
    "mat3x2",
    "mat3x3",
    "mat3x4",
    "mat4x2",
    "mat4x3",
    "mat4x4",
    "int8_t",
    "uint8_t",
    "int16_t",
    "uint16_t",
    "int32_t",
    "uint32_t",
    "float16_t",
    "float32_t",
    "float64_t",
    "int64_t",
    "uint64_t",
    "i64vec2",
    "i64vec3",
    "i64vec4",
    "u64vec2",
    "u64vec3",
    "u64vec4",
    "f16vec2",
    "f16vec3",
    "f16vec4",
    "i8vec2",
    "i8vec3",
    "i8vec4",
    "u8vec2",
    "u8vec3",
    "u8vec4",
    "i16vec2",
    "i16vec3",
    "i16vec4",
    "u16vec2",
    "u16vec3",
    "u16vec4",
    "i32vec2",
    "i32vec3",
    "i32vec4",
    "u32vec2",
    "u32vec3",
    "u32vec4",
    "f32vec2",
    "f32vec3",
    "f32vec4",
    "f64vec2",
    "f64vec3",
    "f64vec4",
];
const VECTORS: [(&str, &str); 16] = [
    ("vec", "float"),
    ("ivec", "int"),
    ("uvec", "uint"),
    ("bvec", "bool"),
    ("dvec", "double"),
    ("i64vec", "int64_t"),
    ("u64vec", "uint64_t"),
    ("f16vec", "float16_t"),
    ("i8vec", "int8_t"),
    ("u8vec", "uint8_t"),
    ("i16vec", "int16_t"),
    ("u16vec", "uint16_t"),
    ("i32vec", "int"),
    ("u32vec", "uint"),
    ("f32vec", "float"),
    ("f64vec", "double"),
];

/// The constant expression at `at`: numbers, `+ - * / %` and parentheses (array sizes after preprocessing).
fn constant(t: &[Token], at: &mut usize, strength: u8) -> Answer<i64> {
    let mut value = constant_operand(t, at)?;
    while let Some(sign) = t.get(*at) {
        let p = match &*sign.text {
            "+" | "-" => 1,
            "*" | "/" | "%" => 2,
            _ => 0,
        };
        if p <= strength {
            break;
        }
        *at += 1;
        let right = constant(t, at, p)?;
        value = match &*sign.text {
            "+" => value.wrapping_add(right),
            "-" => value.wrapping_sub(right),
            "*" => value.wrapping_mul(right),
            _ if right == 0 => return fail("array size divides by zero"),
            "/" => value.wrapping_div(right),
            _ => value.wrapping_rem(right),
        };
    }
    Ok(value)
}
fn constant_operand(t: &[Token], at: &mut usize) -> Answer<i64> {
    let Some(first) = t.get(*at) else { return fail("array size expression ends early") };
    *at += 1;
    match &*first.text {
        "(" => {
            let value = constant(t, at, 0)?;
            if !t.get(*at).is_some_and(|t| t.is(")")) {
                return fail("array size: missing )");
            }
            *at += 1;
            Ok(value)
        }
        "-" => Ok(constant_operand(t, at)?.wrapping_neg()),
        "+" => constant_operand(t, at),
        text if first.kind == Kind::Number => Ok(number(text.trim_end_matches(['u', 'U', 'l', 'L']))),
        text => fail(format!("array size is not a constant: {text}")),
    }
}

#[derive(Clone, Copy, Default)]
struct Layout {
    size: u32,
    align: u32,
}
impl Layout {
    fn stride(self) -> u32 {
        self.size.next_multiple_of(self.align)
    }
}
#[derive(Clone)]
struct Member<'t> {
    kind: &'t str,
    pointer: bool,
    /// `[...]` as written; empty when it is no array.
    array: String,
}

/// An expression written again; `pointer`: what it points to when it is an address.
#[derive(Default)]
struct Value<'t> {
    text: String,
    pointer: Option<&'t str>,
}
impl<'t> Value<'t> {
    fn plain(text: String) -> Self {
        Self { text, pointer: None }
    }
}

/// Binding strength of a binary operator and whether it groups from the right; 0: no operator.
fn operator(text: &str) -> (u8, bool) {
    match text {
        "," => (1, false),
        "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "<<=" | ">>=" | "&=" | "^=" | "|=" => (2, true),
        "?" => (3, true),
        "||" => (4, false),
        "^^" => (5, false),
        "&&" => (6, false),
        "|" => (7, false),
        "^" => (8, false),
        "&" => (9, false),
        "==" | "!=" => (10, false),
        "<" | ">" | "<=" | ">=" => (11, false),
        "<<" | ">>" => (12, false),
        "+" | "-" => (13, false),
        "*" | "/" | "%" => (14, false),
        _ => (0, false),
    }
}

/// The text written so far, in pieces that can be taken back.
#[derive(Default)]
struct Output {
    text: String,
    starts: Vec<usize>,
}
impl Output {
    fn push(&mut self, parts: &[&str]) {
        self.starts.push(self.text.len());
        parts.iter().for_each(|p| self.text.push_str(p));
    }
    fn pop(&mut self) {
        if let Some(start) = self.starts.pop() {
            self.text.truncate(start);
        }
    }
}

pub struct Lowered {
    pub text: String,
    /// Declarations the text needs in front of it.
    pub declarations: String,
    pub has_pointers: bool,
}
/// Rewrites a stage. `emulate_float_atomics`: a float `atomicAdd` through a pointer becomes a compare-and-swap loop.
pub fn lower(tokens: &[Token], emulate_float_atomics: bool) -> Answer<Lowered> {
    let mut l = Lowering {
        t: tokens,
        types: BUILTIN_TYPES.into(),
        structs: HashMap::new(),
        layouts: HashMap::new(),
        measuring: Vec::new(),
        variables: HashMap::new(),
        members: HashMap::new(),
        functions: HashMap::new(),
        pointees: BTreeSet::new(),
        has_pointers: false,
        emulate_float_atomics,
        emulated: false,
    };
    l.learn()?;
    let text = l.run()?;
    /* references to a struct follow its definition; those to a builtin type come first */
    let mut declarations = String::new();
    for kind in std::mem::take(&mut l.pointees) {
        if kind != "void" && BUILTIN_TYPES.contains(&kind) {
            declarations += &l.reference(kind)?;
        }
    }
    if l.emulated {
        declarations += "float fgo_atomic_add_f32(uint64_t a, float v){ uint seen = fgo_ref_uint(a).v; uint want; \
            do { want = seen; seen = atomicCompSwap(fgo_ref_uint(a).v, want, floatBitsToUint(uintBitsToFloat(want) + v)); } while (seen != want); \
            return uintBitsToFloat(want); }\n";
    }
    Ok(Lowered { text, declarations, has_pointers: l.has_pointers })
}

struct Lowering<'t> {
    t: &'t [Token<'t>],
    types: HashSet<&'t str>,
    structs: HashMap<&'t str, Rc<[Member<'t>]>>,
    layouts: HashMap<String, Layout>,
    measuring: Vec<String>,
    /* what the pointers with a name point to */
    variables: HashMap<&'t str, &'t str>,
    members: HashMap<&'t str, &'t str>,
    functions: HashMap<&'t str, &'t str>,
    pointees: BTreeSet<&'t str>,
    has_pointers: bool,
    emulate_float_atomics: bool,
    emulated: bool,
}
impl<'t> Lowering<'t> {
    fn at(&self, at: usize) -> &'t Token<'t> {
        self.t.get(at).unwrap_or(&NOTHING)
    }
    /// The next token, which is passed over.
    fn next(&self, at: &mut usize) -> &'t Token<'t> {
        *at += 1;
        self.at(*at - 1)
    }
    fn is_type(&self, name: &str) -> bool {
        self.types.contains(name)
    }
    fn context(&self, at: usize) -> String {
        join(&self.t[at.saturating_sub(6).min(self.t.len())..(at + 6).min(self.t.len())])
    }

    /* ---- sizes (std430) */

    fn layout(&mut self, kind: &str) -> Answer<Layout> {
        if let Some(l) = self.layouts.get(kind) {
            return Ok(*l);
        }
        let scalar = |size| Ok(Layout { size, align: size });
        let digit = |at: usize| kind.as_bytes().get(at).filter(|c| (b'2'..=b'4').contains(c)).map(|c| u32::from(c - b'0'));
        let vector = VECTORS.iter().find(|(prefix, _)| kind.len() == prefix.len() + 1 && kind.starts_with(prefix) && digit(prefix.len()).is_some());
        let matrix = match kind.len() {
            _ if !kind.starts_with("mat") => None,
            4 => digit(3).map(|n| (n, n)),
            6 if kind.as_bytes()[4] == b'x' => digit(3).zip(digit(5)),
            _ => None,
        };
        let layout = match (kind, vector, matrix) {
            ("bool" | "int" | "uint" | "float" | "int32_t" | "uint32_t" | "float32_t", ..) => scalar(4),
            ("double" | "int64_t" | "uint64_t" | "float64_t", ..) => scalar(8),
            ("int16_t" | "uint16_t" | "float16_t", ..) => scalar(2),
            ("int8_t" | "uint8_t", ..) => scalar(1),
            (_, Some((prefix, scalar)), _) => {
                let (size, n) = (self.layout(scalar)?.size, digit(prefix.len()).unwrap_or(4));
                Ok(Layout { size: size * n, align: size * if n == 2 { 2 } else { 4 } })
            }
            (_, _, Some((columns, rows))) => {
                let column = self.layout(&format!("vec{rows}"))?;
                Ok(Layout { size: column.stride() * columns, align: column.align })
            }
            _ => self.struct_layout(kind),
        }?;
        self.layouts.insert(kind.into(), layout);
        Ok(layout)
    }
    fn struct_layout(&mut self, kind: &str) -> Answer<Layout> {
        let Some(members) = self.structs.get(kind).cloned() else {
            return fail(format!("pointer arithmetic on a type without a known layout: {kind}"));
        };
        /* one that is being measured is in this list; a struct inside itself has no size */
        if self.measuring.iter().any(|open| open == kind) {
            return fail(format!("struct {kind} contains itself"));
        }
        self.measuring.push(kind.into());
        let mut all = Layout { size: 0, align: 1 };
        for m in members.iter() {
            let one = if m.pointer { Layout { size: 8, align: 8 } } else { self.layout(m.kind)? };
            let mut size = one.size;
            if !m.array.is_empty() {
                let (t, mut count, mut at) = (tokenize(&m.array), 1u32, 0);
                at += t.iter().take_while(|t| t.text.is_empty()).count();
                while t.get(at).is_some_and(|t| t.is("[")) {
                    let end = closing(&t, at + 1, "[", "]");
                    let value = constant(&t[..end], &mut (at + 1), 0)?;
                    if value <= 0 {
                        return fail(format!("array size not positive in {kind}"));
                    }
                    count = count.wrapping_mul(value as u32);
                    at = end + 1;
                }
                size = one.stride().wrapping_mul(count);
            }
            all.size = all.size.next_multiple_of(one.align).wrapping_add(size);
            all.align = all.align.max(one.align);
        }
        self.measuring.pop();
        Ok(Layout { size: all.stride(), align: all.align })
    }
    fn stride(&mut self, kind: &str) -> Answer<u32> {
        if kind == "void" {
            return fail("arithmetic on an untyped pointer (packPtr result)");
        }
        Ok(self.layout(kind)?.stride())
    }
    fn reference(&mut self, kind: &str) -> Answer<String> {
        let align = self.layout(kind)?.align.clamp(4, 16);
        Ok(format!("layout(buffer_reference, std430, buffer_reference_align = {align}) buffer fgo_ref_{kind} {{ {kind} v; }};\n"))
    }

    /* ---- before the first statement: the structs and what is pointed to */

    fn learn(&mut self) -> Answer<()> {
        let t = self.t;
        let windows = || t.windows(3).enumerate().filter(|(_, w)| w[0].is("struct") && w[1].name());
        self.types.extend(windows().filter(|(_, w)| w[0].name()).map(|(_, w)| &*w[1].text));
        for (at, w) in windows().filter(|(_, w)| w[2].is("{")) {
            let name = &*w[1].text;
            let mut members = Vec::new();
            let mut rest = &t[at + 3..];
            while !rest.is_empty() && !rest[0].is("}") {
                let end = rest.iter().position(|t| t.any(&[";", "}"])).unwrap_or(rest.len());
                self.struct_members(name, &rest[..end], &mut members)?;
                rest = &rest[end..];
                if rest.first().is_some_and(|t| t.is(";")) {
                    rest = &rest[1..];
                }
            }
            self.structs.insert(name, members.into());
        }
        /* "TYPE *" in a declaration or a cast */
        let pointed = t.windows(3).filter(|w| w[1].is("*") && self.is_type(&w[0].text) && !w[0].is("void"));
        self.pointees = pointed.map(|w| &*w[0].text).collect();
        Ok(())
    }
    /// `qualifiers TYPE ['*'] name [arrays], name [arrays]`
    fn struct_members(&self, of: &str, mut t: &'t [Token<'t>], members: &mut Vec<Member<'t>>) -> Answer<()> {
        while t.first().is_some_and(|t| t.any(&["highp", "mediump", "lowp", "const", "flat", "precise"])) {
            t = &t[1..];
        }
        let Some(kind) = t.first().map(|t| &*t.text).filter(|k| self.is_type(k)) else { return Ok(()) };
        t = &t[1..];
        let pointer = t.first().is_some_and(|t| t.is("*"));
        if pointer {
            t = &t[1..];
        }
        if t.first().is_some_and(|t| t.is("[")) {
            return fail(format!("array-typed struct member not supported: {of}"));
        }
        while let Some(name) = t.first() {
            if !name.name() {
                return fail(format!("unexpected token in struct member: {}", name.text));
            }
            let end = t.iter().skip(1).position(|t| t.is(",")).map_or(t.len(), |n| n + 1);
            members.push(Member { kind, pointer, array: join(&t[1..end]) });
            t = &t[(end + 1).min(t.len())..];
            if t.first().is_some_and(|t| t.is("*")) {
                return fail("second pointer declarator in one member list");
            }
        }
        Ok(())
    }

    /* ---- expressions */

    /// `(int)x`, which NVIDIA's compiler takes: the type and where `x` starts.
    fn scalar_cast(&self, at: usize) -> Option<(&'t str, usize)> {
        let (kind, value) = (self.at(at + 1), self.at(at + 3));
        let builtin = kind.name() && !kind.is("void") && BUILTIN_TYPES.contains(&&*kind.text);
        let operand = matches!(value.kind, Kind::Name | Kind::Number) || value.any(&["(", "-", "+", "!", "~"]);
        (self.at(at).is("(") && self.at(at + 2).is(")") && builtin && operand).then_some((&*kind.text, at + 3))
    }
    /// `([const] TYPE *)`: the type and where the value starts.
    fn pointer_cast(&self, at: usize) -> Answer<Option<(&'t str, usize)>> {
        let kind = at + 1 + usize::from(self.at(at + 1).is("const"));
        if !self.at(at).is("(") || !self.is_type(&self.at(kind).text) || !self.at(kind + 1).is("*") {
            return Ok(None);
        }
        match &*self.at(kind + 2).text {
            "*" => fail("pointer to pointer cast"),
            ")" => Ok(Some((&self.at(kind).text, kind + 3))),
            _ => Ok(None),
        }
    }

    /// Everything from `at` that binds at least as strongly as `least`.
    fn expression(&mut self, at: &mut usize, least: u8) -> Answer<Value<'t>> {
        let mut left = self.unary(at)?;
        loop {
            let sign = self.at(*at);
            let (strength, from_right) = operator(&sign.text);
            if sign.kind != Kind::Sign || strength == 0 || strength < least {
                return Ok(left);
            }
            let (o, space) = (&*sign.text, &*sign.space);
            *at += 1;
            if o == "?" {
                let yes = self.expression(at, 2)?;
                let colon = self.next(at);
                if !colon.is(":") {
                    return fail("ternary without ':'");
                }
                let no = self.expression(at, 3)?;
                left = Value { text: format!("{}{space}?{}{}:{}", left.text, yes.text, colon.space, no.text), pointer: yes.pointer.or(no.pointer) };
                continue;
            }
            let right = self.expression(at, strength + u8::from(!from_right))?;
            let (l, r) = (&left.text, &right.text);
            left = match (o, left.pointer, right.pointer) {
                (_, None, None) => Value::plain(format!("{l}{space}{o}{r}")),
                ("+" | "-", Some(kind), None) => Value { text: format!("{space}({l} {o} uint64_t({r}) * {}ul)", self.stride(kind)?), pointer: left.pointer },
                ("+", None, Some(kind)) => Value { text: format!("{space}({r} + uint64_t({l}) * {}ul)", self.stride(kind)?), pointer: right.pointer },
                ("-", Some(kind), Some(_)) => Value::plain(format!("{space}int64_t(({l} - {r}) / {}ul)", self.stride(kind)?)),
                ("+=" | "-=", Some(kind), _) => Value { text: format!("{l}{space}{o} uint64_t({r}) * {}ul", self.stride(kind)?), pointer: left.pointer },
                ("=", Some(_), _) => Value { text: format!("{l}{space}= uint64_t({r})"), pointer: left.pointer },
                ("==" | "!=" | "<" | ">" | "<=" | ">=", ..) => Value::plain(format!("{l}{space}{o}{r}")),
                (",", ..) => Value { text: format!("{l}{space}{o}{r}"), pointer: right.pointer },
                _ => return fail(format!("unsupported operator on a pointer: {o}")),
            };
        }
    }

    fn unary(&mut self, at: &mut usize) -> Answer<Value<'t>> {
        let first = self.at(*at);
        let (o, space) = (&*first.text, &*first.space);
        if let Some((kind, value)) = self.pointer_cast(*at)? {
            *at = value;
            let v = self.unary(at)?;
            self.has_pointers = true;
            return Ok(Value { text: format!("{space}uint64_t({})", v.text), pointer: Some(kind) });
        }
        if let Some((kind, value)) = self.scalar_cast(*at) {
            *at = value;
            return Ok(Value::plain(format!("{space}{kind}({})", self.unary(at)?.text)));
        }
        if first.kind != Kind::Sign {
            let v = self.primary(at)?;
            return self.postfix(at, v);
        }
        match o {
            "*" => {
                *at += 1;
                let v = self.unary(at)?;
                let Some(kind) = v.pointer else { return fail("dereference of a non-pointer") };
                self.postfix(at, Value::plain(format!("{space}fgo_ref_{kind}({}).v", v.text)))
            }
            "&" => fail("address-of operator"),
            "++" | "--" => {
                *at += 1;
                let v = self.unary(at)?;
                Ok(match v.pointer {
                    Some(kind) => Value { text: format!("{space}({} {}= {}ul)", v.text, &o[..1], self.stride(kind)?), pointer: v.pointer },
                    None => Value::plain(format!("{space}{o}{}", v.text)),
                })
            }
            "-" | "+" | "!" | "~" => {
                *at += 1;
                let v = self.unary(at)?;
                if v.pointer.is_some() {
                    return fail(format!("unary {o} on a pointer"));
                }
                Ok(Value::plain(format!("{space}{o}{}", v.text)))
            }
            _ => {
                let v = self.primary(at)?;
                self.postfix(at, v)
            }
        }
    }

    /// From a `(`. `atomic`: a first argument that is a pointer stands for what it points to.
    fn arguments(&mut self, at: &mut usize, atomic: bool) -> Answer<String> {
        let mut text = format!("{}(", self.next(at).space);
        if self.at(*at).is(")") {
            return Ok(text + &self.next(at).space + ")");
        }
        let mut first = atomic;
        loop {
            let v = self.expression(at, 2)?;
            match v.pointer {
                Some(kind) if first => text += &format!("fgo_ref_{kind}({}).v", v.text),
                _ => text += &v.text,
            }
            first = false;
            match &*self.at(*at).text {
                "," => text = text + &self.next(at).space + ",",
                ")" => return Ok(text + &self.next(at).space + ")"),
                _ => return fail(format!("call arguments: expected ')' near '{}'", self.context(*at))),
            }
        }
    }

    fn primary(&mut self, at: &mut usize) -> Answer<Value<'t>> {
        let first = self.at(*at);
        let (name, space) = (&*first.text, &*first.space);
        if first.is("(") {
            *at += 1;
            let inside = self.expression(at, 1)?;
            if !self.at(*at).is(")") {
                return fail("expected ')'");
            }
            return Ok(Value { text: format!("{space}({}{})", inside.text, self.next(at).space), pointer: inside.pointer });
        }
        if first.kind == Kind::Number {
            *at += 1;
            return Ok(Value::plain(format!("{space}{name}")));
        }
        if first.kind != Kind::Name {
            return fail(format!("unexpected token in expression: '{name}' in '{}'", self.context(*at)));
        }
        *at += 1;
        let call = self.at(*at).is("(");
        match name {
            "packPtr" if call => {
                self.has_pointers = true;
                return Ok(Value { text: format!("{space}packUint2x32{}", self.arguments(at, false)?), pointer: Some("void") });
            }
            "unpackPtr" if call => return Ok(Value::plain(format!("{space}unpackUint2x32{}", self.arguments(at, false)?))),
            "atomicAdd" if call && self.emulate_float_atomics => {
                if let Some(v) = self.emulated_add(at, space)? {
                    return Ok(v);
                }
            }
            _ if self.is_type(name) && self.at(*at).is("[") => {
                /* TYPE[N](...) */
                let mut text = format!("{space}{name}");
                while self.at(*at).is("[") {
                    let end = (closing(self.t, *at + 1, "[", "]") + 1).min(self.t.len());
                    text += &join(&self.t[*at..end]);
                    *at = end;
                }
                if !self.at(*at).is("(") {
                    return fail("array type without constructor");
                }
                return Ok(Value::plain(text + &self.arguments(at, false)?));
            }
            _ => {}
        }
        if call {
            let text = format!("{space}{name}{}", self.arguments(at, name.starts_with("atomic"))?);
            return Ok(Value { text, pointer: self.functions.get(name).copied() });
        }
        Ok(Value { text: format!("{space}{name}"), pointer: self.variables.get(name).copied() })
    }

    /// `atomicAdd(float pointer, value)` as a call of the loop in `lower`, which returns the previous value as well.
    fn emulated_add(&mut self, at: &mut usize, space: &str) -> Answer<Option<Value<'t>>> {
        let mut here = *at;
        let open = self.next(&mut here);
        let to = self.expression(&mut here, 2)?;
        if to.pointer != Some("float") || !self.at(here).is(",") {
            return Ok(None);
        }
        let comma = self.next(&mut here);
        let value = self.expression(&mut here, 2)?;
        let close = self.next(&mut here);
        if !close.is(")") {
            return fail("atomicAdd: expected ')'");
        }
        *at = here;
        self.pointees.insert("uint");
        self.emulated = true;
        Ok(Some(Value::plain(format!("{space}fgo_atomic_add_f32{}({}{},{}{})", open.space, to.text, comma.space, value.text, close.space))))
    }

    fn postfix(&mut self, at: &mut usize, mut v: Value<'t>) -> Answer<Value<'t>> {
        loop {
            let sign = self.at(*at);
            let (o, space) = (&*sign.text, &*sign.space);
            match o {
                "[" => {
                    *at += 1;
                    let index = self.expression(at, 1)?;
                    let close = self.next(at);
                    if !close.is("]") {
                        return fail("expected ']'");
                    }
                    v = Value::plain(match v.pointer {
                        Some(kind) => format!("{space}fgo_ref_{kind}({} + uint64_t({}) * {}ul).v", v.text, index.text, self.stride(kind)?),
                        None => format!("{}{space}[{}{}]", v.text, index.text, close.space),
                    });
                }
                "." => {
                    *at += 1;
                    let member = self.next(at);
                    if !member.name() {
                        return fail("member name expected");
                    }
                    let name = &*member.text;
                    if self.at(*at).is("(") {
                        /* .length() */
                        let arguments = self.arguments(at, false)?;
                        v = Value::plain(format!("{}{space}.{}{name}{arguments}", v.text, member.space));
                        continue;
                    }
                    if v.pointer.is_some() {
                        return fail("'.' applied to a pointer");
                    }
                    v = Value { text: format!("{}{space}.{}{name}", v.text, member.space), pointer: self.members.get(name).copied() };
                }
                "->" => {
                    *at += 1;
                    let Some(kind) = v.pointer else { return fail("'->' on a non-pointer") };
                    let member = self.next(at);
                    if !member.name() {
                        return fail("member name expected after ->");
                    }
                    let name = &*member.text;
                    v = Value { text: format!("{space}fgo_ref_{kind}({}).v.{name}", v.text), pointer: self.members.get(name).copied() };
                }
                "++" | "--" => {
                    *at += 1;
                    match v.pointer {
                        Some(kind) => {
                            let (step, back) = (&o[..1], if o == "++" { "-" } else { "+" });
                            let stride = self.stride(kind)?;
                            v.text = format!("{space}(({} {step}= {stride}ul) {back} {stride}ul)", v.text);
                        }
                        None => v.text = v.text + space + o,
                    }
                }
                _ => return Ok(v),
            }
        }
    }

    /* ---- statements */

    fn run(&mut self) -> Answer<String> {
        let t = self.t;
        let mut out = Output::default();
        /* the open braces: of a struct or a block with the struct's name ("" for a block), or another */
        let mut braces: Vec<Option<&'t str>> = Vec::new();
        let mut at = 0;
        while at < t.len() {
            let token = &t[at];
            if token.kind == Kind::Directive {
                out.push(&[&token.space, &token.text]);
                at += 1;
                continue;
            }
            if token.is("{") {
                let named = at >= 2 && t[at - 1].name();
                braces.push(match &*self.at(at.wrapping_sub(2)).text {
                    "struct" if named => Some(&t[at - 1].text),
                    "uniform" | "buffer" | "in" | "out" if named => Some(""),
                    _ => None,
                });
                out.push(&[&token.space, "{"]);
                at += 1;
                continue;
            }
            if token.is("}") {
                out.push(&[&token.space, "}"]);
                at += 1;
                if let Some(name) = braces.pop().flatten().filter(|name| self.pointees.contains(name)) {
                    if !self.at(at).is(";") {
                        return fail(format!("struct {name} definition not closed by ';'"));
                    }
                    let reference = self.reference(name)?;
                    out.push(&[&t[at].space, ";\n", &reference]);
                    at += 1;
                }
                continue;
            }
            if self.declaration(&mut at, braces.last().copied().flatten(), &mut out)? {
                continue;
            }
            /* a declaration of another type hides a pointer of the same name */
            if token.name() && self.is_type(&token.text) {
                let declared = self.at(at + 1);
                if declared.name() && declared.text != token.text {
                    self.variables.remove(&*declared.text);
                }
            }
            if self.pointer_expression(&mut at, &mut out)? {
                let before = if at > 0 { &t[at - 1] } else { &NOTHING };
                let mut least = 2;
                if before.kind == Kind::Sign && operator(&before.text).0 >= 4 {
                    least = operator(&before.text).0 + 1;
                }
                let v = self.expression(&mut at, least)?;
                if before.any(&["+", "-"]) && v.pointer.is_some() {
                    return fail(format!("pointer as right operand of '{}' in '{}'", before.text, self.context(at)));
                }
                out.push(&[&v.text]);
                continue;
            }
            out.push(&[&token.space, &token.text]);
            at += 1;
        }
        Ok(out.text)
    }

    /// `[const] TYPE * name`, as a variable, a member (`body`: of a struct with that name, or a block), a function or a
    /// parameter: declared as an address.
    fn declaration(&mut self, at: &mut usize, body: Option<&str>, out: &mut Output) -> Answer<bool> {
        let start = *at;
        let first = self.at(start);
        let kind = start + usize::from(first.is("const"));
        if kind + 2 >= self.t.len() || !self.is_type(&self.at(kind).text) || !self.at(kind + 1).is("*") || !self.at(kind + 2).name() {
            return Ok(false);
        }
        let before = if start > 0 { self.at(start - 1) } else { &NOTHING };
        let parameter = before.is("(");
        if before.is(".") {
            return fail("pointer declaration after '.'");
        }
        let (pointee, name) = (&*self.at(kind).text, self.at(kind + 2));
        /* the space of the first token, or of the type when a "const" had none */
        let space = if first.is("const") && !first.space.is_empty() { &first.space } else { &self.at(kind).space };
        self.has_pointers = true;
        out.push(&[space, "uint64_t"]);
        out.push(&[&name.space, &name.text]);
        *at = kind + 3;
        let name = &*name.text;
        if parameter {
            self.variables.insert(name, pointee);
        } else if self.at(*at).is("(") {
            self.functions.insert(name, pointee);
        } else {
            if body.is_some() {
                self.members.insert(name, pointee);
            }
            if body.is_none_or(str::is_empty) {
                self.variables.insert(name, pointee);
            }
            if self.at(*at).is(",") && self.at(*at + 1).is("*") {
                return fail("second pointer declarator");
            }
        }
        Ok(true)
    }

    /// Whether an expression that may have a pointer in it starts here. One that started earlier (`a.b.pointer`) is taken
    /// back from the output.
    fn pointer_expression(&mut self, at: &mut usize, out: &mut Output) -> Answer<bool> {
        let t = self.t;
        let token = &t[*at];
        if self.pointer_cast(*at)?.is_some() || self.scalar_cast(*at).is_some() {
            return Ok(true);
        }
        let before = at.checked_sub(1).map(|b| &t[b]);
        let next = self.at(*at + 1);
        if token.name() {
            let name = &*token.text;
            let member = before.is_some_and(|b| b.is("."));
            if name == "packPtr" || (name.starts_with("atomic") && next.is("(") && self.has_pointers) {
                return Ok(true);
            }
            if self.variables.contains_key(name) && !member && !before.is_some_and(|b| self.is_type(&b.text)) {
                return Ok(true);
            }
            if member && self.members.contains_key(name) {
                let start = self.chain_start(*at - 1)?;
                (start..*at).for_each(|_| out.pop());
                *at = start;
                return Ok(true);
            }
            return Ok(false);
        }
        Ok(match &*token.text {
            "*" => before.is_some_and(|b| {
                let sign = operator(&b.text).0 != 0 || b.any(&["(", "[", ";", "{", "}", ":", "?"]);
                (b.kind == Kind::Sign && sign) || (b.name() && b.is("return"))
            }),
            "++" | "--" => next.name() && self.variables.contains_key(&*next.text),
            _ => false,
        })
    }
    /// Where `a.b[c].` starts, from its last dot.
    fn chain_start(&self, mut dot: usize) -> Answer<usize> {
        let t = self.t;
        while dot > 0 {
            let mut start = dot - 1;
            if t[start].is("]") {
                let mut depth = 0;
                loop {
                    depth += i32::from(t[start].is("]")) - i32::from(t[start].is("["));
                    if start == 0 {
                        return fail("unbalanced brackets before member");
                    }
                    start -= 1;
                    if depth == 0 {
                        break;
                    }
                }
                if !t[start].name() {
                    return fail("member chain start");
                }
            } else if !t[start].name() {
                return fail("unsupported member chain before pointer member");
            }
            if start == 0 || !t[start - 1].is(".") {
                return Ok(start);
            }
            dot = start - 1;
        }
        Ok(dot)
    }
}
