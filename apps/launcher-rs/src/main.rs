#![cfg_attr(windows, windows_subsystem = "windows")]
//! The launcher of Project Chaldea.
//!   fgo-launcher-rs [--bin <dir>] [--config <launcher.cfg>] [--lang fr] [--start]      --start presses Play at once (shortcuts)
//!   fgo-launcher-rs --update-english          only checks and installs the English pack; result in the exit code and on stdout
//!   fgo-launcher-rs --prepare [<folder|archive> | --game=<folder|archive>]  makes the game ready without a window (core/hosted.rs)
//!   fgo-launcher-rs --play                    plays without a window of ours, until the game ends
//!   self-test, starts nothing: --screenshot <png> [--page home|settings|masters|install|credits|loading|preparing] [--tab n] [--size WxH]
use eframe::egui::{self, ViewportBuilder, ViewportCommand};
use fgo_launcher::{
    core::{config::{Config, Layout}, english, game, hosted, launch::Stage},
    ui::{App, Lang, Page, theme},
};
use std::{
    io::Write,
    path::{Path, PathBuf},
    sync::{
        Arc,
        atomic::{AtomicU32, Ordering},
    },
};

struct Shot {
    app: App,
    file: PathBuf,
    frame: u32,
    done: Arc<AtomicU32>,
}
impl eframe::App for Shot {
    fn ui(&mut self, ui: &mut egui::Ui, frame: &mut eframe::Frame) {
        self.app.ui(ui, frame);
        self.frame += 1;
        if self.frame == 4 {
            let (file, done, ctx) = (self.file.clone(), self.done.clone(), ui.ctx().clone());
            ui.ctx().send_viewport_cmd(ViewportCommand::Screenshot(egui::ScreenshotCallback::new(move |picture: Arc<egui::ColorImage>| {
                let bytes: Vec<u8> = picture.pixels().iter().flat_map(|c| [c.r(), c.g(), c.b()]).collect();
                let saved = image::save_buffer(&file, &bytes, picture.resolution()[0] as u32, picture.resolution()[1] as u32, image::ColorType::Rgb8);
                done.store(if saved.is_ok() { 1 } else { 2 }, Ordering::SeqCst);
                ctx.request_repaint();
            })));
        }
        if self.done.load(Ordering::SeqCst) != 0 || self.frame > 400 {
            ui.ctx().send_viewport_cmd(ViewportCommand::Close);
        }
        ui.ctx().request_repaint();
    }
}

fn main() -> std::process::ExitCode {
    let args: Vec<String> = std::env::args().collect();
    let list = args.clone();
    let option = move |name: &str| list.iter().position(|a| a == name).and_then(|i| list.get(i + 1)).cloned();
    let here = std::env::current_exe().ok().and_then(|p| p.parent().map(Path::to_owned)).unwrap_or_else(|| ".".into());
    let layout = Layout::new(&option("--bin").map(PathBuf::from).unwrap_or(here), option("--config").map(PathBuf::from).as_deref());
    if args.iter().any(|a| a == "--update-english") {
        let result = Config::load(&layout).and_then(|cfg| english::update(&cfg, &english::Source::default(), true, &|s| println!("{s:?}")));
        println!("{result:?}");
        return if result.is_ok() { 0.into() } else { 1.into() };
    }
    /* a program of the "windows" kind has no console, but another launcher reads what is printed */
    let say = |line: String| {
        let mut out = std::io::stdout().lock();
        let _ = writeln!(out, "{line}").and_then(|()| out.flush());
    };
    let joined = args.iter().find_map(|a| a.strip_prefix("--game=").map(PathBuf::from));
    if args.iter().any(|a| a == "--prepare") {
        let source = joined.or(option("--prepare").filter(|a| !a.starts_with("--")).map(PathBuf::from));
        return if hosted::prepare(source.as_deref(), &layout, &say) { 0.into() } else { 1.into() };
    }
    if args.iter().any(|a| a == "--play") {
        return match hosted::play(&layout) {
            Ok(end) if !end.is_problem() => 0.into(),
            Ok(end) => {
                say(format!("The game ended with a problem: {end:?}"));
                1.into()
            }
            Err(why) => {
                say(why);
                1.into()
            }
        };
    }
    let lang = match option("--lang").as_deref() {
        Some("fr") => Lang::Fr,
        _ => Lang::En,
    };
    let shot = option("--screenshot").map(PathBuf::from);
    let size = option("--size").and_then(|s| s.split_once('x').and_then(|(w, h)| Some([w.parse().ok()?, h.parse().ok()?]))).unwrap_or([1180.0f32, 720.0]);
    let icon = eframe::icon_data::from_png_bytes(include_bytes!("../../../packaging/linux/fgo-arcade.png")).unwrap_or_default();
    let viewport = ViewportBuilder::default().with_title("Project Chaldea").with_app_id("fgo-arcade-launcher").with_inner_size(size).with_min_inner_size([960.0, 600.0]).with_icon(icon);
    let options = eframe::NativeOptions { viewport, centered: true, multisampling: 4, ..Default::default() };
    let done = Arc::new(AtomicU32::new(0));
    let starting = args.iter().any(|a| a == "--start");
    let result = eframe::run_native("fgo-arcade-launcher", options, {
        let (done, shot) = (done.clone(), shot.clone());
        Box::new(move |cc| {
            theme::install_fonts(&cc.egui_ctx);
            cc.egui_ctx.set_theme(egui::Theme::Dark);
            let mut app = App::new(layout, lang);
            match option("--page").as_deref() {
                Some("home") => app.open(Page::Home),
                Some("settings") => app.open(Page::Settings),
                Some("masters") => app.open(Page::Masters),
                Some("install") => app.open(Page::Install),
                Some("credits") => app.open(Page::Credits),
                Some("loading") => app.preview_stage = Some(Stage::GameData),
                Some("preparing") => app.preview_game = Some(game::Status::Compiling(118, 267)),
                _ => {}
            }
            if let Some(tab) = option("--tab").and_then(|t| t.parse().ok()) {
                app.set_tab(tab);
            }
            if shot.is_none() {
                app.check_english(&cc.egui_ctx, false);
            }
            if shot.is_none() && starting {
                app.play();
            }
            Ok(match shot {
                Some(file) => {
                    app.frozen = Some(12.0);
                    Box::new(Shot { app, file, frame: 0, done })
                }
                None => Box::new(app),
            })
        })
    });
    if result.is_err() || (shot.is_some() && done.load(Ordering::SeqCst) != 1) { 1.into() } else { 0.into() }
}
