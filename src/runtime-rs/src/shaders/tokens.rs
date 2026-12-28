//! GLSL text as tokens. Every token keeps the space in front of it, so that joining them gives the text back (without its
//! line comments).
use std::borrow::Cow;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Name,
    Number,
    Sign,
    /// A whole `#...` line.
    Directive,
}
#[derive(Clone, Debug)]
pub struct Token<'a> {
    pub kind: Kind,
    pub text: Cow<'a, str>,
    pub space: Cow<'a, str>,
}
impl<'a> Token<'a> {
    pub fn new(kind: Kind, text: impl Into<Cow<'a, str>>, space: impl Into<Cow<'a, str>>) -> Self {
        Self { kind, text: text.into(), space: space.into() }
    }
    pub fn is(&self, text: &str) -> bool {
        self.text == text
    }
    pub fn any(&self, texts: &[&str]) -> bool {
        texts.contains(&&*self.text)
    }
    pub fn name(&self) -> bool {
        self.kind == Kind::Name
    }
    /// The same token with another text.
    pub fn with(&self, text: impl Into<Cow<'a, str>>) -> Self {
        Self { kind: self.kind, text: text.into(), space: self.space.clone() }
    }
    pub fn write(&self, out: &mut String) {
        out.push_str(&self.space);
        out.push_str(&self.text);
    }
}
/// What stands before the first token and after the last one.
pub const NOTHING: Token<'static> = Token { kind: Kind::Sign, text: Cow::Borrowed(""), space: Cow::Borrowed("") };

pub fn name_start(c: u8) -> bool {
    c.is_ascii_alphabetic() || c == b'_'
}
fn name_char(c: u8) -> bool {
    c.is_ascii_alphanumeric() || c == b'_'
}
const SIGNS: [&str; 22] =
    ["<<=", ">>=", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "^^", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "->"];

pub fn tokenize(source: &str) -> Vec<Token<'_>> {
    let s = source.as_bytes();
    let find = |what: &str, from: usize| source.get(from..).and_then(|rest| rest.find(what)).map(|at| from + at);
    let mut out = Vec::with_capacity(s.len() / 4);
    let mut space: Cow<str> = "".into();
    let mut line_start = true;
    let mut at = 0;
    while at < s.len() {
        let c = s[at];
        if matches!(c, b' ' | b'\t' | b'\r' | b'\n' | 0x0c | 0x0b) {
            let end = s[at..].iter().position(|c| !matches!(c, b' ' | b'\t' | b'\r' | b'\n' | 0x0c | 0x0b)).map_or(s.len(), |n| at + n);
            line_start |= s[at..end].contains(&b'\n');
            space += &source[at..end];
            at = end;
            continue;
        }
        if s[at..].starts_with(b"//") {
            at = find("\n", at).unwrap_or(s.len());
            continue;
        }
        if s[at..].starts_with(b"/*") {
            space += " ";
            at = find("*/", at + 2).map_or(s.len(), |e| e + 2);
            continue;
        }
        let begin = at;
        let kind = if c == b'#' && line_start {
            at = find("\n", at).unwrap_or(s.len());
            /* continued lines */
            while at > begin && at < s.len() && s[at - 1] == b'\\' {
                at = find("\n", at + 1).unwrap_or(s.len());
            }
            Kind::Directive
        } else {
            line_start = false;
            let digit = |at: usize| s.get(at).is_some_and(u8::is_ascii_digit);
            if name_start(c) {
                at += s[at..].iter().take_while(|c| name_char(**c)).count();
                Kind::Name
            } else if digit(at) || (c == b'.' && digit(at + 1)) {
                let hex = c == b'0' && matches!(s.get(at + 1), Some(b'x' | b'X'));
                while at < s.len() {
                    let exponent = !hex && matches!(s[at], b'+' | b'-') && at > 0 && matches!(s[at - 1], b'e' | b'E');
                    if !(name_char(s[at]) || s[at] == b'.' || exponent) {
                        break;
                    }
                    at += 1;
                }
                Kind::Number
            } else {
                let sign = SIGNS.iter().find(|sign| s[at..].starts_with(sign.as_bytes()));
                at += sign.map_or_else(|| source[at..].chars().next().map_or(1, char::len_utf8), |sign| sign.len());
                Kind::Sign
            }
        };
        out.push(Token { kind, text: source[begin..at].into(), space: std::mem::take(&mut space) });
    }
    if !space.is_empty() {
        out.push(Token { kind: Kind::Sign, text: "".into(), space });
    }
    out
}

pub fn join(tokens: &[Token]) -> String {
    let mut out = String::with_capacity(tokens.iter().map(|t| t.space.len() + t.text.len()).sum());
    tokens.iter().for_each(|t| t.write(&mut out));
    out
}

/// The end of a bracketed part whose opening sign is just before `from`: the index of the closing one, or the end.
pub fn closing(tokens: &[Token], from: usize, open: &str, close: &str) -> usize {
    let mut depth = 1;
    for (k, t) in tokens.iter().enumerate().skip(from) {
        if t.is(open) {
            depth += 1;
        } else if t.is(close) {
            depth -= 1;
            if depth == 0 {
                return k;
            }
        }
    }
    tokens.len()
}

/// C's `strtoll(text, 0, 0)`: decimal, 0x or 0 octal, up to the first character that does not fit.
pub fn number(text: &str) -> i64 {
    let (radix, digits) = match text.as_bytes() {
        [b'0', b'x' | b'X', c, ..] if c.is_ascii_hexdigit() => (16, &text[2..]),
        [b'0', ..] => (8, text),
        _ => (10, text),
    };
    digits.chars().map_while(|c| c.to_digit(radix)).fold(0i64, |n, d| n.saturating_mul(radix.into()).saturating_add(d.into()))
}
