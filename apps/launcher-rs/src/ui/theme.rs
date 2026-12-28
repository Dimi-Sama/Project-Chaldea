//! Colours, fonts and the drawn background. No game asset is used.
use eframe::egui::{
    Align2, Color32, Context, FontData, FontDefinitions, FontFamily, FontId, Mesh, Painter, Pos2, Rect, Shape, Stroke, Vec2, epaint::Vertex, pos2, vec2,
};
use std::{f32::consts::TAU, sync::Arc};

pub const NIGHT: Color32 = Color32::from_rgb(6, 9, 20);
pub const PANEL: Color32 = Color32::from_rgba_premultiplied(11, 18, 36, 225);
pub const TEXT: Color32 = Color32::from_rgb(242, 245, 251);
pub const SOFT: Color32 = Color32::from_rgb(169, 184, 212);
pub const DIM: Color32 = Color32::from_rgb(116, 133, 168);
pub const ICE: Color32 = Color32::from_rgb(143, 205, 255);
pub const GOLD: Color32 = Color32::from_rgb(230, 192, 110);
pub const GOOD: Color32 = Color32::from_rgb(127, 214, 168);
pub const WARN: Color32 = Color32::from_rgb(230, 184, 96);
pub const BAD: Color32 = Color32::from_rgb(243, 128, 138);

pub fn alpha(c: Color32, a: f32) -> Color32 {
    c.gamma_multiply(a.clamp(0.0, 1.0))
}
pub fn body(size: f32) -> FontId {
    FontId::new(size, FontFamily::Proportional)
}
pub fn bold(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name("bold".into()))
}

/// The system's own fonts when they are there (a Master's name is usually Japanese), egui's built-in ones otherwise.
pub fn install_fonts(ctx: &Context) {
    const REGULAR: &[&str] = &["C:/Windows/Fonts/segoeui.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf"];
    const BOLD: &[&str] = &["C:/Windows/Fonts/seguisb.ttf", "/usr/share/fonts/noto/NotoSans-SemiBold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf", "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf"];
    const JAPANESE: &[&str] = &[
        "C:/Windows/Fonts/YuGothM.ttc",
        "C:/Windows/Fonts/msgothic.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/google-noto-sans-cjk-fonts/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    ];
    let mut fonts = FontDefinitions::default();
    let builtin = fonts.families.get(&FontFamily::Proportional).cloned().unwrap_or_default();
    let mut add = |name: &str, paths: &[&str]| {
        let bytes = paths.iter().find_map(|p| std::fs::read(p).ok())?;
        fonts.font_data.insert(name.to_owned(), Arc::new(FontData::from_owned(bytes)));
        Some(name.to_owned())
    };
    let (regular, heavy, japanese) = (add("regular", REGULAR), add("heavy", BOLD), add("japanese", JAPANESE));
    let chain = |first: Option<String>| first.into_iter().chain(japanese.clone()).chain(builtin.clone()).collect::<Vec<_>>();
    fonts.families.insert(FontFamily::Name("bold".into()), chain(heavy.or(regular.clone())));
    fonts.families.insert(FontFamily::Proportional, chain(regular));
    ctx.set_fonts(fonts);
}

pub fn gradient(p: &Painter, r: Rect, left: Color32, right: Color32) {
    let mut m = Mesh::default();
    for (pos, color) in [(r.left_top(), left), (r.right_top(), right), (r.right_bottom(), right), (r.left_bottom(), left)] {
        m.vertices.push(Vertex { pos, uv: eframe::egui::epaint::WHITE_UV, color });
    }
    m.indices = vec![0, 1, 2, 0, 2, 3];
    p.add(Shape::mesh(m));
}

fn glow(p: &Painter, c: Pos2, radius: f32, color: Color32) {
    let mut m = Mesh::default();
    m.vertices.push(Vertex { pos: c, uv: eframe::egui::epaint::WHITE_UV, color });
    const N: u32 = 48;
    for i in 0..N {
        let a = i as f32 / N as f32 * TAU;
        m.vertices.push(Vertex { pos: c + Vec2::angled(a) * radius, uv: eframe::egui::epaint::WHITE_UV, color: Color32::TRANSPARENT });
        m.indices.extend([0, 1 + i, 1 + (i + 1) % N]);
    }
    p.add(Shape::mesh(m));
}

/// Night sky, drifting motes of light and a slowly turning summoning circle. `dim` 0..1 dims it behind a panel.
pub fn background(p: &Painter, r: Rect, t: f32, dim: f32) {
    p.rect_filled(r, 0, NIGHT);
    gradient(p, r, Color32::from_rgb(7, 11, 26), Color32::from_rgb(20, 38, 82));
    let center = pos2(r.left() + r.width() * 0.76, r.center().y);
    let radius = r.height() * 0.43;
    let k = 1.0 - 0.86 * dim;
    glow(p, center, radius * 1.9, alpha(Color32::from_rgb(52, 110, 210), 0.42 * k));
    glow(p, center, radius * 0.75, alpha(Color32::from_rgb(150, 205, 255), 0.30 * k));
    circle(p, center, radius, t, k);
    for i in 0..70u32 {
        /* fixed pseudo-random motes rising slowly */
        let h = |s: u32| {
            let mut v = i.wrapping_mul(0x9e37_79b9) ^ s.wrapping_mul(0x85eb_ca6b);
            v = (v ^ (v >> 15)).wrapping_mul(0x2c1b_3c6d);
            v = (v ^ (v >> 12)).wrapping_mul(0x297a_2d39);
            ((v ^ (v >> 15)) & 0xffff) as f32 / 65_535.0
        };
        let y = (h(3) - t * (0.006 + 0.014 * h(7))).rem_euclid(1.0);
        let x = h(1) + 0.012 * (t * (0.3 + h(5)) + h(2) * TAU).sin();
        let twinkle = 0.35 + 0.65 * (0.5 + 0.5 * (t * (0.5 + h(9)) + h(4) * TAU).sin());
        let at = pos2(r.left() + x * r.width(), r.top() + y * r.height());
        let tone = if i % 5 == 0 { GOLD } else { ICE };
        p.circle_filled(at, 0.8 + 1.5 * h(6), alpha(tone, 0.55 * twinkle * k));
    }
}

fn circle(p: &Painter, c: Pos2, r: f32, t: f32, k: f32) {
    let line = |w: f32, color: Color32, a: f32| Stroke::new(w, alpha(color, a * k));
    let at = |a: f32, d: f32| c + Vec2::angled(a) * d;
    p.circle_stroke(c, r, line(2.0, ICE, 0.75));
    p.circle_stroke(c, r * 0.955, line(1.0, ICE, 0.35));
    p.circle_stroke(c, r * 0.80, line(1.0, ICE, 0.45));
    p.circle_stroke(c, r * 0.775, line(2.0, GOLD, 0.55));
    p.circle_stroke(c, r * 0.36, line(1.5, ICE, 0.6));
    p.circle_stroke(c, r * 0.33, line(1.0, GOLD, 0.4));
    /* outer band: ticks and lozenges */
    let slow = t * 0.035;
    for i in 0..96 {
        let a = slow + i as f32 / 96.0 * TAU;
        let inner = if i % 8 == 0 { 0.89 } else { 0.925 };
        p.line_segment([at(a, r * inner), at(a, r * 0.95)], line(1.0, ICE, if i % 8 == 0 { 0.8 } else { 0.35 }));
    }
    for i in 0..12 {
        let a = -slow * 1.4 + i as f32 / 12.0 * TAU;
        let (m, s) = (at(a, r * 0.862), r * 0.022);
        let (u, v) = (Vec2::angled(a) * s, Vec2::angled(a).rot90() * s * 0.55);
        p.add(Shape::convex_polygon(vec![m + u, m + v, m - u, m - v], alpha(GOLD, 0.75 * k), Stroke::NONE));
    }
    /* two counter-turning star polygons */
    for (points, skip, turn, color, a) in [(7u32, 3u32, -slow * 1.8, ICE, 0.55), (8, 3, slow * 1.2, GOLD, 0.26)] {
        for i in 0..points {
            let angle = |n: u32| turn + n as f32 / points as f32 * TAU - TAU / 4.0;
            p.line_segment([at(angle(i), r * 0.775), at(angle(i + skip), r * 0.775)], line(1.2, color, a));
        }
    }
    for i in 0..7 {
        let a = -slow * 1.8 + i as f32 / 7.0 * TAU - TAU / 4.0;
        p.circle(at(a, r * 0.775), r * 0.024, alpha(NIGHT, k), line(1.5, ICE, 0.8));
    }
    /* the seal: three strokes, original to this launcher */
    let pulse = 0.75 + 0.25 * (t * 0.9).sin();
    let blade = |angle: f32, long: f32, wide: f32| {
        let (d, n) = (Vec2::angled(angle), Vec2::angled(angle).rot90());
        Shape::convex_polygon(vec![c + d * long, c + d * long * 0.18 + n * wide, c - d * long * 0.22, c + d * long * 0.18 - n * wide], alpha(TEXT, 0.82 * pulse * k), Stroke::NONE)
    };
    for i in 0..3 {
        p.add(blade(-TAU / 4.0 + i as f32 / 3.0 * TAU, r * 0.27, r * 0.045));
    }
}

/// Letter-spaced single line. Returns its width.
pub fn spaced(p: &Painter, at: Pos2, text: &str, font: FontId, gap: f32, color: Color32) -> f32 {
    let mut x = at.x;
    for ch in text.chars() {
        x = p.text(pos2(x, at.y), Align2::LEFT_CENTER, ch, font.clone(), color).right() + gap;
    }
    x - at.x - gap
}

/// Wrapped text; returns its height.
pub fn paragraph(p: &Painter, at: Pos2, width: f32, text: &str, font: FontId, color: Color32) -> f32 {
    let g = p.layout(text.to_owned(), font, color, width);
    let h = g.size().y;
    p.galley(at, g, color);
    h
}

/// One line, shortened with an ellipsis when it does not fit.
pub fn fitted(p: &Painter, at: Pos2, anchor: Align2, width: f32, text: &str, font: FontId, color: Color32) -> Rect {
    let mut job = eframe::egui::text::LayoutJob::simple_singleline(text.to_owned(), font, color);
    job.wrap = eframe::egui::text::TextWrapping::truncate_at_width(width);
    let g = p.layout_job(job);
    let r = anchor.anchor_size(at, g.size());
    p.galley(r.min, g, color);
    r
}

pub fn arrow(p: &Painter, c: Pos2, right: bool, size: f32, color: Color32) {
    let s = if right { size } else { -size };
    p.add(Shape::line(vec![c + vec2(-s * 0.5, -size), c + vec2(s * 0.5, 0.0), c + vec2(-s * 0.5, size)], Stroke::new(2.0, color)));
}
