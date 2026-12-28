//! LOCK and memory XCHG instructions: their memory accesses become one bracket of the runtime (`fgo_lift_atomic_begin`).
//! The Rust version of `scripts/boot-thread-prepare.py`; a form it does not know stops the game at that instruction
//! instead of running without the lock.
use crate::Result;

const LOCK: &str = "  { const void *av[] = {0}; callother(s, \"LOCK\", 0, 0, 0, av); }";
const UNLOCK: &str = "  { const void *av[] = {0}; callother(s, \"UNLOCK\", 0, 0, 0, av); }";

struct Access {
    kind: &'static str,
    bits: u32,
    start: usize,
    args: Vec<(usize, usize)>,
    end: usize,
}

fn word(c: u8) -> bool {
    c.is_ascii_alphanumeric() || c == b'_'
}

/// The argument spans of a call whose '(' ends at `start`, and the end of the call.
fn arguments(text: &str, start: usize) -> Result<(Vec<(usize, usize)>, usize)> {
    let (mut depth, mut parts, mut mark) = (1, Vec::new(), start);
    for (i, c) in text.bytes().enumerate().skip(start) {
        match c {
            b'\n' | b'\r' | b';' | b'{' | b'}' | b'"' | b'\'' => return Err("unexpected text in a memory operand".into()),
            b'(' => depth += 1,
            b')' => {
                depth -= 1;
                if depth == 0 {
                    parts.push((mark, i));
                    return Ok((parts, i + 1));
                }
            }
            b',' if depth == 1 => {
                parts.push((mark, i));
                mark = i + 1;
            }
            _ => {}
        }
    }
    Err("unbalanced memory operand".into())
}

fn access_at(text: &str, i: usize) -> Option<(&'static str, u32, usize)> {
    let t = &text.as_bytes()[i..];
    if i > 0 && word(text.as_bytes()[i - 1]) {
        return None;
    }
    let kind = ["LD", "GR", "ST", "GW"].into_iter().find(|k| t.starts_with(k.as_bytes()))?;
    let digits = t[2..].iter().take_while(|c| c.is_ascii_digit()).count();
    let bits: u32 = text[i + 2..i + 2 + digits].parse().ok()?;
    (matches!(bits, 8 | 16 | 32 | 64 | 128) && t.get(2 + digits) == Some(&b'(')).then_some((kind, bits, i + 3 + digits))
}

fn accesses(text: &str) -> Result<Vec<Access>> {
    let mut all = Vec::new();
    for i in 0..text.len() {
        if !matches!(text.as_bytes()[i], b'L' | b'G' | b'S') {
            continue;
        }
        let Some((kind, bits, open)) = access_at(text, i) else { continue };
        let (args, end) = arguments(text, open)?;
        if args.len() != if kind == "ST" { 2 } else { 1 } {
            return Err("unexpected number of memory operands".into());
        }
        all.push(Access { kind, bits, start: i, args, end });
    }
    Ok(all)
}

/// `GW64(address) = value;` -> `ST64(address, value);`
fn globals(text: &str) -> Result<String> {
    let mut out = String::with_capacity(text.len());
    for line in text.split_inclusive('\n') {
        let body = line.trim_start_matches([' ', '\t']);
        let indent = line.len() - body.len();
        match access_at(line, indent) {
            Some(("GW", bits, open)) => {
                let (args, end) = arguments(line, open)?;
                let value = line[end..].trim_end().strip_prefix(" = ").and_then(|v| v.strip_suffix(';')).ok_or("unexpected write to a global")?;
                out.push_str(&format!("{}ST{bits}({}, {value});\n", &line[..indent], &line[args[0].0..args[0].1]));
            }
            _ => out.push_str(line),
        }
    }
    if out.contains("GW") { Err("a write to a global was left".into()) } else { Ok(out) }
}

/// Width of a memory XCHG (opcodes 86 and 87), 0 for anything else.
pub fn xchg_width(code: &[u8]) -> u32 {
    let (mut at, mut small, mut rex) = (0, false, 0);
    while let Some(&b) = code.get(at) {
        match b {
            0x66 | 0x67 | 0xf0 | 0xf2 | 0xf3 | 0x2e | 0x36 | 0x3e | 0x26 | 0x64 | 0x65 => {
                small |= b == 0x66;
                rex = 0;
            }
            0x40..=0x4f => rex = b,
            _ => break,
        }
        at += 1;
    }
    match (code.get(at), code.get(at + 1)) {
        (Some(0x86 | 0x87), Some(m)) if m >> 6 == 3 => 0,
        (Some(0x86), Some(_)) => 1,
        (Some(0x87), Some(_)) => if rex & 8 != 0 { 8 } else if small { 2 } else { 4 },
        _ => 0,
    }
}

fn first_label_end(block: &str) -> usize {
    block.find(": ;").map_or(0, |i| i + 3)
}

fn without_locks(block: &str) -> String {
    block.replace(LOCK, "").replace(UNLOCK, "")
}

fn unavailable(block: &str, rva: u32, reason: &str, width: u32) -> String {
    let at = first_label_end(block);
    let marker = format!("\n  fgo_lift_atomic_begin(s,0,{width},0x{rva:x},3); /* unsupported: {reason} */");
    without_locks(&format!("{}{marker}{}", &block[..at], &block[at..]))
}

/// The text of one instruction (its first label included), with its memory accesses in their final form.
pub fn lower(block: String, rva: u32, base: u64, code: &[u8]) -> Result<String> {
    let block = if block.contains("GW") { globals(&block)? } else { block };
    let implicit = xchg_width(code);
    let locked = block.contains("\"LOCK\"") || block.contains("\"UNLOCK\"");
    if !locked && implicit == 0 {
        return Ok(block);
    }
    let open = block.find(LOCK);
    let close = block.find(UNLOCK);
    if locked && !(open.is_some() && close.is_some() && open < close && block.matches("LOCK\"").count() == 2) {
        return Ok(unavailable(&block, rva, "unexpected-bracket", 0));
    }
    let ops = accesses(&block)?;
    let Some(first) = ops.first().filter(|a| a.kind == "LD" || a.kind == "GR") else {
        return Ok(unavailable(&block, rva, "no-initial-load", 0));
    };
    let width = first.bits / 8;
    if implicit != 0 && implicit != width {
        return Ok(unavailable(&block, rva, "opcode-width-mismatch", width));
    }
    if ops.iter().any(|a| a.bits == 128) {
        return Ok(unavailable(&block, rva, "128-bit-transaction-unproved", 16));
    }
    let squeezed = |a: &Access| block[a.args[0].0..a.args[0].1].split_whitespace().collect::<String>();
    let address = squeezed(first);
    if ops.iter().any(|a| squeezed(a) != address || a.bits / 8 != width) {
        return Ok(unavailable(&block, rva, "multiple-addresses-or-widths-unproved", width));
    }
    if let (Some(open), Some(close)) = (open, close)
        && (first.start < open + LOCK.len() || ops.last().is_some_and(|a| a.end > close))
    {
        return Ok(unavailable(&block, rva, "operand-outside-bracket", width));
    }
    if ["DCALL(", "CALL_IND(", "IMPORT_CALL(", "GL_CALL("].iter().any(|c| block.contains(c)) {
        return Ok(unavailable(&block, rva, "call-inside-atomic-instruction", width));
    }
    let (captured, live) = (format!("lift_atomic_addr_{rva:x}"), format!("lift_atomic_live_{rva:x}"));
    let mut spans: Vec<_> = ops.iter().map(|a| a.args[0]).collect();
    spans.sort_unstable();
    if spans.windows(2).any(|w| w[1].0 < w[0].1) {
        return Ok(unavailable(&block, rva, "overlapping-address-expression-unproved", width));
    }
    let original = block[first.args[0].0..first.args[0].1].to_string();
    let mut text = block.clone();
    for &(from, to) in spans.iter().rev() {
        text.replace_range(from..to, &captured);
    }
    let release = format!("if ({live}) {{ fgo_lift_atomic_end(s); {live}=0; }}");
    let mut text = text.replace(UNLOCK, &format!("  {release}")).replace(LOCK, "");
    let access = accesses(&text)?[0].start;
    let statement = text[..access].rfind('\n').map_or(0, |i| i + 1);
    let kind = if implicit != 0 { 2 } else { 1 };
    text.insert_str(statement, &format!("  {captured}=(u64)({original});\n  fgo_lift_atomic_begin(s,{captured},{width},0x{rva:x},{kind}); {live}=1;\n"));
    text.insert_str(first_label_end(&text), &format!("\n  u64 {captured}=0; int {live}=0;"));
    // every way out of the instruction leaves the bracket
    let own = format!("L_{:x}", base + rva as u64);
    let mut out = String::with_capacity(text.len() + 128);
    let mut rest = text.as_str();
    while let Some(i) = rest.find("goto L_") {
        let end = i + rest[i..].find(';').ok_or("unexpected jump")? + 1;
        let label = &rest[i + 5..end - 1];
        out.push_str(&rest[..i]);
        if label.strip_prefix(&own).is_some_and(|t| t.is_empty() || t.starts_with('_')) {
            out.push_str(&rest[i..end]);
        } else {
            out.push_str(&format!("{{ {release} {} }}", &rest[i..end]));
        }
        rest = &rest[end..];
    }
    out.push_str(rest);
    let out = out.replace("return;", &format!("{{ {release} return; }}"));
    Ok(format!("{}\n  {release}\n", out.trim_end()))
}
