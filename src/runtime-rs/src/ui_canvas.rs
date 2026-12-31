//! The small software canvas of the overlay and the front end (contract: `src/runtime/overlay/ui_canvas.h`): premultiplied
//! RGBA8 pixels, shapes by coverage, and text from a subset of GNU Unifont at any size.
use std::{borrow::Cow, sync::LazyLock};

pub const LEFT: u8 = 1;
pub const RIGHT: u8 = 2;
pub const ELLIPSIS: &str = "\u{2026}";

/// A premultiplied colour from straight r, g, b and alpha (0..255).
pub fn rgba(r: u32, g: u32, b: u32, a: u32) -> u32 {
    let a = a.min(255);
    let [r, g, b] = [r, g, b].map(|v| v.min(255) * a / 255);
    r | g << 8 | b << 16 | a << 24
}
/// Source-over of a premultiplied colour scaled by a coverage 0..255.
fn blend(pixel: &mut u32, color: u32, coverage: u32) {
    if coverage == 0 {
        return;
    }
    let mut s = color.to_le_bytes().map(u32::from);
    if coverage < 255 {
        s = s.map(|v| v * coverage / 255);
    }
    if s[3] == 255 {
        *pixel = u32::from_le_bytes(s.map(|v| v as u8));
        return;
    }
    let rest = 255 - s[3];
    let under = pixel.to_le_bytes();
    *pixel = u32::from_le_bytes(std::array::from_fn(|i| (s[i] + (u32::from(under[i]) * rest + 127) / 255).min(255) as u8));
}
fn covered(share: f32) -> u32 {
    (share.clamp(0.0, 1.0) * 255.0 + 0.5) as u32
}
/// The share of the pixel at (px, py) inside a rounded rectangle: 1 inside, falling to 0 over one pixel at the border.
fn round_cover(px: f32, py: f32, [x0, y0, x1, y1]: [f32; 4], r: f32) -> f32 {
    let nearest = |p: f32, low: f32, high: f32| if p < low + r { low + r } else if p > high - r { high - r } else { p };
    let (dx, dy) = (px - nearest(px, x0, x1), py - nearest(py, y0, y1));
    if dx == 0.0 && dy == 0.0 {
        return ((px - x0).min(x1 - px).min((py - y0).min(y1 - py)) + 0.5).clamp(0.0, 1.0);
    }
    (r - (dx * dx + dy * dy).sqrt() + 0.5).clamp(0.0, 1.0)
}
#[derive(Clone, Copy)]
pub struct Rect {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
}
pub const fn rect(x: i32, y: i32, w: i32, h: i32) -> Rect {
    Rect { x, y, w, h }
}
impl Rect {
    fn edges(self) -> [f32; 4] {
        [self.x as f32, self.y as f32, (self.x + self.w) as f32, (self.y + self.h) as f32]
    }
    /// The square that holds a circle.
    fn around(cx: f32, cy: f32, r: f32) -> Self {
        let side = (2.0 * r + 3.0).ceil() as i32;
        rect((cx - r - 1.0).floor() as i32, (cy - r - 1.0).floor() as i32, side, side)
    }
}

pub struct Canvas<'a> {
    px: &'a mut [u32],
    pub w: i32,
    pub h: i32,
    stride: usize,
}
impl<'a> Canvas<'a> {
    /// `px` resized to the canvas and cleared.
    pub fn over(px: &'a mut Vec<u32>, w: i32, h: i32) -> Self {
        px.clear();
        px.resize(w.max(0) as usize * h.max(0) as usize, 0);
        Self { px, w, h, stride: w.max(0) as usize }
    }
    fn row(&mut self, y: i32, x: i32, w: i32) -> &mut [u32] {
        let at = y as usize * self.stride + x as usize;
        &mut self.px[at..at + w as usize]
    }
    /// Every pixel, whatever was there.
    pub fn clear(&mut self, color: u32) {
        for y in 0..self.h {
            let w = self.w;
            self.row(y, 0, w).fill(color);
        }
    }
    pub fn all(&self) -> Rect {
        rect(0, 0, self.w, self.h)
    }
    /// The part of `r` on the canvas; None when that is nothing.
    fn clip(&self, r: Rect) -> Option<Rect> {
        let end = |at: i32, size: i32, limit: i32| (i64::from(at) + i64::from(size)).min(limit.into()) as i32;
        let (x, y) = (r.x.max(0), r.y.max(0));
        let (w, h) = (end(r.x, r.w, self.w) - x, end(r.y, r.h, self.h) - y);
        (r.w > 0 && r.h > 0 && w > 0 && h > 0).then_some(rect(x, y, w, h))
    }
    /// Paints the pixels of `area` with the coverage (0..255) of `shape` at each pixel's centre.
    fn paint(&mut self, area: Rect, color: u32, shape: impl Fn(f32, f32) -> u32) {
        let Some(r) = self.clip(area) else { return };
        for y in r.y..r.y + r.h {
            for (x, pixel) in (r.x..).zip(self.row(y, r.x, r.w)) {
                blend(pixel, color, shape(x as f32 + 0.5, y as f32 + 0.5));
            }
        }
    }
    pub fn fill(&mut self, area: Rect, color: u32) {
        if color >> 24 == 255 {
            let Some(r) = self.clip(area) else { return };
            (r.y..r.y + r.h).for_each(|y| self.row(y, r.x, r.w).fill(color));
            return;
        }
        self.paint(area, color, |_, _| 255);
    }
    /// A premultiplied picture of rows of `w` pixels, at `light` of 256 of its colours.
    pub fn image(&mut self, x: i32, y: i32, w: i32, px: &[u32], light: u32) {
        if w <= 0 {
            return;
        }
        let Some(r) = self.clip(rect(x, y, w, px.len() as i32 / w)) else { return };
        for at in r.y..r.y + r.h {
            let from = (at - y) as usize * w as usize + (r.x - x) as usize;
            for (pixel, &color) in self.row(at, r.x, r.w).iter_mut().zip(&px[from..]) {
                let dim = |two: u32| (two * light >> 8) & 0x00ff_00ff;
                let color = dim(color & 0x00ff_00ff) | (dim(color >> 8 & 0xff) | color >> 8 & 0x00ff_0000) << 8;
                match color >> 24 {
                    255 => *pixel = color,
                    0 => {}
                    _ => blend(pixel, color, 255),
                }
            }
        }
    }
    pub fn round(&mut self, area: Rect, radius: f32, color: u32) {
        if radius < 0.5 {
            return self.fill(area, color);
        }
        let radius = radius.min(area.w as f32 * 0.5).min(area.h as f32 * 0.5);
        let edges @ [x0, y0, x1, y1] = area.edges();
        self.paint(area, color, |px, py| {
            let corner_row = py < y0 + radius || py > y1 - radius;
            if !corner_row && px > x0 + 1.0 && px < x1 - 1.0 { 255 } else { covered(round_cover(px, py, edges, radius)) }
        });
    }
    pub fn frame(&mut self, area: Rect, radius: f32, thickness: f32, color: u32) {
        let radius = radius.min(area.w as f32 * 0.5).min(area.h as f32 * 0.5);
        let inside = (radius - thickness).max(0.0);
        let edges @ [x0, y0, x1, y1] = area.edges();
        let inner = [x0 + thickness, y0 + thickness, x1 - thickness, y1 - thickness];
        /* the middle has nothing of it: only the four sides are gone through */
        let side = (radius.max(thickness).ceil() as i32 + 2).min(area.h / 2);
        let wide = (thickness.ceil() as i32 + 2).min(area.w / 2);
        let Rect { x, y, w, h } = area;
        for part in [rect(x, y, w, side), rect(x, y + h - side, w, side), rect(x, y + side, wide, h - 2 * side), rect(x + w - wide, y + side, wide, h - 2 * side)] {
            self.paint(part, color, |px, py| covered(round_cover(px, py, edges, radius) - round_cover(px, py, inner, inside)));
        }
    }
    /// A shape that depends on the distance from its centre alone.
    fn radial(&mut self, cx: f32, cy: f32, r: f32, color: u32, shape: impl Fn(f32) -> u32) {
        if r > 0.0 {
            self.paint(Rect::around(cx, cy, r), color, |px, py| {
                let (dx, dy) = (px - cx, py - cy);
                shape((dx * dx + dy * dy).sqrt())
            });
        }
    }
    pub fn ring(&mut self, cx: f32, cy: f32, r: f32, thickness: f32, color: u32) {
        self.radial(cx, cy, r, color, |d| covered((r - d).min(d - (r - thickness)) + 0.5));
    }
    pub fn disc(&mut self, cx: f32, cy: f32, r: f32, color: u32) {
        self.radial(cx, cy, r, color, |d| covered(r - d + 0.5));
    }
    /// A soft round light: `color` (its alpha is the peak) fading to nothing at `radius`.
    pub fn glow(&mut self, cx: f32, cy: f32, radius: f32, color: u32) {
        let inverse = 1.0 / radius;
        self.radial(cx, cy, radius, color, |d| {
            let f = 1.0 - d * inverse;
            if f <= 0.0 { 0 } else { covered(f * f) }
        });
    }
    /// A straight segment.
    pub fn line(&mut self, [x0, y0]: [f32; 2], [x1, y1]: [f32; 2], thickness: f32, color: u32) {
        if thickness <= 0.0 {
            return;
        }
        let half = thickness * 0.5;
        let pad = half + 1.0;
        let side = |a: f32, b: f32| ((b - a).abs() + 2.0 * pad).ceil() as i32 + 1;
        let area = rect((x0.min(x1) - pad).floor() as i32, (y0.min(y1) - pad).floor() as i32, side(x0, x1), side(y0, y1));
        let (dx, dy) = (x1 - x0, y1 - y0);
        let length2 = dx * dx + dy * dy;
        self.paint(area, color, |px, py| {
            let along = if length2 > 0.0 { ((px - x0) * dx + (py - y0) * dy) / length2 } else { 0.0 }.clamp(0.0, 1.0);
            let (qx, qy) = (x0 + dx * along - px, y0 + dy * along - py);
            covered(half - (qx * qx + qy * qy).sqrt() + 0.5)
        });
    }
    /// Draws UTF-8 text; its advance in pixels.
    pub fn text(&mut self, font: &Font, x: i32, y: i32, text: impl AsRef<[u8]>, color: u32) -> i32 {
        draw_text(Some(self), font, x, y, text.as_ref(), color)
    }
    /// Text with a dark outline below and right: readable on any game frame.
    pub fn text_shadow(&mut self, font: &Font, x: i32, y: i32, text: impl AsRef<[u8]>, color: u32) -> i32 {
        let (text, o) = (text.as_ref(), if font.scale >= 1.5 { 2 } else { 1 });
        self.text(font, x + o, y + o, text, rgba(0, 0, 0, (color >> 24) * 3 / 4));
        self.text(font, x, y, text, color)
    }
}

struct Glyph {
    code: u32,
    wide: bool,
    /// Bit 15 is the leftmost pixel.
    rows: [u16; 16],
}
/// The table the C version compiles, sorted by code point.
static GLYPHS: LazyLock<Vec<Glyph>> = LazyLock::new(|| {
    let number = |t: &str| t.strip_prefix("0x").map_or_else(|| t.parse(), |hex| u16::from_str_radix(hex, 16));
    include_str!("../../runtime/overlay/ui_font.inc")
        .lines()
        .filter(|l| l.starts_with("    {0x"))
        .filter_map(|line| {
            let mut n = line.split(['{', '}', ',', ' ']).filter(|t| !t.is_empty()).map_while(|t| number(t).ok());
            let (code, wide) = (n.next()?.into(), n.next()? != 0);
            Some(Glyph { code, wide, rows: n.collect::<Vec<_>>().try_into().ok()? })
        })
        .collect()
});

/// The glyphs' coverage at one size: a slot of `wide_w` by `cell_h` bytes for each.
#[derive(Default)]
pub struct Font<'a> {
    scale: f32,
    cell_w: i32,
    wide_w: i32,
    pub cell_h: i32,
    masks: Cow<'a, [u8]>,
}
impl Font<'_> {
    pub fn new(scale: f32) -> Self {
        let scale = if (0.75..=6.0).contains(&scale) { scale } else if scale < 0.75 { 0.75 } else { 6.0 };
        let [cell_w, wide_w, cell_h] = [8.0, 16.0, 16.0].map(|n: f32| (n * scale).ceil() as i32);
        let (row, slot) = (wide_w as usize, wide_w as usize * cell_h as usize);
        let mut masks = vec![0; GLYPHS.len() * slot];
        /* an exact box filter: each destination pixel covers [d / scale, (d + 1) / scale) of the source cell */
        let inverse = 1.0 / scale;
        let span = |d: usize| (d as f32 * inverse, (d + 1) as f32 * inverse);
        for (glyph, out) in GLYPHS.iter().zip(masks.chunks_exact_mut(slot)) {
            let (columns, width) = if glyph.wide { (16, wide_w) } else { (8, cell_w) };
            for (dy, line) in out.chunks_exact_mut(row).enumerate() {
                let (sy0, sy1) = span(dy);
                for (dx, to) in line[..width as usize].iter_mut().enumerate() {
                    let (sx0, sx1) = span(dx);
                    let mut area = 0.0;
                    for sy in (sy0 as usize..16).take_while(|&s| (s as f32) < sy1) {
                        let high = sy1.min((sy + 1) as f32) - sy0.max(sy as f32);
                        if high <= 0.0 {
                            continue;
                        }
                        for sx in (sx0 as usize..columns).take_while(|&s| (s as f32) < sx1) {
                            let across = sx1.min((sx + 1) as f32) - sx0.max(sx as f32);
                            if glyph.rows[sy] >> (15 - sx) & 1 != 0 && across > 0.0 {
                                area += across * high;
                            }
                        }
                    }
                    *to = covered(area * (scale * scale)) as u8;
                }
            }
        }
        Self { scale, cell_w, wide_w, cell_h, masks: masks.into() }
    }
    pub fn ready(&self) -> bool {
        !self.masks.is_empty()
    }
    fn advance(&self, code: u32, glyph: Option<usize>) -> i32 {
        let wide = glyph.map_or(code == 0x3000, |g| GLYPHS[g].wide);
        (if wide { 16.0 } else { 8.0 } * self.scale).round() as i32
    }
    pub fn width(&self, text: impl AsRef<[u8]>) -> i32 {
        Codes(text.as_ref()).map(|(code, _)| self.advance(code, glyph_of(code))).sum()
    }
    /// `text`, shortened with an ellipsis to at most `max_w` pixels and `room` bytes with a NUL; its width.
    pub fn fit(&self, text: &[u8], max_w: i32, room: usize) -> (Vec<u8>, i32) {
        let full = self.width(text);
        if full <= max_w {
            return (text[..text.len().min(room.saturating_sub(1))].to_vec(), full);
        }
        let dots = self.width(ELLIPSIS);
        let (mut width, mut used) = (0, 0);
        for (code, bytes) in Codes(text) {
            let advance = self.advance(code, glyph_of(code));
            if width + advance + dots > max_w || used + bytes + 4 > room {
                break;
            }
            width += advance;
            used += bytes;
        }
        ([&text[..used], ELLIPSIS.as_bytes()].concat(), width + dots)
    }
}
/// The code points of UTF-8 text and their bytes: a malformed byte is one U+FFFD, the codes 1..7 are the overlay's symbols.
struct Codes<'a>(&'a [u8]);
impl Iterator for Codes<'_> {
    type Item = (u32, usize);
    fn next(&mut self) -> Option<(u32, usize)> {
        const SYMBOLS: [u32; 7] = [0x25c0, 0x25b6, 0x25b2, 0x25bc, 0xd7, 0xb5, 0xb7];
        const BAD: u32 = 0xfffd;
        let first = u32::from(*self.0.first()?);
        let (mut code, more) = match first {
            1..=7 => (SYMBOLS[first as usize - 1], 0),
            0..0x80 => (first, 0),
            0xc0..0xe0 => (first & 0x1f, 1),
            0xe0..0xf0 => (first & 0x0f, 2),
            0xf0..0xf8 => (first & 0x07, 3),
            _ => (BAD, 0),
        };
        let mut used = 1;
        for i in 1..=more {
            match self.0.get(i) {
                Some(&b) if b & 0xc0 == 0x80 => (code, used) = (code << 6 | u32::from(b & 0x3f), i + 1),
                _ => {
                    (code, used) = (BAD, i);
                    break;
                }
            }
        }
        self.0 = &self.0[used..];
        Some((code, used))
    }
}
/// Every character of `text` can be drawn.
pub fn drawable(text: &str) -> bool {
    text.chars().all(|c| matches!(c, ' ' | '\u{a0}' | '\u{3000}') || glyph_index(c.into()).is_some())
}
fn glyph_index(code: u32) -> Option<usize> {
    GLYPHS.binary_search_by_key(&code, |g| g.code).ok()
}
/// None for a space; what the subset lacks is a middle dot, a wide one for East Asian text.
fn glyph_of(code: u32) -> Option<usize> {
    if matches!(code, 0x20 | 0xa0) {
        return None;
    }
    glyph_index(code).or_else(|| glyph_index(if code >= 0x1100 && code != 0xfffd { 0x30fb } else { 0xb7 }))
}
fn draw_text(mut canvas: Option<&mut Canvas>, font: &Font, x: i32, y: i32, text: &[u8], color: u32) -> i32 {
    if !font.ready() {
        return 0;
    }
    let mut at = x;
    for (code, _) in Codes(text) {
        let glyph = glyph_of(code);
        if let (Some(g), Some(c)) = (glyph, canvas.as_deref_mut()) {
            let cell = rect(at, y, if GLYPHS[g].wide { font.wide_w } else { font.cell_w }, font.cell_h);
            if let Some(r) = c.clip(cell) {
                let row = font.wide_w as usize;
                let mask = &font.masks[g * row * font.cell_h as usize..];
                for py in r.y..r.y + r.h {
                    let line = &mask[(py - y) as usize * row + (r.x - at) as usize..];
                    for (pixel, &coverage) in c.row(py, r.x, r.w).iter_mut().zip(line) {
                        blend(pixel, color, coverage.into());
                    }
                }
            }
        }
        at += font.advance(code, glyph);
    }
    at - x
}

mod ffi {
    use super::*;
    use std::{
        ffi::{CStr, c_char, c_int},
        ptr::null_mut,
        slice,
    };

    /// `fgo_ui_canvas`; the stride is in pixels.
    #[repr(C)]
    pub struct CCanvas {
        px: *mut u32,
        w: i32,
        h: i32,
        stride: i32,
    }
    /// `fgo_ui_font`; the masks are this library's.
    #[repr(C)]
    pub struct CFont {
        scale: f32,
        cell_w: i32,
        wide_w: i32,
        cell_h: i32,
        masks: *mut u8,
    }
    unsafe fn canvas<'a>(c: *mut CCanvas) -> Option<Canvas<'a>> {
        // SAFETY: the promise of the functions below: the pixels hold `h` rows of `w`, `stride` apart.
        unsafe {
            let c = c.as_ref().filter(|c| !c.px.is_null() && c.w > 0 && c.h > 0)?;
            let len = c.stride as usize * (c.h as usize - 1) + c.w as usize;
            Some(Canvas { px: slice::from_raw_parts_mut(c.px, len), w: c.w, h: c.h, stride: c.stride as usize })
        }
    }
    fn mask_bytes(f: &CFont) -> usize {
        GLYPHS.len() * f.wide_w as usize * f.cell_h as usize
    }
    unsafe fn font<'a>(f: *const CFont) -> Option<Font<'a>> {
        // SAFETY: the promise of the functions below: a zeroed font or one of `fgo_ui_font_scale`.
        unsafe {
            let f = f.as_ref()?;
            let masks = if f.masks.is_null() { &[][..] } else { slice::from_raw_parts(f.masks, mask_bytes(f)) };
            Some(Font { scale: f.scale, cell_w: f.cell_w, wide_w: f.wide_w, cell_h: f.cell_h, masks: masks.into() })
        }
    }
    unsafe fn bytes<'a>(t: *const c_char) -> Option<&'a [u8]> {
        // SAFETY: null or a C string, by the same promise.
        (!t.is_null()).then(|| unsafe { CStr::from_ptr(t) }.to_bytes())
    }

    #[unsafe(no_mangle)]
    pub extern "C" fn fgo_ui_rgba(r: u32, g: u32, b: u32, a: u32) -> u32 {
        rgba(r, g, b, a)
    }
    /// # Safety
    /// Every function here: a canvas is null or describes writable pixels, a font is null, zeroed or made by
    /// `fgo_ui_font_scale`, a text is null or a C string.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ui_clear(c: *mut CCanvas, color: u32) {
        // SAFETY: the caller's promise.
        if let Some(mut c) = unsafe { canvas(c) } {
            c.clear(color);
        }
    }
    macro_rules! shapes {
        ($($name:ident($($arg:ident: $type:ty),*) => $draw:expr;)*) => {$(
            /// # Safety
            /// See `fgo_ui_clear`.
            #[unsafe(no_mangle)]
            pub unsafe extern "C" fn $name(c: *mut CCanvas, $($arg: $type,)* color: u32) {
                // SAFETY: the caller's promise.
                if let Some(mut c) = unsafe { canvas(c) } {
                    let draw: fn(&mut Canvas, $($type,)* u32) = $draw;
                    draw(&mut c, $($arg,)* color);
                }
            }
        )*};
    }
    shapes! {
        fgo_ui_fill_rect(x: i32, y: i32, w: i32, h: i32) => |c, x, y, w, h, color| c.fill(rect(x, y, w, h), color);
        fgo_ui_fill_round(x: i32, y: i32, w: i32, h: i32, radius: f32) => |c, x, y, w, h, r, color| c.round(rect(x, y, w, h), r, color);
        fgo_ui_frame_round(x: i32, y: i32, w: i32, h: i32, radius: f32, t: f32) => |c, x, y, w, h, r, t, color| c.frame(rect(x, y, w, h), r, t, color);
        fgo_ui_ring(cx: f32, cy: f32, r: f32, t: f32) => |c, cx, cy, r, t, color| c.ring(cx, cy, r, t, color);
        fgo_ui_disc(cx: f32, cy: f32, r: f32) => |c, cx, cy, r, color| c.disc(cx, cy, r, color);
        fgo_ui_line(x0: f32, y0: f32, x1: f32, y1: f32, t: f32) => |c, x0, y0, x1, y1, t, color| c.line([x0, y0], [x1, y1], t, color);
        fgo_ui_glow(cx: f32, cy: f32, radius: f32) => |c, cx, cy, r, color| c.glow(cx, cy, r, color);
    }
    /// # Safety
    /// See `fgo_ui_clear`; `f` is writable.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ui_font_scale(f: *mut CFont, scale: f32) -> c_int {
        // SAFETY: the caller's promise.
        unsafe {
            let Some(old) = f.as_ref() else { return 0 };
            if old.masks.is_null() || old.scale != scale {
                fgo_ui_font_free(f);
                let new = Font::new(scale);
                let masks = Box::into_raw(new.masks.into_owned().into_boxed_slice()).cast();
                f.write(CFont { scale: new.scale, cell_w: new.cell_w, wide_w: new.wide_w, cell_h: new.cell_h, masks });
            }
        }
        1
    }
    /// # Safety
    /// See `fgo_ui_font_scale`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ui_font_free(f: *mut CFont) {
        // SAFETY: the caller's promise; the masks came from a boxed slice of this length.
        unsafe {
            let Some(old) = f.as_ref() else { return };
            if !old.masks.is_null() {
                drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(old.masks, mask_bytes(old))));
            }
            f.write(CFont { scale: 0.0, cell_w: 0, wide_w: 0, cell_h: 0, masks: null_mut() });
        }
    }
    /// # Safety
    /// See `fgo_ui_clear`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ui_text_width(f: *const CFont, text: *const c_char) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { font(f).zip(bytes(text)) }.map_or(0, |(f, t)| f.width(t))
    }
    /// # Safety
    /// See `fgo_ui_clear`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ui_text(c: *mut CCanvas, f: *const CFont, x: i32, y: i32, text: *const c_char, color: u32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe { font(f).zip(bytes(text)).map_or(0, |(f, t)| draw_text(canvas(c).as_mut(), &f, x, y, t, color)) }
    }
    /// # Safety
    /// See `fgo_ui_clear`.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ui_text_shadow(c: *mut CCanvas, f: *const CFont, x: i32, y: i32, text: *const c_char, color: u32) -> i32 {
        // SAFETY: the caller's promise.
        unsafe {
            match (font(f).zip(bytes(text)), canvas(c)) {
                (Some((f, t)), Some(mut c)) => c.text_shadow(&f, x, y, t, color),
                _ => fgo_ui_text(null_mut(), f, x, y, text, color),
            }
        }
    }
    /// # Safety
    /// See `fgo_ui_clear`; `out` is writable for `n` bytes.
    #[unsafe(no_mangle)]
    pub unsafe extern "C" fn fgo_ui_text_fit(f: *const CFont, text: *const c_char, max_w: i32, out: *mut u8, n: usize) -> i32 {
        if out.is_null() || n == 0 {
            return 0;
        }
        // SAFETY: the caller's promise; `fit` stays within `n` bytes with the NUL.
        unsafe {
            let (fitted, width) = font(f).zip(bytes(text)).map_or_else(Default::default, |(f, t)| f.fit(t, max_w, n));
            crate::blob::put_text(slice::from_raw_parts_mut(out, n), &fitted);
            width
        }
    }
}
