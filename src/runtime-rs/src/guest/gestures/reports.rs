//! What the test of a returning Master tells about the game's side of it: the two tasks that the dialog waits for, and the
//! animation of the player's window. Every read is a checked one.
use super::{Host, IMAGE, say};
use std::fmt::Write;

/// The players of aet animations: a table of sets (0x18 bytes each, the set at +0x10) and how many there are.
const SETS: u64 = IMAGE + 0x1bf_4f58;
const WAITED_FOR: [u64; 2] = [IMAGE + 0x1c5_8700, IMAGE + 0x1c3_d450];
const PAUSED: u64 = IMAGE + 0x1c1_5405;
/// What the dialog's own start asks for (task +0x118): a sprite set and an aet set for each.
const WANTED: [&str; 4] = ["SEL_MAIN_MENU", "SEL_AIMEINFO", "SP_CMN", "RANK_CMN"];
const SCENE: &[u8] = b"sel_aimeinfo_main";

pub struct Reports {
    sample: [u64; 10],
    samples: u32,
    /// The animation's state, handle, flags and scene, as last told.
    animation: [u64; 4],
    lines: u32,
    told_at: u32,
    /// The animation's states for which the sets were told.
    told: u32,
}
/// An animation, at its handle.
#[derive(Default)]
struct Handle {
    refs: u32,
    scene: i32,
    layer: u64,
    range: [f32; 2],
    flags: u32,
    speed: f32,
    frame: f32,
}
impl Handle {
    fn read(host: &Host, at: u64) -> Option<Self> {
        if at == 0 {
            return Some(Self { scene: -2, ..Self::default() });
        }
        Some(Self {
            refs: host.get32(at)?,
            scene: host.get32(at + 0x14)? as i32,
            layer: host.get64(at + 0x28)?,
            range: host.floats(at + 0x30)?,
            flags: host.get32(at + 0x38)?,
            speed: f32::from_bits(host.get32(at + 0x78)?),
            frame: f32::from_bits(host.get32(at + 0x8c)?),
        })
    }
}
/// A set of scenes.
struct Set {
    loaded: u8,
    refs: i32,
    scenes: u64,
    count: i32,
}
impl Set {
    fn read(host: &Host, at: u64) -> Option<Self> {
        Some(Self { loaded: host.get8(at + 0x10)?, refs: host.get32(at + 0x14)? as i32, scenes: host.get64(at + 0x20)?, count: host.get32(at + 0x28)? as i32 })
    }
    /// The name of a scene, if it is of a length that is wanted.
    fn name(&self, host: &Host, scene: u64, wanted: impl Fn(u64) -> bool) -> Option<Vec<u8>> {
        let range = self.scenes + scene * 0x90 + 0x80;
        let (from, to) = (host.get64(range)?, host.get64(range + 8)?);
        let bytes = to.checked_sub(from).filter(|n| from != 0 && wanted(*n))?;
        host.text(from, bytes as usize)
    }
}
/// Up to its NUL.
fn shown(text: &[u8]) -> String {
    String::from_utf8_lossy(text.split(|c| *c == 0).next().unwrap_or_default()).into_owned()
}
/// A text of the game's: in place or behind a pointer, its length at +0x10, its room at +0x18.
fn string(host: &Host, at: u64) -> String {
    let (Some(bytes), Some(room)) = (host.get64(at + 0x10), host.get64(at + 0x18)) else { return "<unreadable>".into() };
    if bytes > 63 {
        return format!("<size {bytes}>");
    }
    let data = if room > 15 { host.get64(at) } else { Some(at) };
    let Some(data) = data else { return "<pointer unreadable>".into() };
    host.text(data, bytes as usize).map_or_else(|| format!("<{bytes} bytes unreadable at {data:x}>"), |text| shown(&text))
}

impl Reports {
    pub fn new() -> Self {
        Self { sample: [0; 10], samples: 0, animation: [u64::MAX; 4], lines: 0, told_at: 0, told: 0 }
    }
    pub fn sample(&self) -> [u64; 10] {
        self.sample
    }
    /// The dialog waits (state 0x28) for two of the game's tasks, and for the window to have left (+0x1108).
    pub fn waiting(&mut self, host: &Host, task: u64) {
        let read = || {
            let mut sample = [0; 10];
            for (i, (at, state)) in WAITED_FOR.into_iter().zip([0x80, 0x84]).enumerate() {
                let own = [host.get32(at + 0x68)?, host.get32(at + 0x18)?, host.get32(at + 0x1c)?, host.get32(at + state)?];
                sample[4 * i..4 * i + 4].copy_from_slice(&own.map(u64::from));
            }
            sample[8] = host.get64(task + 0x138).filter(|object| *object != 0)?;
            sample[9] = host.get8(sample[8] + 0x1108)?.into();
            Some(sample)
        };
        let Some(sample) = read().filter(|s| self.samples == 0 || *s != self.sample) else { return };
        self.sample = sample;
        self.samples += 1;
        if self.samples <= 32 {
            let ([a, b, c, d, e, f, g, h, object, busy], pass) = (sample, host.passes());
            say!(
                host,
                "portable.returning_wait frame={pass} SEL_CARD_UTIL[flags68={a:x} state18={b} pending1c={c} state80={d}] CONTENT_PR[flags68={e:x} state18={f} pending1c={g} state84={h}] object={object:x} busy1108={busy} (read-only; no completion supplied)"
            );
        }
    }
    /// The window that comes, stays and goes: its player is at +0xe10 of the task's object (+0x138).
    pub fn animation(&mut self, host: &Host, task: u64, task_state: u32) {
        let read = || {
            let player = host.get64(task + 0x138).filter(|object| *object != 0)? + 0xe10;
            let at = host.get64(player)?;
            let [state, flags, looped] = [0x2f8, 0x2fa, 0x2d0].map(|o| host.get8(player + o));
            Some((player, at, [state?, flags?, looped?, host.get8(PAUSED)?], Handle::read(host, at)?))
        };
        let Some((player, at, [state, flags, looped, paused], handle)) = read() else { return };
        let pass = host.passes();
        let now = [state.into(), at, handle.flags.into(), u64::from(paused) | u64::from(flags) << 8 | u64::from(handle.scene as u32) << 16];
        if now == self.animation && !(state == 5 && pass >= self.told_at.wrapping_add(120)) {
            return;
        }
        (self.animation, self.told_at) = (now, pass);
        self.lines += 1;
        if self.lines > 160 {
            return;
        }
        let [scene, current, entry, stay, leave] = [0x10, 0x2d8, 0x50, 0x70, 0x90].map(|o| string(host, player + o));
        let Handle { refs, scene: id, layer, range: [from, to], flags: own, speed, frame } = handle;
        let [finished, hidden, held, always] = [0, 18, 17, 28].map(|bit| own >> bit & 1);
        say!(
            host,
            "portable.returning_anim pass={pass} task_state={task_state} player={player:x} state={state} flags2fa={flags:x} loop2d0={looped:x} names[scene=\"{scene}\" in=\"{entry}\" loop=\"{stay}\" out=\"{leave}\" current=\"{current}\"] handle={at:x} refs={refs} scene_id={id} layer={layer:x} range=[{from:.2},{to:.2}] frame={frame:.2} speed={speed:.3} hflags={own:x}(finished={finished} hidden={hidden} paused={held} always={always}) global_pause_1c10365={paused} (read-only)"
        );
        /* once for each of its states */
        let bit = 1u32.wrapping_shl(state.into());
        if self.told & bit == 0 {
            self.told |= bit;
            Self::sets(host, task, state, pass);
        }
    }
    /// The sets of scenes that are there, and where the window's own scene is.
    fn sets(host: &Host, task: u64, state: u8, pass: u32) {
        let window = host.get64(task + 0xb8).unwrap_or(0);
        let [own, flags] = [0x14, 0x38].map(|o| if window == 0 { None } else { host.get32(window + o) });
        let (own, flags) = (own.map_or(-2, |id| id as i32), flags.unwrap_or(0));
        let (Some(table), Some(count)) = (host.get64(SETS), host.get64(SETS + 8)) else { return };
        say!(host, "portable.returning_aet pass={pass} player_state={state} sets={count} task_window_handle={window:x} scene_id={own} flags={flags:x}");
        let entry = |i: u64| host.get64(table + i * 0x18 + 0x10);
        let describe = |i: u64| -> String {
            let set = match if i < count { entry(i) } else { None } {
                None => return "no table entry".into(),
                Some(0) => return "entry has no set object".into(),
                Some(at) => Set::read(host, at),
            };
            let Some(set) = set else { return "set object unreadable".into() };
            let mut text = format!("loaded={} refs={} scenes={} [", set.loaded, set.refs, set.count);
            for k in 0..if set.scenes == 0 { 0 } else { set.count.clamp(0, 8) } {
                if text.len() + 48 >= 400 {
                    break; /* long enough for a line */
                }
                let name = set.name(host, k as u64, |n| n <= 39).map_or("?".into(), |name| shown(&name));
                _ = write!(text, "{}{name}", if k == 0 { "" } else { "," });
            }
            text + "]"
        };
        for (name, at) in WANTED.into_iter().zip((task + 0x118..).step_by(8)) {
            let Some(both) = host.get64(at) else {
                say!(host, "portable.returning_aet request {name} unreadable");
                continue;
            };
            let [sprites, aet] = [both, both >> 32].map(|id| id as i32);
            let what = if aet >= 0 { describe(aet as u64) } else { "no aet set".into() };
            say!(host, "portable.returning_aet request {name} sprite_set_id={sprites} aet_set_id={aet}: {what}");
        }
        if own >= 0 {
            say!(host, "portable.returning_aet task window scene set {own}: {}", describe(own as u64));
        }
        let (mut loaded, mut found) = (0, 0);
        for i in 0..count.min(8192) {
            let Some(set) = entry(i).filter(|at| *at != 0).and_then(|at| Set::read(host, at)) else { continue };
            loaded += u32::from(set.loaded != 0);
            for k in 0..if set.scenes == 0 { 0 } else { set.count.clamp(0, 256) } {
                if set.name(host, k as u64, |n| n == SCENE.len() as u64).as_deref() == Some(SCENE) {
                    found += 1;
                    say!(host, "portable.returning_aet scene sel_aimeinfo_main is scene {k} of set {i}: {}", describe(i));
                }
            }
        }
        say!(host, "portable.returning_aet sets with a set object marked loaded={loaded}; sets holding scene sel_aimeinfo_main={found}");
    }
}
