//! Keyboard and controller, reduced to the same few actions.
use eframe::egui::{Context, Key};
use std::time::{Duration, Instant};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Act {
    Up,
    Down,
    Left,
    Right,
    Accept,
    Back,
    PrevTab,
    NextTab,
}

/// Pure keyboard-to-action mapping shared with tests (matches in-game overlay Tab / Shift+Tab).
pub fn key_action(key: Key, shift: bool) -> Option<Act> {
    match key {
        Key::ArrowUp => Some(Act::Up),
        Key::ArrowDown => Some(Act::Down),
        Key::ArrowLeft => Some(Act::Left),
        Key::ArrowRight => Some(Act::Right),
        Key::Enter | Key::Space => Some(Act::Accept),
        Key::Escape => Some(Act::Back),
        Key::PageUp => Some(Act::PrevTab),
        Key::PageDown => Some(Act::NextTab),
        Key::Tab => Some(if shift { Act::PrevTab } else { Act::NextTab }),
        _ => None,
    }
}

#[derive(Default)]
pub struct Pad {
    gilrs: Option<gilrs::Gilrs>,
    held: Option<(Act, Instant)>,
    /// The last action came from a controller: the footer shows its buttons.
    pub active: bool,
}

const FIRST_REPEAT: Duration = Duration::from_millis(380);
const NEXT_REPEAT: Duration = Duration::from_millis(95);

impl Pad {
    /// While the game runs the controller is the game's: the device is released, not just ignored.
    pub fn enable(&mut self, on: bool) {
        if on && self.gilrs.is_none() {
            self.gilrs = gilrs::Gilrs::new().ok();
        } else if !on {
            self.gilrs = None;
            self.held = None;
        }
    }

    pub fn actions(&mut self, ctx: &Context) -> Vec<Act> {
        let mut out: Vec<Act> = ctx.input(|i| {
            const KEYS: [Key; 10] = [
                Key::ArrowUp,
                Key::ArrowDown,
                Key::ArrowLeft,
                Key::ArrowRight,
                Key::Enter,
                Key::Space,
                Key::Escape,
                Key::PageUp,
                Key::PageDown,
                Key::Tab,
            ];
            let tab_shift = i.modifiers.shift
                || i.events.iter().any(|e| matches!(e, eframe::egui::Event::Key { key: Key::Tab, pressed: true, repeat: false, modifiers, .. } if modifiers.shift));
            KEYS.into_iter()
                .filter(|&k| i.key_pressed(k))
                .filter_map(|k| key_action(k, if k == Key::Tab { tab_shift } else { i.modifiers.shift }))
                .collect()
        });
        if !out.is_empty() || ctx.input(|i| i.pointer.any_pressed()) {
            self.active = false;
        }
        let focused = ctx.input(|i| i.focused);
        let Some(g) = &mut self.gilrs else { return out };
        use gilrs::{Axis, Button, EventType};
        let mut direction = None;
        while let Some(event) = g.next_event() {
            if !focused {
                continue; /* drained, so nothing old fires when the window comes back */
            }
            if let EventType::ButtonPressed(button, _) = event.event {
                let act = match button {
                    Button::South | Button::Start => Act::Accept,
                    Button::East => Act::Back,
                    Button::LeftTrigger => Act::PrevTab,
                    Button::RightTrigger => Act::NextTab,
                    _ => continue,
                };
                out.push(act);
                self.active = true;
            }
        }
        for (_, pad) in g.gamepads() {
            let (x, y) = (pad.value(Axis::LeftStickX), pad.value(Axis::LeftStickY));
            direction = direction.or(if pad.is_pressed(Button::DPadUp) || y > 0.6 {
                Some(Act::Up)
            } else if pad.is_pressed(Button::DPadDown) || y < -0.6 {
                Some(Act::Down)
            } else if pad.is_pressed(Button::DPadLeft) || x < -0.6 {
                Some(Act::Left)
            } else if pad.is_pressed(Button::DPadRight) || x > 0.6 {
                Some(Act::Right)
            } else {
                None
            });
        }
        let now = Instant::now();
        match (direction.filter(|_| focused), self.held) {
            (Some(d), Some((h, next))) if d == h => {
                if now >= next {
                    out.push(d);
                    self.held = Some((d, now + NEXT_REPEAT));
                }
            }
            (Some(d), _) => {
                out.push(d);
                self.active = true;
                self.held = Some((d, now + FIRST_REPEAT));
            }
            (None, _) => self.held = None,
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn tab_and_shift_tab_switch_tabs() {
        assert_eq!(key_action(Key::Tab, false), Some(Act::NextTab));
        assert_eq!(key_action(Key::Tab, true), Some(Act::PrevTab));
        assert_eq!(key_action(Key::PageDown, false), Some(Act::NextTab));
        assert_eq!(key_action(Key::PageUp, false), Some(Act::PrevTab));
        assert_eq!(key_action(Key::Enter, false), Some(Act::Accept));
        assert_eq!(key_action(Key::Space, false), Some(Act::Accept));
        assert_eq!(key_action(Key::Escape, false), Some(Act::Back));
        assert_eq!(key_action(Key::A, false), None);
    }
}
