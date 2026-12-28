//! What the graphics card gets of a group of particles: one record per particle, made by the game's function 0xb4aa40 and those
//! that it calls (`src/native/effects/particle_builder.cpp` has how it was understood and measured). It is a seventh of the work
//! of the game's main thread in a battle, and as much again on its workers.
//!
//! The numbers come out as the game makes them, to the last bit: each operation is one of its own, in its order. So nothing here
//! may be rearranged, however it looks.
// a comparison that is not true of what is not a number, as the processor's jumps are not
#![allow(clippy::neg_cmp_op_on_partial_ord, clippy::double_comparisons)]
use super::IMAGE;
use crate::guest::eh::machine::{Machine, Memory, R8, R9, RCX, RDX};
use std::{
    arch::x86_64::*,
    ops::{Add, BitAnd, BitOr, BitXor, Mul, Sub},
    sync::OnceLock,
};

pub(super) const BUILDER: u32 = 0xb4_aa40;
/// The size of a record, and of what the game knows of a particle.
pub(super) const RECORD: usize = 0xd0;
const PARTICLE: u64 = 0x90;

/* of a group */
const COUNT: u64 = 0x204;
const PARTICLES: u64 = 0x290;
const CURVES: u64 = 0x1b8;

// SAFETY (all of this file's intrinsics): SSE2, which every x86-64 processor has.

/// Four numbers, or four integers, or the 128 bits: what one register of the processor holds.
#[derive(Clone, Copy)]
struct V(__m128);
impl Add for V {
    type Output = Self;
    fn add(self, b: Self) -> Self {
        Self(unsafe { _mm_add_ps(self.0, b.0) })
    }
}
impl Sub for V {
    type Output = Self;
    fn sub(self, b: Self) -> Self {
        Self(unsafe { _mm_sub_ps(self.0, b.0) })
    }
}
impl Mul for V {
    type Output = Self;
    fn mul(self, b: Self) -> Self {
        Self(unsafe { _mm_mul_ps(self.0, b.0) })
    }
}
impl BitAnd for V {
    type Output = Self;
    fn bitand(self, b: Self) -> Self {
        Self(unsafe { _mm_and_ps(self.0, b.0) })
    }
}
impl BitOr for V {
    type Output = Self;
    fn bitor(self, b: Self) -> Self {
        Self(unsafe { _mm_or_ps(self.0, b.0) })
    }
}
impl BitXor for V {
    type Output = Self;
    fn bitxor(self, b: Self) -> Self {
        Self(unsafe { _mm_xor_ps(self.0, b.0) })
    }
}
impl V {
    fn new(a: f32, b: f32, c: f32, d: f32) -> Self {
        Self(unsafe { _mm_setr_ps(a, b, c, d) })
    }
    fn all(x: f32) -> Self {
        Self(unsafe { _mm_set1_ps(x) })
    }
    fn zero() -> Self {
        Self::all(0.0)
    }
    fn of(i: [i32; 4]) -> Self {
        Self::bits(unsafe { _mm_setr_epi32(i[0], i[1], i[2], i[3]) })
    }
    fn bits(i: __m128i) -> Self {
        Self(unsafe { _mm_castsi128_ps(i) })
    }
    fn i(self) -> __m128i {
        unsafe { _mm_castps_si128(self.0) }
    }
    fn numbers(self) -> [f32; 4] {
        // SAFETY: the same bytes.
        unsafe { std::mem::transmute(self.0) }
    }
    fn integers(self) -> [i32; 4] {
        // SAFETY: the same bytes.
        unsafe { std::mem::transmute(self.0) }
    }
    /// The smaller ones; `b` where one is not a number.
    fn min(self, b: Self) -> Self {
        Self(unsafe { _mm_min_ps(self.0, b.0) })
    }
    fn max(self, b: Self) -> Self {
        Self(unsafe { _mm_max_ps(self.0, b.0) })
    }
    /// `b` without the bits of `self`.
    fn and_not(self, b: Self) -> Self {
        Self(unsafe { _mm_andnot_ps(self.0, b.0) })
    }
    fn floor(self) -> Self {
        unsafe {
            let sign = _mm_set1_ps(-0.0);
            let whole = _mm_cvtepi32_ps(_mm_cvttps_epi32(self.0));
            let down = _mm_sub_ps(whole, _mm_and_ps(_mm_cmpgt_ps(whole, self.0), _mm_set1_ps(1.0)));
            /* from 2^23 on every number is whole; what is not a number stays so */
            let small = _mm_cmplt_ps(_mm_andnot_ps(sign, self.0), _mm_set1_ps(8_388_608.0));
            let down = _mm_or_ps(down, _mm_and_ps(sign, self.0));
            Self(_mm_or_ps(_mm_and_ps(small, down), _mm_andnot_ps(small, self.0)))
        }
    }
    /// The integers, as numbers.
    fn to_numbers(self) -> Self {
        Self(unsafe { _mm_cvtepi32_ps(self.i()) })
    }
    /// The numbers without what is behind the point, as integers.
    fn to_integers(self) -> Self {
        Self::bits(unsafe { _mm_cvttps_epi32(self.0) })
    }
    fn add_integers(self, b: Self) -> Self {
        Self::bits(unsafe { _mm_add_epi32(self.i(), b.i()) })
    }
    fn sub_integers(self, b: Self) -> Self {
        Self::bits(unsafe { _mm_sub_epi32(self.i(), b.i()) })
    }
    fn above(self, b: Self) -> Self {
        Self::bits(unsafe { _mm_cmpgt_epi32(self.i(), b.i()) })
    }
    /// The first halves of both, by turns.
    fn mix(self, b: Self) -> Self {
        Self(unsafe { _mm_unpacklo_ps(self.0, b.0) })
    }
    fn shuffle<const HOW: i32>(self) -> Self {
        Self(unsafe { _mm_shuffle_ps::<HOW>(self.0, self.0) })
    }
    /// The four squares together.
    fn square(self) -> f32 {
        let [a, b, c, d] = (self * self).numbers();
        (a + b) + (c + d)
    }
}
fn floor(x: f32) -> f32 {
    V::all(x).floor().numbers()[0]
}
fn ceil(x: f32) -> f32 {
    -floor(-x)
}
/// Without what is behind the point; `i32::MIN` if it does not fit.
fn whole(x: f32) -> i32 {
    unsafe { _mm_cvttss_si32(_mm_set_ss(x)) }
}
fn mix(from: V, to: V, part: f32) -> V {
    (to - from) * V::all(part) + from
}

/// The game's memory, for this file's kinds of values.
#[derive(Clone, Copy)]
struct Game(Memory);
impl Game {
    fn number(self, at: u64) -> f32 {
        f32::from_bits(self.0.get(at))
    }
    fn numbers<const N: usize>(self, at: u64) -> [f32; N] {
        std::array::from_fn(|i| self.number(at + 4 * i as u64))
    }
    fn four(self, at: u64) -> V {
        // SAFETY: the same bytes.
        V(unsafe { std::mem::transmute::<u128, __m128>(self.0.get(at)) })
    }
    fn int(self, at: u64) -> i32 {
        self.0.get(at)
    }
    fn bits(self, at: u64) -> u32 {
        self.0.get(at)
    }
    fn address(self, at: u64) -> u64 {
        self.0.get(at)
    }
    fn set(self, at: u64, x: f32) {
        self.0.set(at, x.to_bits())
    }
    fn set_four(self, at: u64, v: V) {
        // SAFETY: the same bytes.
        self.0.set(at, unsafe { std::mem::transmute::<__m128, u128>(v.0) })
    }
}

macro_rules! constants {
    ($($number:ident $at:literal)*; $($four:ident $from:literal)*) => {
        /// What the game's image holds and never changes.
        struct Constants { $($number: f32,)* $($four: V,)* }
        impl Constants {
            fn read(game: Game) -> Self {
                Self { $($number: game.number(IMAGE + $at),)* $($four: game.four(IMAGE + $from),)* }
            }
        }
    };
}
constants! {
    one 0x15b_0b70 half 0x15b_0b44 three_halves 0x12f_6648 segments 0x138_762c c2_5 0x137_d0a8 c3_5 0x132_b4a8 c5_5 0x134_61b8 c6_5 0x141_1198
    c4_5 0x141_1194 tiny 0x12c_af70 no_depth 0x12f_2b84 per_byte 0x12f_f40c slowest 0x12f_34b8 per_3000 0x141_1178 nothing 0x140_f0b0 one_more 0x140_f0b4
    per_turn 0x12f_23e8 turn_steps 0x12f_247c;
    sign 0x15b_0dc0 xyz 0x140_ca60 no_turn 0x130_0850
    a0 0x130_0670 b0 0x130_0680 c0 0x130_0690 a1 0x130_06a0 b1 0x130_06b0 c1 0x130_06c0 a2 0x130_06d0 b2 0x130_06e0 c2 0x130_06f0
    color_order 0x140_f0a0 sheet_sign 0x140_f0c0 curve_sign 0x140_f0d0 curve_low 0x141_1320 curve_high 0x141_1290 thousand 0x141_1280 phase 0x141_12a0
    white 0x12f_f420 quarters 0x12f_1f40 round 0x12f_1ea0 sign_low 0x12f_1ef0 round_bits 0x12f_1eb0 quarter 0x12f_1f20 eighth 0x12f_1f30
    signs1 0x12f_1f10 signs2 0x12f_1f00 cubic 0x12f_1ed0 angle 0x12f_1ec0 fifth 0x12f_1ee0
}

/// A table of colours or of curves, four numbers each.
#[derive(Clone, Copy)]
struct Table {
    game: Game,
    first: u64,
    width: i32,
    height: i32,
}
impl Table {
    fn at(game: Game, at: u64) -> Self {
        Self { game, first: game.address(at), width: game.int(at + 8), height: game.int(at + 0xc) }
    }
    fn entry(self, index: i64) -> V {
        self.game.four(self.first.wrapping_add((index as u64).wrapping_mul(16)))
    }
    /// `x` and `y`: parts of its width and of its height.
    fn near(self, x: f32, y: f32) -> V {
        let column = clamp(whole(self.width as f32 * x), 0, self.width.wrapping_sub(1));
        let row = whole(self.height as f32 * y);
        self.entry(i64::from(column) + i64::from(row.wrapping_mul(self.width)))
    }
    /// The same, with the sum as the game makes it here, in 32 bits.
    fn near32(self, x: f32, y: f32) -> V {
        let row = whole(self.height as f32 * y);
        let column = clamp(whole(self.width as f32 * x), 0, self.width.wrapping_sub(1));
        self.entry(column.wrapping_add(row.wrapping_mul(self.width)).into())
    }
    /// Between two columns of the row in the middle of which `x` and `y` are.
    fn between(self, k: &Constants, x: f32, y: f32) -> V {
        let left = floor(x);
        let (a, part, b) = (left + k.half, x - left, left + k.three_halves);
        let (w, h) = (self.width.wrapping_sub(1), self.height.wrapping_sub(1));
        let place = |x: f32, y: f32| {
            let (x, y) = (whole(x).max(0).min(w), whole(y).max(0).min(h));
            self.entry(x.wrapping_add(self.width.wrapping_mul(y)).into())
        };
        let (first, second) = (place(a, y), place(b, y));
        mix(first, second, part)
    }
}
fn clamp(x: i32, low: i32, high: i32) -> i32 {
    if x < low { low } else { x.min(high) }
}

/// The curves of a group: values over the life of a particle, one curve per row.
#[derive(Clone, Copy)]
struct Curves<'a> {
    k: &'a Constants,
    table: Table,
    /// How many values a row has, and how wide the picture is that they are in.
    values: f32,
    width: f32,
}
impl Curves<'_> {
    /// The two values around `x`, and where it is between them.
    fn around(&self, x: f32) -> (f32, f32, f32) {
        let k = self.k;
        let x = self.values * x;
        let left = floor(x);
        let each = k.one / self.width;
        ((left + k.half) * each, (left + k.three_halves) * each, x - left)
    }
    /// `row`: its middle.
    fn row(&self, row: f32) -> f32 {
        row / self.table.height as f32
    }
    fn value(&self, x: f32, row: f32) -> V {
        let ((a, b, part), y) = (self.around(x), self.row(row));
        mix(self.table.near(a, y), self.table.near(b, y), part)
    }
    fn value32(&self, x: f32, row: f32) -> V {
        let ((a, b, part), y) = (self.around(x), self.row(row));
        mix(self.table.near32(a, y), self.table.near32(b, y), part)
    }
    fn turn(&self, x: f32) -> V {
        let ((a, b, part), y) = (self.around(x), self.row(self.k.c5_5));
        let (from, to) = (self.table.near(a, y), self.table.near(b, y));
        let there = |v: V| v.square().abs() > self.k.tiny;
        if there(from) || there(to) { mix_turns(self.k, from, to, part) } else { V::zero() }
    }
}

/// A turn as the three rows of a matrix.
struct Rows([[f32; 4]; 3]);
impl Rows {
    fn of(k: &Constants, turn: V) -> Self {
        let (p12, p09) = (turn.shuffle::<0x12>(), turn.shuffle::<0x09>());
        let first = turn.shuffle::<0x2d>() * p09 * k.a1 + turn.shuffle::<0x36>() * p12 * k.a0 + k.a2;
        let second = turn.shuffle::<0x23>() * p12 * k.b0 + turn.shuffle::<0x38>() * p09 * k.b1 + k.b2;
        let third = turn.shuffle::<0x07>() * p09 * k.c1 + turn.shuffle::<0x1c>() * p12 * k.c0 + k.c2;
        Self([first.numbers(), second.numbers(), third.numbers()])
    }
    fn turned(&self, x: f32, y: f32, z: f32) -> [f32; 3] {
        self.0.map(|r| (r[0] * x + r[1] * y) + r[2] * z)
    }
    /// The same, and moved.
    fn placed(&self, x: f32, y: f32, z: f32) -> [f32; 3] {
        self.0.map(|r| ((r[0] * x + r[1] * y) + r[2] * z) + r[3])
    }
}
/// The shorter way from one turn to another.
fn mix_turns(k: &Constants, from: V, to: V, part: f32) -> V {
    let (a, b) = (from.numbers(), to.numbers());
    let along = ((a[1] * b[1] + a[0] * b[0]) + a[2] * b[2]) + a[3] * b[3];
    let rest = k.one - part;
    let part = if along >= 0.0 { part } else { -part };
    let turn = from * V::all(rest) + to * V::all(part);
    let [x, y, z, w] = (turn * turn).numbers();
    let square = ((x + y) + z) + w;
    /* neither 0 nor no number */
    if square < 0.0 || square > 0.0 { turn * V::all(k.one / square) } else { turn }
}
/// The sine and the cosine of `x`, by the game's own way.
fn sine_cosine(k: &Constants, x: f32) -> (f32, f32) {
    let every = V::all(x);
    let low = k.sign.and_not(k.quarters + every).numbers();
    let high = k.sign.and_not(every - k.quarters).numbers();
    if !(low[0] >= k.tiny) {
        return (0.0, 1.0);
    }
    if !(low[1] > k.tiny) {
        return (1.0, 0.0);
    }
    if !(low[2] > k.tiny) {
        return (-1.0, 0.0);
    }
    if !(low[3] > k.tiny && high[3] > k.tiny) {
        return (0.0, -1.0);
    }
    let round = k.round.numbers()[0];
    let rounded = |x: f32| V::new(x + round, 0.0, 0.0, 0.0).sub_integers(k.round_bits);
    /* the part of a turn, in steps, as an integer */
    let turns = x * k.per_turn;
    let part = turns - rounded(turns).to_numbers().numbers()[0];
    let steps = rounded(part * k.turn_steps);
    let negative = V::zero().above(steps);
    let sign = k.sign_low & negative;
    let steps = (V::zero().sub_integers(steps) & negative).add_integers(negative.and_not(steps));
    /* into the first half, then the first quarter */
    let past = steps.above(k.quarter);
    let sign = (past.mix(past) & k.signs1) ^ sign;
    let steps = steps.sub_integers(k.quarter & past);
    let past = steps.above(k.eighth);
    let steps = (k.quarter.sub_integers(steps) & past).add_integers(past.and_not(steps));
    let sign = (past.mix(past) & k.signs2) ^ sign;
    let x = steps.mix(k.eighth.sub_integers(steps)).to_numbers() * k.angle;
    let square = x * x;
    let powers = (square * x).mix(x) * square.shuffle::<0x50>();
    let square = square.shuffle::<0x50>();
    let [a, b, c, d] = (square * square * powers * k.fifth + k.cubic * powers).numbers();
    let [sine, cosine, ..] = ((V::new(a + b, c + d, a + b, c + d) + x) ^ sign).numbers();
    (sine, cosine)
}

/// One of the two pictures of a group's material, which can be a sheet of smaller ones.
struct Sheet {
    speed: V,
    /// How long one picture stays.
    pace: [f32; 2],
    /// How many columns or rows one goes on by; how many there are to go through; how many are in one row of the sheet.
    step: [i32; 2],
    count: [i32; 2],
    per_row: [i32; 2],
    size: V,
}
struct Picture {
    place: V,
    /// Of the one that comes after.
    next: V,
    part: [f32; 2],
}
#[derive(Clone, Copy, PartialEq)]
enum Kind {
    Plain,
    Sheet,
    Curve,
}
/// What is the same for all pictures of a call.
struct How {
    endless: bool,
    with_next: bool,
    to_the_end: bool,
}
impl Sheet {
    fn read(game: Game, group: u64, which: usize) -> Self {
        let i = which as u64;
        let two = |at| {
            let all = game.four(group + at).to_integers().integers();
            [all[2 * which], all[2 * which + 1]]
        };
        Self {
            speed: game.four(group + 0x70 + 0x10 * i),
            pace: game.numbers(group + 0x10 + 8 * i),
            step: two(0x40),
            count: two(0x20),
            per_row: two(0x30),
            size: game.four(group + 0x50 + 0x10 * i),
        }
    }
    /// The processor stops at a division by 0, and may at one by -1.
    fn divides(&self) -> bool {
        self.count.iter().chain(&self.per_row).all(|n| *n != 0 && *n != -1)
    }
    fn picture(&self, kind: Kind, how: &How, curves: &Curves, [age, life]: [f32; 2], start: V) -> Picture {
        let k = curves.k;
        let nothing = V::all(k.nothing);
        if kind == Kind::Plain {
            return Picture { place: nothing, next: nothing, part: [0.0; 2] };
        }
        if kind == Kind::Curve {
            let place = curves.value32(age / life, k.c6_5) + start * k.curve_sign;
            return Picture { place: place.max(k.curve_low).min(k.curve_high), next: nothing, part: [0.0; 2] };
        }
        let one = V::all(k.one_more);
        let moved = start + one;
        let moved = moved - moved.floor() + V::all(age) * self.speed;
        let start = start.to_integers();
        let ([first_x, _, first_y, _], [_, base_x, _, base_y]) = (start.to_numbers().numbers(), start.integers());
        let per = self.pace.map(|pace| k.one / pace);
        let step = self.step.map(|step| step as f32);
        let done = [per[0] * age, per[1] * age];
        let mut at = [step[0] * done[0] + first_x, step[1] * done[1] + first_y];
        /* the last one, where it stays */
        let last = (!how.endless).then(|| {
            let mut x = per[0] * life;
            if how.to_the_end {
                x -= k.one;
            }
            [whole(step[0] * x + first_x), whole(step[1] * (per[1] * life) + first_y)]
        });
        let cell = |at: [f32; 2]| {
            let mut at = at.map(whole);
            if let Some(last) = last {
                at = [at[0].min(last[0]), at[1].min(last[1])];
            }
            let x = (at[0] % self.count[0]).wrapping_add(base_x);
            let y = base_y.wrapping_add(at[1] % self.count[1]);
            let [columns, rows] = self.per_row;
            V::of([x % columns, x / columns, y % rows, y / rows]).to_numbers() * self.size + moved
        };
        let place = cell(at) * k.sheet_sign;
        if !how.with_next {
            return Picture { place, next: nothing * k.sheet_sign, part: [0.0; 2] };
        }
        at = at.map(|at| at + k.one);
        let part = V::new(done[0], done[1], 0.0, 0.0) + one;
        let [x, y, ..] = (part - part.floor()).numbers();
        Picture { place, next: cell(at) * k.sheet_sign, part: [x, y] }
    }
}

/// Where a track has the group at a time.
#[derive(Clone, Copy)]
struct Pose {
    place: V,
    turn: V,
}
impl Pose {
    /// `length`: of one round, which has 63 segments.
    fn at(game: Game, k: &Constants, track: u64, time: f32, length: u32, open: bool) -> Self {
        let rounds = (time - game.int(track + 0x82c) as f32) / length as f32;
        let at = (rounds - floor(rounds)) * k.segments;
        let after = ceil(at);
        let (next, left) = (whole(after), after - at);
        let before = if next <= 0 { 0 } else { next - 1 };
        let pose = |i: i32| {
            let at = track.wrapping_add((i64::from(i) * 32) as u64);
            Self { place: game.four(at), turn: game.four(at + 0x10) }
        };
        let (before, next, is_open) = (pose(before), pose(next), open && game.int(track + 0x824) == next);
        if !is_open {
            return Self { place: mix(next.place, before.place, left), turn: mix_turns(k, next.turn, before.turn, left) };
        }
        /* the segment that is being written */
        let (mut part, written) = (at - floor(at), game.number(track + 0x828));
        if !(written >= k.one) {
            part /= k.one - written;
        }
        Self { place: mix(before.place, next.place, part), turn: mix_turns(k, before.turn, next.turn, part) }
    }
}
/// How the group is placed: by its track, or by a matrix.
enum Placed {
    Track(Pose),
    Matrix([f32; 12]),
}
fn turned(m: &[f32; 12], x: f32, y: f32, z: f32) -> [f32; 3] {
    std::array::from_fn(|r| (x * m[4 * r] + y * m[4 * r + 1]) + z * m[4 * r + 2])
}
fn placed(m: &[f32; 12], x: f32, y: f32, z: f32) -> [f32; 3] {
    let v = turned(m, x, y, z);
    std::array::from_fn(|r| v[r] + m[4 * r + 3])
}

/// How a particle lies on the screen: along the way that it goes, turned by `angle`. The first two numbers of two rows.
fn along(k: &Constants, world: &[f32; 12], moves: V, at: [f32; 3], angle: f32) -> [[f32; 2]; 2] {
    let [x, y, z] = at;
    let step = moves.numbers();
    let [ax, ay, az] = placed(world, x, y, z);
    let [bx, by, bz] = placed(world, x + step[0], y + step[1], z + step[2]);
    let depth = |z: f32| k.one / if z.abs() > k.tiny { z } else { k.no_depth };
    let (b, a) = (depth(bz), depth(az));
    let (dx, dy) = (ax * a - bx * b, ay * a - by * b);
    let square = dy * dy + dx * dx;
    let way = if square.abs() > k.tiny {
        let per = k.one / square.sqrt();
        [dx * per, dy * per, per * 0.0]
    } else {
        [0.0, 1.0, 0.0]
    };
    let (sine, cosine) = sine_cosine(k, angle);
    let x = (way[1] * -sine + way[0] * cosine) + way[2] * 0.0;
    let y = (way[0] * sine + way[1] * cosine) + way[2] * 0.0;
    let z = way[2];
    [[y - z * 0.0, x], [z * 0.0 - x, y]]
}

/// The records that this call may write, if any: where, and how many bytes.
pub(super) fn records(m: Machine) -> Option<(u64, usize)> {
    let game = Game(m.memory);
    let builder = Some(m.general(RCX)).filter(|at| *at != 0)?;
    let (group, out) = (game.address(builder), game.address(builder + 0x70));
    let count = if group == 0 || out == 0 { 0 } else { (m.general(R8) as i32).min(game.int(group + COUNT)) };
    (count > 0).then(|| (out, count as usize * RECORD))
}
/// The function 0xb4aa40, without its return. false: nothing was done, the game's own is to run.
pub(super) fn build(m: Machine) -> bool {
    static CONSTANTS: OnceLock<Constants> = OnceLock::new();
    let game = Game(m.memory);
    let on_stack = |i: u64| m.memory.get::<u64>(m.stack() + 0x28 + 8 * i);
    let draw = m.general(RDX);
    let builder = m.general(RCX);
    let group = game.address(builder);
    let call = Call {
        game,
        k: CONSTANTS.get_or_init(|| Constants::read(game)),
        builder,
        group,
        draw,
        track: m.general(R9),
        repeats: on_stack(0) as u8 != 0,
        light: f32::from_bits(on_stack(1) as u32),
    };
    call.build(m.general(R8) as i32)
}
struct Call {
    game: Game,
    k: &'static Constants,
    builder: u64,
    group: u64,
    draw: u64,
    track: u64,
    repeats: bool,
    light: f32,
}
impl Call {
    fn build(&self, asked: i32) -> bool {
        let &Self { game, k, group, draw, repeats, .. } = self;
        let flags = game.bits(draw + 0xc);
        let bit = |i: u32| flags >> i & 1 != 0;
        let kinds = [if bit(25) { Kind::Curve } else if bit(4) { Kind::Sheet } else { Kind::Plain }, if bit(4) { Kind::Sheet } else { Kind::Plain }];
        let sheets = [0, 1].map(|which| Sheet::read(game, group, which));
        let divides = |n: i32| n != 0 && n != -1;
        let lap = game.int(group + 0x1a0);
        let period = game.int(group + 0x1a4);
        if !divides(lap) || repeats && !divides(period) || kinds.iter().zip(&sheets).any(|(kind, sheet)| *kind == Kind::Sheet && !sheet.divides()) {
            return false;
        }
        let now = game.int(draw);
        let rounds = if repeats { now / period } else { 0 };
        let all = All {
            sheets,
            kinds,
            how: How { endless: repeats, with_next: bit(21), to_the_end: game.bits(group + 0xe4) >> 27 & 1 != 0 },
            curves: Curves { k, table: Table::at(game, group + CURVES), values: game.number(group + 0xcc), width: game.number(group + 0xbc) },
            in_lap: now % lap,
            rounds,
            period: if rounds > 0 { period } else { 0 },
            speed: game.numbers(group + 0xb0),
            start: game.numbers(group + 0xc0),
        };
        for i in 0..asked.min(game.int(group + COUNT)).max(0) as u64 {
            let out = game.address(self.builder + 0x70).wrapping_add(i * RECORD as u64);
            let particle = game.address(group + PARTICLES).wrapping_add(i * PARTICLE);
            self.record(&all, particle, out);
        }
        true
    }
    fn record(&self, all: &All, p: u64, out: u64) {
        let &Self { game, k, group, draw, .. } = self;
        let of = |at: u64| game.number(p + at);
        let now = game.int(draw).wrapping_sub(all.rounds.wrapping_mul(game.int(group + 0x1a4)));
        let (life, born) = (whole(of(0x2c)), whole(of(0xc)));
        /* a birth that is still to come was in the round before */
        let age = now.wrapping_sub(born);
        let age = if age < 0 { all.period.wrapping_add(age) } else { age };
        if age < 0 || age >= life {
            game.0.set(out + 0x1c, 0u32);
            game.0.set(out, 0u128);
            return;
        }
        let flags = game.bits(draw + 0xc);
        let bit = |i: u32| flags >> i & 1 != 0;
        let group_flags = game.bits(group + 0xe8);
        let seen = if age == 0 { 0 } else { game.bits(out + 0x1c) };
        let time = age as f32;
        let part = time / life as f32;
        let curves = &all.curves;
        let picture = |i: usize| all.sheets[i].picture(all.kinds[i], &all.how, curves, [time, life as f32], game.four(p + 0x50 + 0x10 * i as u64));
        let pictures = [picture(0), picture(1)];

        let size_curve = if bit(2) { curves.value(part, k.c2_5) } else { V::zero() }.numbers();
        let angle = size_curve[2] * of(0x88) + of(0x78);
        let color = self.color(all, game.bits(p + 0x1c), part, bit(27), bit(3));
        let alpha = if bit(8) { curves.value(part, k.c3_5).numbers()[3] } else { 1.0 };
        let (x, y) = (size_curve[0] * of(0x80), size_curve[1] * of(0x84));
        let size = if bit(28) { [x * of(0x70), y * of(0x74)] } else { [x + of(0x70), y + of(0x74)] };
        /* what a speed that grows by one with each step has come to */
        let grown = ((time + k.one) * time) * k.half;
        let mut born_at = game.int(group + 0x1a4).wrapping_mul(all.rounds).wrapping_add(born);
        if all.rounds > 0 && now.wrapping_sub(born) < 0 {
            born_at = born_at.wrapping_sub(game.int(group + 0x1a4));
        }

        let [mut x, mut y, mut z] = game.numbers::<3>(p);
        if group_flags >> 22 & 1 != 0 && game.int(group + 0x490) > 0 {
            let table = Table::at(game, group + CURVES);
            let at = born_at.wrapping_sub(game.int(group + 0x48c)) as f32 / game.int(group + 0x490) as f32 * table.width as f32;
            let [a, b, c, _] = table.between(k, at, 7.5).numbers();
            (x, y, z) = (a * x, b * y, c * z);
        }
        /* how far it came by its own speed, and by the group's; both slow down for some time */
        let group_speed = game.four(draw + 0x18) * V::all(game.number(group + 0x184));
        let mut carried = (group_speed & k.xyz).square().sqrt() * k.per_3000;
        let (slow, speed) = (of(0x3c), of(0x4c));
        let (mut loss, mut slows_for, mut less) = (slow, life as f32, 0.0);
        let far;
        if !(slow < 0.0 || slow > 0.0) {
            far = speed * time;
            carried *= time;
        } else {
            if bit(19) {
                (slows_for, loss) = (slow, speed);
            } else {
                slows_for = game.number(group + 0xc);
            }
            let end = loss / speed * carried;
            let per = k.one / slows_for;
            less = loss * per;
            let carried_less = end * per;
            if !(time >= slows_for) || bit(20) {
                far = speed * time - less * grown;
                carried = carried * time - carried_less * grown;
            } else {
                let until = ((slows_for + k.one) * slows_for) * k.half;
                let after = time - slows_for;
                far = (slows_for * speed - until * less) + (speed - loss) * after;
                carried = (carried * slows_for - until * carried_less) + (carried - end) * after;
            }
        }
        x += far * of(0x10);
        y += far * of(0x14);
        z += far * of(0x18);

        let turn = if group_flags >> 26 & 1 != 0 {
            k.no_turn
        } else {
            let (place, turn) = self.source(all, bit(1), age, born_at);
            let [a, b, c] = Rows::of(k, turn).placed(x, y, z);
            let place = place.numbers();
            (x, y, z) = (a + place[0], b + place[1], place[2] + c);
            turn
        };
        let pull: [f32; 3] = game.numbers(p + 0x20);
        x += grown * pull[0];
        y += grown * pull[1];
        z += grown * pull[2];
        if bit(5) {
            [x, y, z] = Rows::of(k, curves.turn(part)).placed(x, y, z);
        }

        let scale = (game.four(draw + 0x40) * game.four(game.address(draw + 0x38))).numbers();
        let place = self.placed(bit(0), bit(27), time, born);
        let moves = if bit(7) {
            /* the way that it goes now */
            let speed = if !(time >= slows_for) {
                speed - time * less
            } else {
                let speed = speed - loss;
                if speed > k.slowest { speed } else { k.slowest }
            };
            let [a, b, c] = Rows::of(k, turn).turned(speed * of(0x10), speed * of(0x14), speed * of(0x18));
            let (a, b, c) = (time * pull[0] + a, time * pull[1] + b, time * pull[2] + c);
            let [a, b, c] = match &place {
                Placed::Track(pose) => Rows::of(k, pose.turn).turned(a, b, c),
                Placed::Matrix(matrix) => turned(matrix, a, b, c),
            };
            let own = |i: usize| (time * all.speed[i]) + all.start[i];
            V::new(own(0) + a, own(1) + b, own(2) + c, 0.0) * k.thousand
        } else {
            V::zero()
        };
        (x, y, z) = (x * scale[0], y * scale[1], z * scale[2]);
        let [x, y, z] = match &place {
            Placed::Track(pose) => {
                let (at, [a, b, c]) = (pose.place.numbers(), Rows::of(k, pose.turn).placed(x, y, z));
                [at[0] + a, at[1] + b, at[2] + c]
            }
            Placed::Matrix(matrix) => placed(matrix, x, y, z),
        };

        let mut push: [f32; 3] = std::array::from_fn(|i| (grown * all.speed[i] + all.start[i] * time) * scale[i]);
        if bit(24) {
            push = turned(&game.numbers(game.address(draw + 0x28)), push[0], push[1], push[2]);
        }
        let group_speed = group_speed.numbers();
        let at = [(x + push[0]) + group_speed[0] * carried, (y + push[1]) + group_speed[1] * carried, (z + push[2]) + group_speed[2] * carried];
        let color = self.light(color);
        let world: [f32; 12] = game.numbers(game.address(draw + 0x30));
        let in_world = placed(&world, at[0], at[1], at[2]);
        let lies = if bit(7) { along(k, &world, moves, at, angle) } else { [[1.0, 0.0], [0.0, 1.0]] };
        let alpha = if bit(8) && alpha > k.per_byte { alpha } else { k.per_byte };

        let put = |to: u64, values: &[f32]| values.iter().zip(0..).for_each(|(value, i)| game.set(out + to + 4 * i, *value));
        game.set_four(out, color);
        put(0x10, &at);
        game.0.set(out + 0x1c, seen | 1);
        put(0x20, &in_world);
        put(0x2c, &[1.0, size[0], size[1], angle, alpha]);
        let [first, second] = &pictures;
        for (to, v) in [(0x40, first.place), (0x50, first.next), (0x60, second.place), (0x70, second.next)] {
            game.set_four(out + to, v);
        }
        put(0x80, &[first.part[0], first.part[1], second.part[0], second.part[1]]);
        game.0.set(out + 0x90, 0u128);
        game.0.set(out + 0xa0, 0u128);
        for (to, [a, b]) in [(0xb0, lies[0]), (0xc0, lies[1])] {
            put(to, &[a, b, 0.0, 0.0]);
        }
    }
    /// The colour that a particle was given, with its curve, as the light that it stands for.
    fn color(&self, all: &All, given: u32, part: f32, times: bool, plus: bool) -> V {
        let &Self { game, k, .. } = self;
        let given = given.to_le_bytes();
        // SAFETY: the same bytes.
        let order: [u8; 16] = unsafe { std::mem::transmute(k.color_order.0) };
        let given = order.map(|from| if from & 0x80 != 0 { 0 } else { given[usize::from(from & 3)] });
        // SAFETY: the same bytes.
        let given = V(unsafe { std::mem::transmute::<[u8; 16], __m128>(given) }).to_numbers() * V::all(k.per_byte);
        let curve = || all.curves.value32(part, k.c4_5);
        let color = if times {
            curve() * given
        } else if plus {
            curve() + given
        } else {
            given
        };
        /* the game fills these when it starts */
        let (light, low, high) = (IMAGE + 0x1c9_19b0, game.four(IMAGE + 0x1c9_1db0), game.four(IMAGE + 0x1c9_1dc0));
        let steps = (high * color).max(low).min(high).to_integers().integers();
        let of = |i: usize| game.number(light.wrapping_add((i64::from(steps[i]) * 4) as u64));
        V::new(of(0), of(1), of(2), color.numbers()[3])
    }
    /// The particle's colour in the light of the scene.
    fn light(&self, color: V) -> V {
        let &Self { game, k, group, draw, .. } = self;
        let flags = game.bits(group + 0xe0);
        let tint = game.four(game.address(draw + 0x38) + 0x10);
        let light = if flags >> 12 & 1 != 0 {
            V::all(game.number(group + 0x178)) * tint
        } else if flags >> 25 & 1 != 0 {
            k.white
        } else {
            tint
        };
        let [r, g, b, _] = light.numbers();
        let by = |x: f32| if game.bits(group + 0xe8) >> 10 & 1 != 0 { x } else { x * self.light };
        V::new(by(r), by(g), by(b), game.number(draw + 8)) * color
    }
    /// Where the group was when the particle came out of it.
    fn source(&self, all: &All, moves: bool, age: i32, born_at: i32) -> (V, V) {
        let &Self { game, k, group, .. } = self;
        if !moves {
            let [x, y, z] = game.numbers(group + 0x90);
            return (V::new(x, y, z, 1.0), game.four(group + 0xa0));
        }
        let (from, per, once) = (game.four(group + 0x380), game.four(group + 0x390), game.four(group + 0x3a0));
        let round = V::all(all.in_lap.wrapping_sub(age) as f32) * per + k.phase;
        let round = round - round.floor();
        let single = (V::all(born_at as f32) - from) * per;
        let [place, turn, ..] = (single & once | once.and_not(round)).numbers();
        let turn = all.curves.value32(turn, k.three_halves);
        let square = turn.square();
        (all.curves.value32(place, k.half), if square > 0.0 { V::all(1.0 / square.sqrt()) * turn } else { turn })
    }
    fn placed(&self, tracked: bool, open: bool, age: f32, born: i32) -> Placed {
        let &Self { game, k, group, draw, track, .. } = self;
        if tracked && track == 0 {
            return Placed::Track(Pose { place: V::zero(), turn: V::zero() });
        }
        let (pace, end) = (game.number(group + 8), game.number(group + 0x4ac));
        let time = age * pace + born as f32;
        if tracked && (time >= end || !(pace >= k.one)) {
            let length = unsafe { _mm_cvttss_si64(_mm_set_ss(game.number(group + 4))) } as u32;
            return Placed::Track(Pose::at(game, k, track, if time < end { time } else { end }, length, open));
        }
        Placed::Matrix(game.numbers(game.address(draw + 0x28)))
    }
}
/// What is the same for all particles of a call.
struct All {
    sheets: [Sheet; 2],
    kinds: [Kind; 2],
    how: How,
    curves: Curves<'static>,
    in_lap: i32,
    rounds: i32,
    /// 0 in the first round.
    period: i32,
    /// Of the group, and where it began.
    speed: [f32; 3],
    start: [f32; 3],
}
