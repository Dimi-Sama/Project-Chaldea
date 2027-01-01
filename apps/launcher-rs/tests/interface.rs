//! The pages driven by key presses, without a window.
use eframe::egui::{self, Event, Key, Modifiers, RawInput, Rect, pos2, vec2};
use fgo_launcher::{
    core::{config::Layout, ini::Ini, masters::{self, State, Store}},
    ui::{App, Lang, Page, theme},
};
use std::{fs, path::PathBuf};

struct Rig {
    ctx: egui::Context,
    app: App,
    time: f64,
    root: PathBuf,
    layout: Layout,
}
impl Rig {
    fn new(name: &str) -> Self {
        let root = std::env::temp_dir().join(format!("fgo-ui-{name}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("bin")).unwrap();
        fs::create_dir_all(root.join("App")).unwrap();
        fs::write(root.join("App/ago.exe"), vec![0u8; 16]).unwrap();
        let layout = Layout::new(&root.join("bin"), Some(&root.join("isolated/config/launcher.cfg")));
        fs::create_dir_all(root.join("isolated/config")).unwrap();
        fs::write(&layout.config, format!("profiles={}\n", root.join("isolated/profiles").display())).unwrap();
        let ctx = egui::Context::default();
        theme::install_fonts(&ctx);
        let app = App::new(layout.clone(), Lang::En);
        let mut rig = Self { ctx, app, time: 0.0, root, layout };
        rig.frame(vec![]);
        rig
    }
    fn frame(&mut self, events: Vec<Event>) {
        self.time += 0.2;
        let input = RawInput { screen_rect: Some(Rect::from_min_size(pos2(0.0, 0.0), vec2(1180.0, 720.0))), time: Some(self.time), focused: true, events, ..Default::default() };
        self.ctx.run_ui(input, |ui| self.app.scene(ui)).textures_delta.clear();
    }
    fn press(&mut self, keys: &[Key]) {
        for &key in keys {
            let event = |pressed| Event::Key { key, physical_key: None, pressed, repeat: false, modifiers: Modifiers::NONE };
            self.frame(vec![event(true)]);
            self.frame(vec![event(false)]);
        }
    }
    fn setting(&self, section: &str, key: &str) -> Option<String> {
        let file = if section.is_empty() { self.layout.config.clone() } else { self.layout.settings() };
        Ini::read(&file).unwrap().get(section, key).map(str::to_owned)
    }
}
impl Drop for Rig {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.root);
    }
}
use Key::{ArrowDown as Down, ArrowLeft as Left, ArrowRight as Right, Enter, Escape, PageDown};

#[test]
fn settings_are_changed_with_the_keyboard_and_saved_at_once() {
    let mut r = Rig::new("settings");
    r.press(&[Down, Enter]); /* Home -> Settings */
    r.press(&[Right]);
    assert_eq!(r.setting("", "render_mode").as_deref(), Some("hdtv720"), "the one after automatic");
    r.press(&[Down, Right, Right]); /* upscaling: fsr1, fsr2; the quality row appears below */
    assert_eq!(r.setting("graphics", "upscaler").as_deref(), Some("fsr2"));
    r.press(&[Down, Left]);
    assert_eq!(r.setting("graphics", "upscalerQuality").as_deref(), Some("native"));
    r.press(&[Down, Right]);
    assert_eq!(r.setting("graphics", "targetFps").as_deref(), Some("90"));
    r.press(&[PageDown, PageDown, Down, Left]); /* Sound: volume */
    assert_eq!(r.setting("audio", "volume").as_deref(), Some("95"));
    assert_eq!(r.setting("audio", "sound"), None, "an untouched setting is not written");
    r.press(&[Escape, Escape]);
}

#[test]
fn every_page_draws_without_a_game() {
    for page in [Page::Home, Page::Settings, Page::Masters, Page::Install] {
        let mut r = Rig::new(&format!("page-{page:?}"));
        fs::remove_file(r.root.join("App/ago.exe")).unwrap();
        r.app.open(page);
        r.press(&[Down, Down]);
    }
}

#[test]
fn a_new_version_is_offered_with_what_is_in_it() {
    let mut r = Rig::new("update");
    r.app.offer_update("9.9.9".into(), vec!["One".into(), "A long one that needs more than a line: ".repeat(4)]);
    r.press(&[Enter]); /* too early: meant for the page */
    r.press(&[Escape]); /* later */
    r.press(&[Down, Enter, Right]); /* the page has the keys again: Settings */
    assert_eq!(r.setting("", "render_mode").as_deref(), Some("hdtv720"));
}

#[test]
fn a_master_is_renamed_from_its_page() {
    let mut r = Rig::new("masters");
    let profiles = r.root.join("isolated/profiles");
    let slots = masters::profiles(profiles.to_str().unwrap()).unwrap();
    let id = slots.create("Old", 0x1234, 1_791_970_000).unwrap();
    r.app.open(Page::Masters);
    r.press(&[Right, Right, Enter]); /* the third button */
    r.frame(vec![]); /* the field takes the focus */
    r.frame(vec![Event::Text(" name".into())]);
    r.press(&[Enter]);
    let store = Store { root: profiles.to_string_lossy().into_owned() };
    let list = store.list().unwrap();
    assert_eq!((list.len(), list[0].id.as_str(), list[0].label.as_str(), list[0].state), (1, id.as_str(), "Old name", State::Empty));
    assert!(store.backup(&id).unwrap_err().contains("nothing to copy") && store.backups(&id).unwrap().is_empty());
    assert!(store.restore(&id, "../../elsewhere").unwrap_err().contains("refused"));
}
