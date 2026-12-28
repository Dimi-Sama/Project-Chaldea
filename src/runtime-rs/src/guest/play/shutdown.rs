//! The game's end. It destroys its graphics before things that still use them, and stops on a null address: here the same
//! functions of it run in the order that works. What they have left to do is never left out.
use super::{super::eh::machine::RDX, IMAGE, Turn, few, image, say};
use std::cell::Cell;

#[derive(Default)]
pub(super) struct State {
    begun: Cell<bool>,
    /// The named resources were released before the graphics.
    resources_done: Cell<bool>,
    /// The game's manager of sprites has ended, and all sprites with it.
    sprites_gone: Cell<bool>,
    pool_noted: Cell<bool>,
    counted_noted: Cell<bool>,
}

/// The items of a battle: an object of the game that is there from its start to its end, and their models in it.
const ITEMS: u64 = image(0x1c7_c6f0);
const ITEMS_TABLE: u64 = image(0x13e_a598);
/// The named resources; the graphics object that they are taken from.
const RESOURCES: u64 = image(0x1c1_5b80);
const GRAPHICS: u64 = image(0x1cb_0220);
const SPRITES: u64 = image(0x1f0_b5f8);
const SPRITE_COUNT: u64 = image(0x1f0_b5e8);
/// The game's five pools of memory, and where each one says what it has.
const POOLS: u64 = image(0x1c8_1a40);
const POOL_BYTES: u64 = 0x38;
const POOL_MEMORY: u64 = 0x28;
/// Who has the counted objects.
const COUNTED: u64 = image(0x1f0_b7b0);

/// The models of a battle that did not end are released by the object's own function, while the graphics are there.
pub(super) fn begin(t: Turn) {
    t.play.shutdown.begun.set(true);
    if !t.play.choices.shutdown_order {
        return;
    }
    let table = t.get64(ITEMS);
    if table != ITEMS_TABLE {
        return say!(t, "portable.shutdown items: the static TaskGameItem is not in place (vtable {:x}): not touched", super::in_image(table));
    }
    let held = || (0..99).filter(|i| t.get64(ITEMS + 0x208 + 0x58 * i) != 0).count() as u32;
    let before = held();
    if before == 0 {
        return say!(t, "portable.shutdown items: the static TaskGameItem holds no model handle");
    }
    t.call(t.get64(ITEMS_TABLE + 0x18).wrapping_sub(IMAGE), &[ITEMS]);
    let left = held();
    t.play.count(|c| c.shutdown_items = before.wrapping_sub(left));
    say!(
        t,
        "portable.shutdown items: the static TaskGameItem held {before} model handles (closed during a battle); its own release 0xa2e870 ran before the graphics shutdown, {left} left; pass={}",
        t.pass()
    );
}

pub(super) fn order(t: Turn, function: u32) -> bool {
    let state = &t.play.shutdown;
    if !t.play.choices.shutdown_order || !state.begun.get() {
        return false;
    }
    match function {
        /* the graphics object ends: before it, once, the resources */
        0xbf_7eb0 => {
            let resources = t.get64(RESOURCES);
            if !state.resources_done.get() && resources != 0 && t.get64(GRAPHICS) != 0 && t.called_by(0xbf_81e0, 0x2d6) {
                let entries = t.get64(resources + 8);
                state.resources_done.set(true);
                t.call(0x28_69b0, &[]);
                say!(
                    t,
                    "portable.shutdown order: registry emptied by the image's own 0x2869b0 before the graphics object is destroyed: {entries} entries released, registry pointer now {:x}, graphics object {:x}; pass={}",
                    t.get64(RESOURCES),
                    t.get64(GRAPHICS),
                    t.pass()
                );
            }
            false
        }
        /* and when the game comes to them, there are none: it would read them all the same */
        0x28_69b0 => {
            if !state.resources_done.get() || t.get64(RESOURCES) != 0 || !t.called_by(0x27_a360, 0x102) {
                return false;
            }
            say!(
                t,
                "portable.shutdown order: the original's own call of 0x2869b0 finds the registry already emptied (pointer 0): nothing left to release"
            );
            t.leave()
        }
        0xd3_d580 => {
            state.sprites_gone.set(true);
            false
        }
        /* a counted object is released after its manager ended, and all of them with it: only the reference is left to clear */
        0xd4_7c90 => {
            let reference = t.this();
            if reference == 0 || t.get64(reference) == 0 || t.get64(COUNTED) != 0 {
                return false;
            }
            if !state.counted_noted.replace(true) {
                say!(t, "portable.shutdown order: a counted object is released after its manager ended: nothing left to release, reference cleared");
            }
            t.set64(reference, 0);
            t.leave()
        }
        /* a block goes back to a pool that has ended: its memory went with it. The game asks when it takes one, not here */
        0xaa_1fb0 => {
            let (pool, block) = (t.this() as u32, t.m.general(RDX));
            if pool >= 5 || block == 0 || t.get64(POOLS + u64::from(pool) * POOL_BYTES + POOL_MEMORY) != 0 {
                return false;
            }
            if !state.pool_noted.replace(true) {
                say!(t, "portable.shutdown order: a block of memory pool {pool} is given back after the pool ended: nothing left to release");
            }
            t.leave()
        }
        /* a sprite is released after all of them were: only its number is left to clear */
        _ => {
            let sprite = t.this();
            if !state.sprites_gone.get() || sprite == 0 || t.get32(sprite) == u32::MAX || t.get64(SPRITES) != 0 || t.get64(SPRITE_COUNT) != 0 {
                return false;
            }
            if few(&t.play.noted.sprites, 12) {
                say!(
                    t,
                    "portable.shutdown order: static sprite handle {:x} still names set {} after the image's sprite manager shutdown destroyed its table: nothing left to release, handle cleared (caller {:x})",
                    super::in_image(sprite),
                    t.get32(sprite),
                    t.caller() as u32
                );
            }
            t.play.count(|c| c.shutdown_sprites = c.shutdown_sprites.wrapping_add(1));
            t.set32(sprite, u32::MAX);
            t.leave()
        }
    }
}
