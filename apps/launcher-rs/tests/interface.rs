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
            self.press_mod(key, Modifiers::NONE);
        }
    }
    fn press_mod(&mut self, key: Key, modifiers: Modifiers) {
        let event = |pressed| Event::Key { key, physical_key: None, pressed, repeat: false, modifiers };
        self.frame(vec![event(true)]);
        self.frame(vec![event(false)]);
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
fn settings_allow_stepping_follow_quality_and_amd_gpu() {
    let mut r = Rig::new("settings-follow-amd");
    r.press(&[Down, Enter]); /* Home -> Settings */
    r.press(&[Down, Right, Right]); /* upscaling: fsr1, fsr2; quality row appears */
    assert_eq!(r.setting("graphics", "upscaler").as_deref(), Some("fsr2"));
    r.press(&[Down, Left, Left]); /* quality: quality -> native -> follow */
    assert_eq!(r.setting("graphics", "upscalerQuality").as_deref(), Some("follow"));
    /* down to GPU row: Rate(1), Vsync(2), Display(3), Overlay(4), Gpu(5) */
    r.press(&[Down, Down, Down, Down, Down, Right, Right]); /* auto -> nvidia -> amd */
    assert_eq!(r.setting("graphics", "gpuDevice").as_deref(), Some("amd"));
}

#[test]
fn a_damaged_master_slot_restores_into_a_new_slot() {
    let r = Rig::new("damaged-restore");
    let profiles = r.root.join("isolated/profiles");
    let slots = masters::profiles(profiles.to_str().unwrap()).unwrap();
    let id = slots.create("Hero", 0xabcd, 1_791_970_000).unwrap();
    {
        let (_lock, save) = slots.open(&id).unwrap();
        let mut master = fgo_runtime_rs::local_master::Master { registration: fgo_runtime_rs::local_master::REGISTERED, ..Default::default() };
        master.name[..4].copy_from_slice(b"Rika");
        fgo_runtime_rs::blob::Blobs::write(&save, fgo_runtime_rs::local_master::KEY, &master.encode().unwrap()).unwrap();
    }
    let backup = slots.backup(&id, "manual", 1_791_970_100, false).unwrap().unwrap();
    /* corrupt every file under save/ recursively so the slot is State::Damaged */
    fn corrupt_tree(dir: &std::path::Path) {
        for entry in fs::read_dir(dir).unwrap() {
            let p = entry.unwrap().path();
            if p.is_dir() {
                corrupt_tree(&p);
            } else if p.is_file() {
                fs::write(&p, b"corrupt!").unwrap();
            }
        }
    }
    corrupt_tree(&profiles.join(&id).join("save"));
    let store = Store { root: profiles.to_string_lossy().into_owned() };
    assert_eq!(store.list().unwrap()[0].state, State::Damaged);

    let new_id = store.restore(&id, &backup).unwrap().expect("damaged slot must restore into a new slot");
    assert_ne!(new_id, id);
    let list = store.list().unwrap();
    let restored = list.iter().find(|m| m.id == new_id).expect("restored slot should be listed");
    assert_eq!(restored.state, State::Registered);
    assert_eq!(restored.name, "Rika");
    assert_eq!(restored.label, "Hero");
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

#[test]
fn ui_language_switches_live_and_saves_with_shift_tab() {
    let mut r = Rig::new("ui-language");
    assert_eq!(r.app.lang(), Lang::En);
    r.press(&[Down, Enter]); /* Home -> Settings (tab 0) */
    r.press_mod(Key::Tab, Modifiers::SHIFT); /* wrap tab 0 -> tab 3 */
    /* Tab 3 rows: 0=Game language, 1=Launcher language, 2=Controller, 3=Input config (read-only) */
    r.press(&[Down, Right]);
    assert_eq!(r.setting("", "ui_language").as_deref(), Some("fr"));
    assert_eq!(r.app.lang(), Lang::Fr);
    r.press(&[Right]);
    assert_eq!(r.setting("", "ui_language").as_deref(), Some("en"));
    assert_eq!(r.app.lang(), Lang::En);
    /* Tab moves forward from tab 3 -> tab 0, where Right changes render_mode */
    r.press_mod(Key::Tab, Modifiers::NONE);
    r.press(&[Right]);
    assert_eq!(r.setting("", "render_mode").as_deref(), Some("hdtv720"));
}

#[test]
fn input_config_row_is_read_only_in_settings_tab_3() {
    let mut r = Rig::new("input-config-ro");
    fs::write(&r.layout.config, format!("profiles={}\ninput_config=C:/custom/pad.ini\n", r.root.join("isolated/profiles").display())).unwrap();
    r.app = App::new(r.layout.clone(), Lang::En);
    r.press(&[Down, Enter]); /* Home -> Settings */
    r.press_mod(Key::Tab, Modifiers::SHIFT); /* tab 3 */
    r.press(&[Down, Down, Down, Right, Left, Enter]); /* row 3: Input config */
    assert_eq!(r.setting("", "input_config").as_deref(), Some("C:/custom/pad.ini"));
}

#[test]
fn master_play_time_export_import_and_refusals() {
    let r = Rig::new("export-import");
    let profiles = r.root.join("isolated/profiles");
    let other_profiles = r.root.join("isolated/other-profiles");
    let exports = r.root.join("isolated/exports");
    let store = Store { root: profiles.to_string_lossy().into_owned() };
    let dst_store = Store { root: other_profiles.to_string_lossy().into_owned() };
    let slots = masters::profiles(profiles.to_str().unwrap()).unwrap();

    /* Empty slot refused */
    let empty_id = slots.create("Blank", 0x1111, 1_791_970_000).unwrap();
    assert!(store.export_to(&empty_id, &exports).unwrap_err().contains("empty"));

    /* Registered slot with play time */
    let id = slots.create("Main", 0x2222, 1_791_970_000).unwrap();
    {
        let (_lock, save) = slots.open(&id).unwrap();
        let mut master = fgo_runtime_rs::local_master::Master { registration: fgo_runtime_rs::local_master::REGISTERED, ..Default::default() };
        master.name[..4].copy_from_slice(b"Mash");
        fgo_runtime_rs::blob::Blobs::write(&save, fgo_runtime_rs::local_master::KEY, &master.encode().unwrap()).unwrap();
    }
    slots.note_session(&id, 1_791_970_500, 2 * 3600 + 15 * 60).unwrap();
    let list = store.list().unwrap();
    let main = list.iter().find(|m| m.id == id).unwrap();
    assert_eq!(main.last_played, 1_791_970_500);
    assert_eq!(main.play_seconds, 8100);
    assert_eq!(masters::format_play_time(main.play_seconds), "2h 15m");

    /* In-use slot refused */
    {
        let _lock = slots.open(&id).unwrap();
        assert!(store.export_to(&id, &exports).unwrap_err().contains("in use"));
    }

    /* Export -> import round-trip */
    let exported = store.export_to(&id, &exports).unwrap();
    let exported_path = std::path::Path::new(&exported);
    assert!(exported_path.is_dir());
    let imported_id = dst_store.import_from(exported_path, "Imported").unwrap();
    let imported_list = dst_store.list().unwrap();
    let imported = imported_list.iter().find(|m| m.id == imported_id).unwrap();
    assert_eq!(imported.state, State::Registered);
    assert_eq!(imported.name, "Mash");
    assert_eq!(imported.label, "Imported");

    /* Damaged slot refused */
    fn corrupt_tree(dir: &std::path::Path) {
        for entry in fs::read_dir(dir).unwrap() {
            let p = entry.unwrap().path();
            if p.is_dir() {
                corrupt_tree(&p);
            } else if p.is_file() {
                fs::write(&p, b"corrupt!").unwrap();
            }
        }
    }
    corrupt_tree(&profiles.join(&id).join("save"));
    assert!(store.export_to(&id, &exports).unwrap_err().contains("damaged"));
}

#[test]
fn install_page_bug_report_saves_file() {
    let mut rig = Rig::new("bug-report");
    let sessions = rig.root.join("isolated/sessions");
    let mut cfg = fgo_launcher::core::config::Config::load(&rig.layout).unwrap();
    cfg.sessions = fgo_launcher::core::config::slashes(&sessions);
    cfg.save(None, &rig.layout).unwrap();
    rig.app = App::new(rig.layout.clone(), Lang::En);
    rig.app.open(Page::Install);
    rig.frame(vec![]);
    rig.press(&[Down, Down, Down, Down, Down, Down, Enter]);
    let saved = fs::read_to_string(sessions.join("bug-report.txt")).expect("bug-report.txt not written");
    assert!(saved.contains("Project Chaldea bug report"), "{saved}");
    assert!(saved.contains("Settings:"), "{saved}");
}
