//! The measured hot functions, with their guest registers in host registers: `fp_<rva>`. The Rust version of
//! `scripts/recomp/promote_regs.py`, which explains why the result is exact; the same text.
use std::collections::{BTreeMap, BTreeSet, HashSet};
use std::sync::LazyLock;

use regex::{Captures, Regex};

use crate::Result;
use crate::image::Image;
use crate::lift::Lifter;
use crate::map::Map;

static REG: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\b(R8|R16|R32|R64|R128)\(0x([0-9a-fA-F]+)\)").unwrap());
static FLAG: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\b(FR|FW)\(0x([0-9a-fA-F]+)\)").unwrap());
static ANY: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\b(R8|R16|R32|R64|R128|FR|FW)\((0x[0-9a-fA-F]+\))?").unwrap());
static ASSIGNED: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^\s*=([^=]|$)").unwrap());
static ENTER: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^(\s*)LIFT_ENTER\((0x[0-9a-f]+)\);$").unwrap());
static RETURN: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\breturn;").unwrap());
static OPERATION: LazyLock<Regex> = LazyLock::new(|| Regex::new(r#"callother\(s, "([a-z0-9_]+)""#).unwrap());
static CALLOTHER: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"callother\(s,[^;]*;").unwrap());
static STILL: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\b(R8|R16|R32|R64|R128)\(|lr \+ 0x").unwrap());
static DCALL: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^(\s*)DCALL\(f_([0-9a-f]+), (0x[0-9a-f]+)\);(.*)$").unwrap());
static STATE: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"\bs\b").unwrap());

const INLINE: [&str; 8] = ["dpps", "blendps", "rsqrtps", "insertps", "maxps", "minps", "sqrtps", "pshufb"];
const SYNC: [&str; 7] = ["DCALL(", "CALL_IND(", "IMPORT_CALL(", "import_call(", "gl_call(", "unresolved_jump(", "callother("];

fn width(kind: &str) -> u32 {
    kind[1..].parse::<u32>().expect("register width") / 8
}

fn local_flag(off: u32) -> bool {
    matches!(off, 0x200 | 0x202 | 0x204 | 0x206 | 0x207 | 0x20b)
}

/// The register slot an access falls in: (offset, size).
fn unit(off: u32, width: u32) -> Option<(u32, u32)> {
    let (base, size) = if off >= 0x1200 { (off & !15, 16) } else { (off & !7, 8) };
    (off + width <= base + size).then_some((base, size))
}

fn number(c: &Captures) -> u32 {
    u32::from_str_radix(&c[2], 16).unwrap_or(u32::MAX - 64)
}

fn promote(rva: u32, body: &[&str], promoted: &BTreeSet<u32>) -> std::result::Result<String, String> {
    let text = body.join("\n");
    for bad in ["fgo_lift_atomic", "LIFT_ATOMIC_COMMIT", "lift_atomic_load(", "s->r", "s->eh"] {
        if text.contains(bad) {
            return Err(format!("uses {bad}"));
        }
    }
    if ANY.captures_iter(&text).any(|c| c.get(2).is_none()) {
        return Err("register access with a non-constant offset".into());
    }
    let (mut units, mut written) = (BTreeMap::new(), BTreeSet::new());
    for line in body {
        let registers = REG.captures_iter(line).map(|c| (number(&c), width(&c[1]), c.get(0).unwrap().end()));
        let flags = FLAG.captures_iter(line).filter(|c| !local_flag(number(c))).map(|c| (number(&c), 1, c.get(0).unwrap().end()));
        for (off, width, end) in registers.chain(flags) {
            let (base, size) = unit(off, width).ok_or_else(|| format!("access 0x{off:x}/{width} crosses a slot"))?;
            units.entry(base).or_insert(size);
            if ASSIGNED.is_match(&line[end..]) {
                written.insert(base);
            }
        }
    }
    let (mut layout, mut at) = (BTreeMap::new(), 0u32);
    for (&base, &size) in &units {
        at = (at + size - 1) & !(size - 1);
        layout.insert(base, at);
        at += size;
    }
    let bytes = ((at + 15) & !15).max(16);
    let local = |width: u32, off: u32| {
        let base = unit(off, width).expect("checked above").0;
        format!("(*(u{}_a *)(lr + 0x{:x}))", width * 8, layout[&base] + (off - base))
    };
    let registers = |line: &str| {
        let line = REG.replace_all(line, |c: &Captures| local(width(&c[1]), number(c)));
        FLAG.replace_all(&line, |c: &Captures| if local_flag(number(c)) { c[0].to_string() } else { local(1, number(c)) }).into_owned()
    };
    let load = units.iter().map(|(b, n)| format!("__builtin_memcpy(lr + 0x{:x}, s->r + 0x{b:x}, {n});", layout[b])).collect::<Vec<_>>().join(" ");
    let store = written.iter().map(|b| format!("__builtin_memcpy(s->r + 0x{b:x}, lr + 0x{:x}, {});", layout[b], units[b])).collect::<Vec<_>>().join(" ");
    let leave = |t: &str| RETURN.replace_all(t, |_: &Captures| format!("{{ {store} return; }}")).into_owned();
    // a return right after a call comes after the reload: the callee's results are in the processor state already
    let after = |t: &str| RETURN.replace_all(t, |_: &Captures| format!("{load} return;")).into_owned();
    let indent = |line: &str| line.len() - line.trim_start().len();
    let mut out = vec![format!("void fp_{rva:x}(cpu_t *s) {{")];
    let mut entered = false;
    for &line in body {
        if line.trim().starts_with("uint8_t u[") && !entered {
            out.push(line.to_string());
            out.push(format!("  alignas_lr u8 lr[{bytes}];"));
            continue;
        }
        if let Some(m) = ENTER.captures(line) {
            entered = true;
            out.push(format!("{}unsigned long long lift_sp0 = *(u64_a *)(s->r + 0x20); LIFT_FLAG_LOCALS LIFT_ATOMIC_LOCALS {load}", &m[1]));
            continue;
        }
        if line.trim_start().starts_with("lift_eh:") {
            out.push(line.replacen("lift_eh:", &format!("lift_eh: {load}"), 1));
            continue;
        }
        let shown = || line.trim().chars().take(80).collect::<String>();
        let line_ = registers(line);
        if line_.contains("callother(") {
            let inline = OPERATION.captures(&line_).is_some_and(|m| INLINE.contains(&&m[1]));
            if inline && line_.matches("callother(").count() == 1 {
                out.push(leave(&line_));
            } else {
                out.push(leave(&CALLOTHER.replace_all(&line_, |m: &Captures| format!("{{ {store} {} {load} }}", &m[0]))));
            }
            continue;
        }
        let at = indent(&line_);
        if SYNC.iter().any(|c| line_.contains(c)) {
            if STILL.is_match(&line_) {
                return Err(format!("a call statement that also writes registers: {}", shown()));
            }
            out.push(match DCALL.captures(&line_) {
                Some(m) if u32::from_str_radix(&m[2], 16).is_ok_and(|r| promoted.contains(&r)) => format!(
                    "{}{{ {store} if (__builtin_expect(lift_calls_noted, 0)) DCALL(f_{1}, {2}); else DCALL(fp_{1}, {2}); {load} }}{3}",
                    &m[1], &m[2], &m[3], after(&m[4])
                ),
                _ => format!("{}{{ {store} {} {load} }}", &line_[..at], after(&line_[at..])),
            });
            continue;
        }
        if ["SDIV(", "SREM(", "UDIV(", "UREM("].iter().any(|d| line_.contains(d)) {
            out.push(leave(&format!("{}{{ {store} {} }}", &line_[..at], &line_[at..])));
        } else if STATE.is_match(&line_) {
            return Err(format!("unknown use of s: {}", shown()));
        } else {
            out.push(leave(&line_));
        }
    }
    if !entered {
        return Err("no LIFT_ENTER".into());
    }
    out.push("}".into());
    Ok(out.join("\n"))
}

/// `promoted.c`: every promoted function of the map.
pub fn file(image: &Image, map: &Map) -> Result<String> {
    let lifter = Lifter::new(image, map)?;
    let promoted: BTreeSet<u32> = map.promoted.iter().copied().collect();
    let mut texts = BTreeMap::new();
    for f in map.sets.iter().flat_map(|s| s.chunks.iter().flatten()).filter(|f| promoted.contains(&f.rva)) {
        texts.insert(f.rva, lifter.function(f, &mut HashSet::new())?);
    }
    if texts.len() != promoted.len() {
        return Err("a promoted function is not in the map".into());
    }
    let mut out = String::from("/* GENERATED by scripts/recomp/promote_regs.py from the private translation: do not commit. */\n#include \"lift_rt.h\"\n#include \"lift_funcs.h\"\n#define alignas_lr __attribute__((aligned(16)))\n");
    promoted.iter().for_each(|r| out.push_str(&format!("void fp_{r:x}(cpu_t *s);\n")));
    out.push_str("struct fgo_promoted_entry { unsigned rva; void (*fn)(cpu_t *); };\nconst struct fgo_promoted_entry fgo_promoted_table[] = {\n");
    promoted.iter().for_each(|r| out.push_str(&format!("  {{0x{r:x}, fp_{r:x}}},\n")));
    out.push_str(&format!("  {{0, 0}}\n}};\nconst unsigned fgo_promoted_count = {};\n\n", promoted.len()));
    for (rva, text) in &texts {
        let lines: Vec<&str> = text.lines().skip(1).take_while(|l| *l != "}").collect();
        out.push_str(&promote(*rva, &lines, &promoted).map_err(|e| format!("promoted function 0x{rva:x}: {e}"))?);
        out.push_str("\n\n");
    }
    Ok(out)
}
