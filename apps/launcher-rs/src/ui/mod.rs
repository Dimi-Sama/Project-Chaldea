//! The launcher window: one painted scene, a menu on the left, driven the same way by mouse, keyboard and controller.
mod credits;
mod input;
mod settings_page;
pub mod theme;

use crate::core::{
    config::{self, Config, ImageProblem, Layout},
    english::{self, Build, Status, Updater},
    game::{self, Preparer, Problem},
    hosted,
    launch::{self, Ended, Outcome, Session, Stage, StartError},
    masters::{self, Master, State, Store},
    settings::Settings,
    update::{self, Place},
    upscalers::{self, Fetcher, Kind},
};
use eframe::egui::{self, Align2, Color32, Context, CursorIcon, Id, Painter, Rect, Sense, Stroke, StrokeKind, Ui, ViewportCommand, WindowLevel, pos2, vec2};
use input::{Act, Pad};
use std::{
    path::PathBuf,
    sync::mpsc::{Receiver, channel},
    time::{Duration, Instant},
};
use theme::*;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Lang {
    Fr,
    En,
}
impl Lang {
    pub fn pick(self, fr: &'static str, en: &'static str) -> &'static str {
        if self == Self::Fr { fr } else { en }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Page {
    Home,
    Settings,
    Masters,
    Install,
    Credits,
}

/// The entries of the home menu.
#[derive(Clone, Copy)]
enum Entry {
    Play,
    Prepare,
    Folder,
    Archive,
    Page(Page),
    Update,
    Quit,
}

/// A question in front of the page.
enum Dialog {
    Restore { id: String, backup: String },
    Rename { id: String, text: String },
    /// A new version is here: what is in it. Shown since then.
    Update { version: String, notes: Vec<String>, since: Instant },
}

pub struct App {
    layout: Layout,
    cfg: Config,
    set: Settings,
    lang: Lang,
    page: Page,
    focus: usize,
    tab: usize,
    pad: Pad,
    session: Option<Session>,
    stepped_aside: bool,
    last: Option<Ended>,
    toast: Option<(String, bool, Instant)>,
    masters: Result<Vec<Master>, String>,
    backups: Option<(String, Vec<String>)>,
    dialog: Option<Dialog>,
    picker: Option<Receiver<Option<PathBuf>>>,
    english: Updater,
    /// The last English status shown as a message.
    english_told: Status,
    upscalers: Fetcher,
    /// The last upscaler download status shown as a message.
    upscalers_told: upscalers::Status,
    /// The upscaler chosen, since when, and whether its files were asked for.
    chosen: (Option<Kind>, Instant, bool),
    build: (String, Build),
    /// Where this launcher is, when it may replace itself.
    pub place: Option<Place>,
    pub update: update::Updater,
    /// The new version that the player was told about.
    update_told: String,
    game: Preparer,
    /// The last preparation result shown as a message.
    game_told: game::Status,
    preparing_since: Instant,
    /// Fixed animation time (screenshots); None = the real clock.
    pub frozen: Option<f32>,
    pub preview_stage: Option<Stage>,
    pub preview_game: Option<game::Status>,
}

impl App {
    pub fn new(layout: Layout, lang: Lang) -> Self {
        let mut problem = None;
        let cfg = Config::load(&layout).unwrap_or_else(|e| {
            problem = Some(format!("launcher.cfg: {e}"));
            Config::default_for(&layout)
        });
        let set = Settings::load(&layout.settings()).unwrap_or_else(|e| {
            problem = Some(format!("launcher-qt.ini: {e}"));
            Settings::default()
        });
        let last = launch::last(&cfg);
        let page = if cfg.game_found() { Page::Home } else { Page::Install };
        Self {
            layout,
            cfg,
            set,
            lang,
            page,
            focus: 0,
            tab: 0,
            pad: Pad::default(),
            session: None,
            stepped_aside: false,
            last,
            toast: problem.map(|p| (p, true, Instant::now())),
            masters: Ok(Vec::new()),
            backups: None,
            dialog: None,
            picker: None,
            english: Updater::default(),
            english_told: Status::Idle,
            upscalers: Fetcher::default(),
            upscalers_told: upscalers::Status::Idle,
            chosen: (None, Instant::now(), false),
            build: (String::new(), Build::Unreadable),
            place: None,
            update: update::Updater::default(),
            update_told: String::new(),
            game: Preparer::default(),
            game_told: game::Status::Idle,
            preparing_since: Instant::now(),
            frozen: None,
            preview_stage: None,
            preview_game: None,
        }
    }

    fn tr(&self, fr: &'static str, en: &'static str) -> &'static str {
        self.lang.pick(fr, en)
    }
    fn say(&mut self, text: impl Into<String>, error: bool) {
        self.toast = Some((text.into(), error, Instant::now()));
    }
    fn store(&self) -> Store {
        Store { root: self.cfg.profiles.clone() }
    }
    pub fn open(&mut self, page: Page) {
        self.page = page;
        self.focus = 0;
        self.backups = None;
        if page == Page::Masters {
            self.masters = self.store().list();
        }
    }
    pub fn set_tab(&mut self, tab: usize) {
        self.tab = tab;
        self.focus = 0;
    }
    pub fn lang(&self) -> Lang {
        self.lang
    }

    fn build(&mut self) -> Build {
        if self.build.0 != self.cfg.image {
            self.build = (self.cfg.image.clone(), Build::of(std::path::Path::new(&self.cfg.image)));
        }
        self.build.1
    }
    /// Looks for a newer English pack in the background when the game is played in English.
    pub fn check_english(&mut self, ctx: &Context, asked: bool) {
        if self.cfg.game_found() && (asked || self.cfg.language == "en" && !hosted::hosted()) {
            let ctx = ctx.clone();
            self.english.start(&self.cfg, asked, move || ctx.request_repaint());
        }
    }
    fn english_text(&self) -> (bool, String) {
        let t = |fr, en| self.tr(fr, en);
        match self.english.status() {
            Status::Idle if english::available(&self.cfg) => (true, t("Installé", "Installed").into()),
            Status::Idle => (false, t("Pas installé", "Not installed").into()),
            Status::Checking => (true, t("Recherche d'une nouvelle version…", "Looking for a new version…").into()),
            Status::Downloading(v, have, all) => (true, format!("{} {v}  ·  {} / {} MB  ·  {} %", t("Téléchargement", "Downloading"), have >> 20, all >> 20, have * 100 / all.max(1))),
            Status::Installing(v) => (true, format!("{} {v}…", t("Vérification et installation", "Checking and installing"))),
            Status::UpToDate(v) | Status::Installed(v) => (true, format!("{} ({v})", t("À jour", "Up to date"))),
            Status::Failed(e) => (false, format!("{} {e}", t("Mise à jour impossible :", "Could not update:"))),
        }
    }
    fn follow_english(&mut self) {
        let now = self.english.status();
        if now == self.english_told {
            return;
        }
        match &now {
            Status::Installed(v) => self.say(format!("{} {v}", self.tr("Pack anglais installé :", "English pack installed:")), false),
            /* offline is normal; only a missing pack or an asked check is worth a message */
            Status::Failed(_) if self.page == Page::Install || !english::available(&self.cfg) => self.say(self.english_text().1, true),
            _ => {}
        }
        self.english_told = now;
    }

    /// Fetches NVIDIA's or AMD's files.
    fn fetch_upscaler(&mut self, ctx: &Context, kind: Kind) {
        if !upscalers::allowed() {
            return self.say(self.tr("Les téléchargements DLSS / FSR sont coupés (FGO_NO_UPSCALER_DOWNLOADS).", "DLSS / FSR downloads are turned off (FGO_NO_UPSCALER_DOWNLOADS)."), true);
        }
        let ctx = ctx.clone();
        self.upscalers.start(&self.cfg, kind, kind.official(), move || ctx.request_repaint());
    }
    /// Files are fetched once a choice has stayed for a moment, not while the player goes through the list.
    fn follow_upscalers(&mut self, ctx: &Context) {
        let kind = Kind::of(&self.set.upscaler);
        if self.chosen.0 != kind {
            self.chosen = (kind, Instant::now(), false);
        }
        if let (Some(kind), since, false) = self.chosen
            && since.elapsed() > Duration::from_millis(1200)
            && !self.upscalers.busy()
        {
            self.chosen.2 = true;
            if kind.useful() && upscalers::ready(&self.cfg, kind).is_none() {
                self.fetch_upscaler(ctx, kind);
            }
        }
        let now = self.upscalers.status();
        if now == self.upscalers_told {
            return;
        }
        match &now {
            upscalers::Status::Done(k) => self.say(format!("{} {}", k.name(), self.tr("est prêt.", "is ready.")), false),
            upscalers::Status::Failed(k, e) => self.say(format!("{} {} {e}", k.name(), self.tr("n'a pas pu être téléchargé. Le jeu marche sans, avec son image normale.", "could not be downloaded. The game works without it, with its normal picture.")), true),
            _ => {}
        }
        self.upscalers_told = now;
    }
    /// Looks for a newer launcher in the channel that is chosen, and downloads it.
    pub fn check_update(&mut self, ctx: &Context) {
        if let (Some(place), Some(own)) = (&self.place, update::VERSION) {
            let ctx = ctx.clone();
            self.update.start(place.clone(), own, &self.cfg.updates, update::Source::default(), move || ctx.request_repaint());
        }
    }
    /// The version that was downloaded and that the chosen channel has.
    fn update_ready(&self) -> Option<String> {
        let update::Status::Ready(v) = self.update.status() else { return None };
        let beta = update::Version::parse(&v)?.is_beta();
        (self.cfg.updates == "beta" || (self.cfg.updates == "stable" && !beta)).then_some(v)
    }
    fn update_text(&self) -> String {
        let own = update::VERSION.map_or_else(|| self.tr("version de développement", "development version").into(), |v| format!("v{v}"));
        let now = match self.update.status() {
            _ if hosted::hosted() => self.tr("mis à jour par RecompLauncher", "updated by RecompLauncher").into(),
            _ if self.place.is_none() || self.cfg.updates == "off" => return own,
            update::Status::Checking => self.tr("recherche…", "checking…").into(),
            update::Status::UpToDate => self.tr("à jour", "up to date").into(),
            update::Status::Downloading(v, have, all) => format!("v{v} : {} {} %", self.tr("téléchargement", "downloading"), have * 100 / all.max(1)),
            update::Status::Ready(v) => format!("v{v} {}", self.tr("sera là au prochain démarrage", "will be there at the next start")),
            update::Status::Failed(e) => format!("{} {e}", self.tr("mise à jour impossible :", "no update:")),
            update::Status::Idle => return own,
        };
        format!("{own}  ·  {now}")
    }
    pub fn offer_update(&mut self, version: String, notes: Vec<String>) {
        self.update_told.clone_from(&version);
        self.dialog = Some(Dialog::Update { version, notes, since: Instant::now() });
    }
    /// Once for each version, when the player is at the start page and nothing else is going on.
    fn follow_update(&mut self) {
        let free = self.page == Page::Home && self.dialog.is_none() && self.picker.is_none() && self.session.is_none() && !self.game.busy();
        if let Some(version) = self.update_ready().filter(|v| free && *v != self.update_told) {
            self.offer_update(version, self.update.notes());
        }
    }
    /// The new launcher takes the place of this one, and is started.
    fn update_now(&mut self, ctx: &Context) {
        let Some(place) = self.place.clone().filter(|_| self.session.is_none() && !self.game.busy()) else { return };
        match place.apply().and_then(|()| place.restart()) {
            Ok(()) => ctx.send_viewport_cmd(ViewportCommand::Close),
            Err(e) => {
                self.update.failed(e.to_string());
                self.say(format!("{} {e}", self.tr("La mise à jour n'a pas pu être mise en place :", "The update could not be put in place:")), true);
            }
        }
    }
    /// The state of one kind of files, in a few words.
    fn upscaler_text(&self, kind: Kind) -> String {
        match self.upscalers.status() {
            upscalers::Status::Downloading(k, have, all) if k == kind => format!("{} {} %", self.tr("téléchargement", "downloading"), have * 100 / all.max(1)),
            _ if upscalers::ready(&self.cfg, kind).is_some() => self.tr("prêt", "ready").into(),
            _ if !kind.useful() => self.tr("pas pour cet ordinateur", "not for this computer").into(),
            _ => self.tr("pas téléchargé", "not downloaded").into(),
        }
    }

    fn prepared(&self) -> bool {
        game::prepared(&self.cfg, &self.layout)
    }
    /// Unpacks `source` when it is an archive, then recompiles the game when this launcher needs it.
    pub fn prepare(&mut self, ctx: &Context, source: &std::path::Path) {
        let ctx = ctx.clone();
        self.preparing_since = Instant::now();
        self.game_told = game::Status::Idle;
        self.toast = None;
        self.game.start(source, &self.cfg, &self.layout, move || ctx.request_repaint());
    }
    /// What the player gave: a folder, ago.exe or an archive.
    fn take(&mut self, ctx: &Context, path: &std::path::Path) {
        if self.game.busy() || self.session.is_some() {
            return;
        }
        if game::is_archive(path) {
            return self.prepare(ctx, path);
        }
        if self.choose(path) {
            self.open(Page::Home);
            self.check_english(ctx, false);
            if self.build() == Build::Other {
                self.say(self.problem_text(&Problem::OtherBuild), true);
            } else if !self.prepared() {
                self.prepare(ctx, &PathBuf::from(&self.cfg.image));
            }
        }
    }
    fn problem_text(&self, p: &Problem) -> String {
        match p {
            Problem::NoGame => self.tr("Pas de ago.exe là-dedans. Choisis le dossier ou l'archive de FGO Arcade.", "No ago.exe in there. Choose the FGO Arcade folder or archive.").into(),
            Problem::OtherBuild => self.tr("Ce jeu n'est pas la version 11.51. C'est la seule prise en charge : mets ton jeu à jour, puis choisis-le ici.", "This is not game version 11.51, the only one supported. Update your game, then choose it here.").into(),
            Problem::Modified => self.tr("Ce ago.exe a été modifié. Il faut l'original de la version 11.51.", "This ago.exe has been modified. The original of version 11.51 is needed.").into(),
            Problem::Password => self.tr("Cette archive a un mot de passe. Décompresse-la toi-même, puis choisis le dossier.", "This archive has a password. Unpack it yourself, then choose the folder.").into(),
            Problem::Space { need, free } => format!("{} {} GB, {} {} GB.", self.tr("Pas assez de place : il faut", "Not enough disk space: needs"), need.div_ceil(1 << 30), self.tr("il reste", "free:"), free >> 30),
            Problem::Cancelled => self.tr("Préparation annulée.", "Preparation cancelled.").into(),
            Problem::Other(e) => format!("{} {}", self.tr("La préparation a échoué :", "Preparation failed:"), e.chars().take(300).collect::<String>()),
        }
    }
    fn follow_game(&mut self, ctx: &Context) {
        if let Some(image) = self.game.found() {
            self.choose(&image);
        }
        let now = self.game.status();
        if now == self.game_told {
            return;
        }
        match &now {
            game::Status::Ready => {
                self.open(Page::Home);
                self.say(self.tr("Le jeu est prêt. Bon jeu !", "The game is ready. Have fun!"), false);
                self.check_english(ctx, false);
            }
            game::Status::Failed(p) => self.say(self.problem_text(p), *p != Problem::Cancelled),
            _ => {}
        }
        self.game_told = now;
    }

    pub fn play(&mut self) {
        if self.session.is_some() || self.game.busy() {
            return;
        }
        /* the in-game menu may have changed both files since they were read */
        match (Config::load(&self.layout), Settings::load(&self.layout.settings())) {
            (Ok(cfg), Ok(set)) => (self.cfg, self.set) = (cfg, set),
            (Err(e), _) | (_, Err(e)) => return self.say(e.to_string(), true),
        }
        if self.build() == Build::Other {
            return self.say(self.problem_text(&Problem::OtherBuild), true);
        }
        if !self.prepared() {
            return self.say(self.tr("Le jeu doit d'abord être préparé.", "The game has to be prepared first."), true);
        }
        if self.cfg.language == "en" && !english::available(&self.cfg) {
            let text = if self.english.busy() { self.tr("Le pack anglais se télécharge encore. Tu peux jouer en japonais en attendant.", "The English pack is still downloading. You can play in Japanese meanwhile.") } else { self.tr("Pas de pack anglais. Ouvre Installation pour le télécharger.", "No English pack. Open Installation to download it.") };
            return self.say(text, true);
        }
        self.pad.enable(false);
        match Session::start(&self.cfg, &self.set, &self.layout) {
            Ok(s) => {
                self.session = Some(s);
                self.stepped_aside = false;
                self.last = None;
                self.toast = None;
            }
            Err(e) => {
                let text = self.start_error(&e);
                self.say(text, true);
            }
        }
    }
    fn start_error(&self, e: &StartError) -> String {
        match e {
            StartError::Missing("image", _) => self.tr("Choisis d'abord le dossier du jeu.", "Choose the game folder first.").into(),
            StartError::Missing(what, path) => format!("{} ({what}): {path}", self.tr("Fichier manquant", "Missing file")),
            StartError::BadPath(what, path) => format!("{} ({what}): {path}", self.tr("Dossier refusé, il doit être séparé du jeu", "Folder refused, it must be separate from the game")),
            StartError::Io(text) => format!("{}: {text}", self.tr("Le jeu n'a pas démarré", "The game did not start")),
        }
    }
    fn copy_bug_report(&mut self, ctx: &Context) {
        match hosted::save_bug_report(&self.cfg, &self.set, self.last.as_ref()) {
            Ok((report, _)) => {
                ctx.copy_text(report);
                self.say(self.tr("Rapport copié et enregistré dans bug-report.txt.", "Bug report copied and saved to bug-report.txt."), false);
            }
            Err(e) => self.say(format!("{}: {e}", self.tr("Impossible de créer le rapport", "Could not create bug report")), true),
        }
    }

    fn outcome_text(&self, e: &Ended) -> String {
        match e.outcome {
            Outcome::Clean => self.tr("La dernière partie s'est fermée normalement.", "The last session closed normally.").into(),
            Outcome::Stopped => format!("{} {}", self.tr("Le jeu s'est arrêté sur une fonction pas encore gérée :", "The game stopped at something not supported yet:"), e.detail),
            Outcome::StartFailed => self.tr("Le jeu n'a pas démarré. Ouvre le journal pour voir pourquoi.", "The game did not start. Open the log to see why.").into(),
            Outcome::Crashed => self.tr("Le jeu a planté pendant la dernière partie.", "The game crashed during the last session.").into(),
            Outcome::SlotInUse => self.tr("Ce Master est déjà utilisé par un autre jeu ouvert.", "This Master is in use by another running game.").into(),
            Outcome::ExitFault => format!("{} ({})", self.tr("La partie a tourné, mais le jeu a signalé une erreur en se fermant", "The session ran, but the game reported an error while closing"), e.exit_code),
        }
    }

    fn pick(&mut self, ctx: &Context, archive: bool) {
        if self.picker.is_some() {
            return;
        }
        let (send, receive) = channel();
        let (ctx, title) = (ctx.clone(), if archive { self.tr("Archive de FGO Arcade", "FGO Arcade archive") } else { self.tr("Dossier de FGO Arcade", "FGO Arcade folder") });
        std::thread::spawn(move || {
            let dialog = rfd::FileDialog::new().set_title(title);
            let _ = send.send(if archive { dialog.add_filter("zip, rar, 7z", &["zip", "rar", "7z"]).pick_file() } else { dialog.pick_folder() });
            ctx.request_repaint();
        });
        self.picker = Some(receive);
    }
    /// The chosen installation is checked, remembered, and only ever read.
    pub fn choose(&mut self, path: &std::path::Path) -> bool {
        match config::find_image(path) {
            Ok(image) => {
                let before = self.cfg.clone();
                self.cfg.image = config::slashes(&image);
                if let Err(e) = self.cfg.save(Some(&before), &self.layout) {
                    self.cfg = before;
                    self.say(e.to_string(), true);
                    return false;
                }
                self.say(self.tr("FGO Arcade trouvé.", "FGO Arcade found."), false);
                true
            }
            Err(e) => {
                let text = match e {
                    ImageProblem::NotFound => self.tr("Pas de ago.exe dans ce dossier. Choisis celui qui contient « App ».", "No ago.exe in this folder. Choose the one that contains \"App\"."),
                    ImageProblem::Unreadable => self.tr("ago.exe ne peut pas être lu (droits d'accès ?).", "ago.exe cannot be read (permissions?)."),
                    ImageProblem::NotTheGame => self.tr("Ce ago.exe n'est pas le jeu FGO Arcade.", "This ago.exe is not the FGO Arcade program."),
                };
                self.say(text, true);
                false
            }
        }
    }

    /// Follows the game; runs even while the window is minimised.
    fn follow(&mut self, ctx: &Context) {
        self.follow_english();
        self.follow_upscalers(ctx);
        self.follow_game(ctx);
        self.follow_update();
        if let Some(path) = ctx.input(|i| i.raw.dropped_files.first().map(|f| f.path().to_owned())) {
            self.take(ctx, &path);
        }
        if let Some(rx) = &self.picker {
            match rx.try_recv() {
                Ok(choice) => {
                    self.picker = None;
                    if let Some(path) = choice {
                        self.take(ctx, &path);
                    }
                }
                Err(std::sync::mpsc::TryRecvError::Disconnected) => self.picker = None,
                Err(_) => {}
            }
        }
        let Some(session) = &mut self.session else { return };
        let ended = session.poll().cloned();
        let stage = session.stage();
        if let Some(e) = ended {
            self.session = None;
            self.pad.enable(true);
            ctx.send_viewport_cmd(ViewportCommand::WindowLevel(WindowLevel::Normal));
            ctx.send_viewport_cmd(ViewportCommand::Minimized(false));
            ctx.send_viewport_cmd(ViewportCommand::Focus);
            self.last = Some(e);
            self.open(Page::Home);
            /* the in-game menu edits these */
            if let (Ok(cfg), Ok(set)) = (Config::load(&self.layout), Settings::load(&self.layout.settings())) {
                (self.cfg, self.set) = (cfg, set);
            }
        } else if stage >= Stage::HandedOver && !self.stepped_aside {
            self.stepped_aside = true;
            ctx.send_viewport_cmd(ViewportCommand::WindowLevel(WindowLevel::Normal));
            ctx.send_viewport_cmd(ViewportCommand::Minimized(true));
        } else if !self.stepped_aside {
            /* the game window has nothing to show yet: stay in front of it */
            ctx.send_viewport_cmd(ViewportCommand::WindowLevel(WindowLevel::AlwaysOnTop));
        }
        ctx.request_repaint_after(Duration::from_millis(250));
    }

    pub fn scene(&mut self, ui: &mut Ui) {
        let ctx = ui.ctx().clone();
        let full = ui.max_rect();
        let p = ui.painter().clone();
        let t = self.frozen.unwrap_or_else(|| ctx.input(|i| i.time) as f32);
        let loading = self.preview_stage.or(self.session.as_ref().map(Session::stage));
        let covered = if loading.is_none() && !self.game.busy() && self.preview_game.is_none() && self.page != Page::Home { 1.0 } else { 0.0 };
        let dim = if self.frozen.is_some() { covered } else { ctx.animate_value_with_time(Id::unique("dim"), covered, 0.25) };
        background(&p, full, t, dim);
        gradient(&p, Rect::from_min_max(full.min, pos2(full.left() + full.width() * 0.62, full.bottom())), alpha(NIGHT, 0.92), Color32::TRANSPARENT);
        if let Some(stage) = loading {
            self.loading(ui, &p, full, stage, t);
            ctx.request_repaint_after(Duration::from_millis(33));
            return;
        }
        let preparing = self.preview_game.clone().or_else(|| self.game.busy().then(|| self.game.status()));
        if let Some(status) = preparing {
            let acts = self.pad.actions(&ctx);
            self.preparing(ui, &p, full, &status, &acts);
            self.footer(&p, full);
            ctx.request_repaint_after(Duration::from_millis(33));
            return;
        }
        let mut acts = if self.picker.is_some() { Vec::new() } else { self.pad.actions(&ctx) };
        if self.dialog.is_some() {
            self.dialog(ui, full, &acts);
            acts.clear();
        }
        match self.page {
            Page::Home => self.home(ui, &p, full, &acts),
            Page::Settings => self.settings_page(ui, &p, full, &acts),
            Page::Masters => self.masters_page(ui, &p, full, &acts),
            Page::Install => self.install_page(ui, &p, full, &acts),
            Page::Credits => self.credits_page(ui, &p, full, &acts),
        }
        self.footer(&p, full);
        self.show_toast(&p, full);
        let focused = ctx.input(|i| i.focused);
        ctx.request_repaint_after(Duration::from_millis(if focused { 16 } else { 200 }));
    }

    /// Up / Down over `count` entries, wrapping.
    fn walk(&mut self, acts: &[Act], count: usize) {
        for act in acts {
            match act {
                Act::Up if count > 0 => self.focus = (self.focus + count - 1) % count,
                Act::Down if count > 0 => self.focus = (self.focus + 1) % count,
                _ => {}
            }
        }
        self.focus = self.focus.min(count.saturating_sub(1));
    }

    /// Mouse part of one entry: hovering focuses, a click activates. Clicks do nothing behind a dialog.
    fn touch(&mut self, ui: &mut Ui, r: Rect, index: usize, id: impl std::hash::Hash + std::fmt::Debug) -> bool {
        if self.dialog.is_some() {
            return false;
        }
        let response = ui.interact(r, Id::unique(id), Sense::click()).on_hover_cursor(CursorIcon::PointingHand);
        if response.hovered() && ui.input(|i| i.pointer.delta() != vec2(0.0, 0.0) || i.pointer.any_pressed()) {
            self.focus = index;
        }
        response.clicked()
    }

    fn home(&mut self, ui: &mut Ui, p: &Painter, full: Rect, acts: &[Act]) {
        let s = (full.height() / 720.0).clamp(0.75, 1.6);
        let x = full.left() + full.width() * 0.065;
        let top = full.top() + full.height() * 0.17;
        spaced(p, pos2(x + 2.0, top), "FATE/GRAND ORDER ARCADE ON PC", bold(14.0 * s), 7.0 * s, GOLD);
        p.text(pos2(x, top + 52.0 * s), Align2::LEFT_CENTER, "Project", bold(58.0 * s), TEXT);
        spaced(p, pos2(x + 2.0, top + 104.0 * s), "CHALDEA", bold(28.0 * s), 15.0 * s, ICE);
        let ready = self.cfg.game_found();
        let prepared = ready && self.prepared();
        let mut entries: Vec<(&str, Entry)> = if prepared {
            vec![(self.tr("Jouer", "Play"), Entry::Play)]
        } else if ready {
            vec![(self.tr("Préparer le jeu", "Prepare the game"), Entry::Prepare)]
        } else {
            vec![(self.tr("Choisir le dossier du jeu", "Choose the game folder"), Entry::Folder), (self.tr("Choisir une archive (zip, rar, 7z)", "Choose an archive (zip, rar, 7z)"), Entry::Archive)]
        };
        let update = self.update_ready().map(|v| format!("{} {v}", self.tr("Mettre à jour en", "Update to")));
        entries.extend([
            (self.tr("Réglages", "Settings"), Entry::Page(Page::Settings)),
            (self.tr("Masters", "Masters"), Entry::Page(Page::Masters)),
            (self.tr("Installation", "Installation"), Entry::Page(Page::Install)),
            (self.tr("Crédits", "Credits"), Entry::Page(Page::Credits)),
            (self.tr("Quitter", "Quit"), Entry::Quit),
        ]);
        if let Some(text) = &update {
            entries.insert(entries.len() - 1, (text, Entry::Update));
        }
        self.walk(acts, entries.len());
        let mut run = acts.contains(&Act::Accept).then_some(self.focus);
        let mut y = top + 158.0 * s;
        for (i, (label, _)) in entries.iter().enumerate() {
            let main = i == 0;
            let h = if main { 66.0 } else { 46.0 } * s;
            let r = Rect::from_min_size(pos2(x, y), vec2(if main { 340.0 } else { 300.0 } * s, h));
            if self.touch(ui, r, i, ("home", i)) {
                run = Some(i);
            }
            let on = self.lit(ui.ctx(), ("home", i), self.focus == i);
            if main {
                gradient(p, r, alpha(GOLD, 0.80 + 0.20 * on), alpha(GOLD, 0.30 + 0.35 * on));
                p.rect_stroke(r, 0, Stroke::new(1.0 + on, if on > 0.5 { TEXT } else { GOLD }), StrokeKind::Outside);
                fitted(p, r.left_center() + vec2(24.0 * s, 0.0), Align2::LEFT_CENTER, r.width() - 48.0 * s, label, bold(if prepared { 27.0 } else { 21.0 } * s), NIGHT);
            } else {
                gradient(p, r, alpha(ICE, 0.26 * on), Color32::TRANSPARENT);
                p.rect_filled(Rect::from_min_size(r.min, vec2(3.0 * s, h)), 0, alpha(ICE, on));
                p.text(r.left_center() + vec2((18.0 + 6.0 * on) * s, 0.0), Align2::LEFT_CENTER, label, body(21.0 * s), if on > 0.5 { TEXT } else { SOFT });
            }
            y += h + if main { 14.0 } else { 4.0 } * s;
        }
        if let Some(e) = self.last.clone().filter(|e| e.outcome.is_problem()) {
            let r = Rect::from_min_size(pos2(x, y + 12.0 * s), vec2(full.width() * 0.46, 44.0 * s));
            p.rect(r, 6, PANEL, Stroke::new(1.0, alpha(BAD, 0.7)), StrokeKind::Inside);
            let copy_w = 138.0 * s;
            let copy_btn = Rect::from_min_size(pos2(r.right() - copy_w - 8.0 * s, r.center().y - 14.0 * s), vec2(copy_w, 28.0 * s));
            let text_area = Rect::from_min_max(r.min, pos2(copy_btn.left() - 6.0 * s, r.max.y));
            let text = format!("{}  ·  {}", self.outcome_text(&e), self.tr("voir le journal", "see the log"));
            fitted(p, r.left_center() + vec2(14.0, 0.0), Align2::LEFT_CENTER, text_area.width() - 20.0, &text, body(14.0 * s), BAD);
            let copy_hit = ui.interact(copy_btn, Id::unique("last-copy-report"), Sense::click()).on_hover_cursor(CursorIcon::PointingHand);
            button(p, copy_btn, self.tr("Copier rapport", "Copy report"), self.dialog.is_none() && copy_hit.hovered());
            if self.dialog.is_none() && copy_hit.clicked() {
                self.copy_bug_report(ui.ctx());
            } else if self.dialog.is_none() && ui.interact(text_area, Id::unique("last"), Sense::click()).on_hover_cursor(CursorIcon::PointingHand).clicked() {
                reveal(&e.session);
            }
        }
        if let (_, text) = self.english_text()
            && matches!(self.english.status(), Status::Downloading(..) | Status::Installing(_))
        {
            p.text(pos2(x, full.bottom() - 28.0), Align2::LEFT_CENTER, format!("{} · {text}", self.tr("Pack anglais", "English pack")), body(14.0), SOFT);
        }
        if !prepared && self.toast.is_none() {
            let note = if ready { self.tr("Une seule fois, quelques minutes : le launcher recompile le jeu pour ton PC.", "Once, a few minutes: the launcher recompiles the game for your PC.") } else { self.tr("Tu peux aussi glisser le dossier ou l'archive sur cette fenêtre.", "You can also drop the folder or the archive on this window.") };
            p.text(pos2(x, full.bottom() - 28.0), Align2::LEFT_CENTER, note, body(15.0), SOFT);
        }
        match run.map(|i| entries[i].1) {
            Some(Entry::Play) => self.play(),
            Some(Entry::Prepare) => self.prepare(ui.ctx(), &PathBuf::from(&self.cfg.image)),
            Some(Entry::Folder) => self.pick(ui.ctx(), false),
            Some(Entry::Archive) => self.pick(ui.ctx(), true),
            Some(Entry::Page(page)) => self.open(page),
            Some(Entry::Update) => {
                if let Some(version) = self.update_ready() {
                    self.offer_update(version, self.update.notes());
                }
            }
            Some(Entry::Quit) => ui.ctx().send_viewport_cmd(ViewportCommand::Close),
            None => {}
        }
    }

    fn lit(&self, ctx: &Context, id: impl std::hash::Hash + std::fmt::Debug, on: bool) -> f32 {
        if self.frozen.is_some() { f32::from(on) } else { ctx.animate_bool_with_time(Id::unique(("lit", id)), on, 0.12) }
    }

    /// Title and panel of an inner page; returns the panel's inside. Handles Back.
    fn frame(&mut self, p: &Painter, full: Rect, title: &str, note: &str, acts: &[Act]) -> Rect {
        if acts.contains(&Act::Back) {
            if self.backups.take().is_some() {
                self.focus = 0;
            } else {
                self.open(Page::Home);
            }
        }
        let m = full.width() * 0.055;
        p.text(pos2(full.left() + m, full.top() + 50.0), Align2::LEFT_CENTER, title, bold(32.0), TEXT);
        fitted(p, pos2(full.left() + m, full.top() + 82.0), Align2::LEFT_CENTER, full.width() - 2.0 * m, note, body(15.0), SOFT);
        Rect::from_min_max(pos2(full.left() + m, full.top() + 108.0), pos2(full.right() - m, full.bottom() - 58.0))
    }

    fn entry(&self, ctx: &Context, p: &Painter, r: Rect, index: usize) {
        let on = self.lit(ctx, ("entry", self.page as u8, index), self.focus == index);
        p.rect(r, 6, PANEL, Stroke::new(1.0, alpha(ICE, 0.10 + 0.75 * on)), StrokeKind::Inside);
        p.rect_filled(r.shrink(1.0), 5, alpha(ICE, 0.10 * on));
    }

    fn masters_page(&mut self, ui: &mut Ui, p: &Painter, full: Rect, acts: &[Act]) {
        let title = self.tr("Masters", "Masters");
        let note = self.tr("On crée et on choisit son Master dans le menu du jeu. Ici : nom affiché et sauvegardes de secours.", "Masters are created and chosen in the game's own menu. Here: display label and backups.");
        let area = self.frame(p, full, title, note, acts);
        if self.page != Page::Masters {
            return;
        }
        let open_btn = Rect::from_min_size(pos2(area.right() - 168.0, full.top() + 34.0), vec2(168.0, 36.0));
        let open_hit = ui.interact(open_btn, Id::unique("masters-open-folder"), Sense::click()).on_hover_cursor(CursorIcon::PointingHand);
        button(p, open_btn, self.tr("Ouvrir le dossier", "Open folder"), self.dialog.is_none() && open_hit.hovered());
        if self.dialog.is_none() && open_hit.clicked() {
            let root = PathBuf::from(&self.cfg.profiles);
            let _ = std::fs::create_dir_all(&root);
            if let Err(e) = open_folder(&root) {
                self.say(format!("{}: {e}", self.tr("Impossible d'ouvrir le dossier", "Could not open folder")), true);
            }
        }
        let list = match &self.masters {
            Ok(list) => list.clone(),
            Err(e) => {
                paragraph(p, area.min, area.width(), e, body(15.0), BAD);
                return;
            }
        };
        if let Some((id, names)) = self.backups.clone() {
            self.backup_list(ui, p, area, acts, &id, &names);
            return;
        }
        if list.is_empty() {
            let text = self.tr("Pas encore de Master. Lance le jeu : son menu t'en fera créer un.", "No Master yet. Start the game: its menu creates one.");
            p.text(area.center(), Align2::CENTER_CENTER, text, body(18.0), SOFT);
            return;
        }
        self.walk(acts, list.len());
        let h = 84.0;
        let shown = ((area.height() / (h + 10.0)) as usize).max(1);
        let first = self.focus.saturating_sub(shown - 1);
        for (row, (i, m)) in list.iter().enumerate().skip(first).take(shown).enumerate() {
            let r = Rect::from_min_size(area.min + vec2(0.0, row as f32 * (h + 10.0)), vec2(area.width(), h));
            let mut act = None;
            if self.touch(ui, r, i, ("master", i)) {
                act = Some(0);
            }
            self.entry(ui.ctx(), p, r, i);
            let name = if m.name.is_empty() { self.tr("Emplacement vide", "Empty slot") } else { &m.name };
            fitted(p, r.left_top() + vec2(20.0, 28.0), Align2::LEFT_CENTER, r.width() - 480.0, name, bold(21.0), TEXT);
            let (state, tone) = match (m.in_use, m.state) {
                (true, _) => (self.tr("En jeu", "In use"), ICE),
                (_, State::Registered) => (self.tr("Prêt", "Ready"), GOOD),
                (_, State::Provisional) => (self.tr("Inscription à finir", "Registration unfinished"), WARN),
                (_, State::Empty) => (self.tr("Vide", "Empty"), SOFT),
                (_, State::Damaged) => (self.tr("Endommagé", "Damaged"), BAD),
            };
            let mut line = format!("{} {}", m.cards, if m.cards == 1 { self.tr("carte", "card") } else { self.tr("cartes", "cards") });
            if m.created > 0 {
                let (y, mo, d) = launch::date((m.created / 86400) as i64);
                line += &format!("   ·   {} {y:04}-{mo:02}-{d:02}", self.tr("créé le", "created"));
            }
            let played = masters::format_play_time(m.play_seconds);
            if !played.is_empty() {
                line += &format!("   ·   {played}");
            }
            if !m.label.is_empty() {
                line += &format!("   ·   {}", m.label);
            }
            if !m.problem.is_empty() {
                line += &format!("   ·   {}", m.problem);
            }
            p.circle_filled(r.left_top() + vec2(25.0, 57.0), 4.0, tone);
            let w = p.text(r.left_top() + vec2(36.0, 57.0), Align2::LEFT_CENTER, state, body(15.0), tone).right();
            fitted(p, pos2(w + 16.0, r.top() + 57.0), Align2::LEFT_CENTER, (r.right() - 450.0 - w).max(60.0), &line, body(15.0), SOFT);
            /* three buttons, chosen with left / right on the focused row */
            let labels = [self.tr("Sauvegarder", "Back up"), self.tr("Restaurer", "Restore"), self.tr("Renommer", "Rename")];
            if self.focus == i {
                for a in acts {
                    match a {
                        Act::Left => self.tab = self.tab.min(2).saturating_sub(1),
                        Act::Right => self.tab = (self.tab + 1).min(2),
                        Act::Accept => act = Some(self.tab.min(2) + 1),
                        _ => {}
                    }
                }
            }
            for (k, label) in labels.iter().enumerate() {
                let b = Rect::from_min_size(pos2(r.right() - 428.0 + k as f32 * 138.0, r.center().y - 19.0), vec2(130.0, 38.0));
                let response = ui.interact(b, Id::unique(("master-button", i, k)), Sense::click()).on_hover_cursor(CursorIcon::PointingHand);
                if self.dialog.is_none() && response.hovered() && ui.input(|i| i.pointer.is_moving()) {
                    (self.focus, self.tab) = (i, k);
                }
                if self.dialog.is_none() && response.clicked() {
                    act = Some(k + 1);
                }
                let on = self.focus == i && self.tab.min(2) == k;
                button(p, b, label, on);
            }
            match act {
                Some(1) => match self.store().backup(&m.id) {
                    Ok(name) => self.say(format!("{} {name}", self.tr("Sauvegarde vérifiée :", "Verified backup:")), false),
                    Err(e) => self.say(e, true),
                },
                Some(2) => match self.store().backups(&m.id) {
                    Ok(names) if names.is_empty() => self.say(self.tr("Aucune sauvegarde de secours pour ce Master.", "No backup for this Master."), true),
                    Ok(names) => {
                        self.backups = Some((m.id.clone(), names));
                        self.focus = 0;
                    }
                    Err(e) => self.say(e, true),
                },
                Some(3) => self.dialog = Some(Dialog::Rename { id: m.id.clone(), text: m.label.clone() }),
                _ => {}
            }
        }
    }

    fn backup_list(&mut self, ui: &mut Ui, p: &Painter, area: Rect, acts: &[Act], id: &str, names: &[String]) {
        p.text(area.min + vec2(0.0, 10.0), Align2::LEFT_CENTER, self.tr("Quelle sauvegarde restaurer ? La partie actuelle est gardée en secours avant.", "Which backup to restore? The current save is backed up first."), body(16.0), ICE);
        self.walk(acts, names.len());
        let h = 46.0;
        let shown = (((area.height() - 34.0) / (h + 6.0)) as usize).max(1);
        let first = self.focus.saturating_sub(shown - 1);
        for (row, (i, name)) in names.iter().enumerate().skip(first).take(shown).enumerate() {
            let r = Rect::from_min_size(area.min + vec2(0.0, 34.0 + row as f32 * (h + 6.0)), vec2(area.width(), h));
            let clicked = self.touch(ui, r, i, ("backup", i));
            self.entry(ui.ctx(), p, r, i);
            p.text(r.left_center() + vec2(18.0, 0.0), Align2::LEFT_CENTER, readable_stamp(name), body(17.0), TEXT);
            if clicked || (self.focus == i && acts.contains(&Act::Accept)) {
                self.dialog = Some(Dialog::Restore { id: id.to_owned(), backup: name.clone() });
            }
        }
    }

    fn install_page(&mut self, ui: &mut Ui, p: &Painter, full: Rect, acts: &[Act]) {
        let title = self.tr("Installation", "Installation");
        let note = self.tr("Ton jeu est seulement lu, jamais modifié. Une archive est décompressée à côté des sauvegardes.", "Your game is only read, never changed. An archive is unpacked beside the saves.");
        let area = self.frame(p, full, title, note, acts);
        if self.page != Page::Install {
            return;
        }
        let game = self.cfg.game_found();
        let parent = PathBuf::from(&self.cfg.image).parent().map(|d| d.display().to_string()).unwrap_or_default();
        let runner = PathBuf::from(&self.cfg.runner);
        let other = game && self.build() == Build::Other;
        let (english_ok, english) = self.english_text();
        let saves = PathBuf::from(&self.cfg.profiles);
        let kinds = Kind::ALL;
        let missing = kinds.iter().copied().find(|k| k.useful() && upscalers::ready(&self.cfg, *k).is_none());
        let files = kinds.iter().map(|k| format!("{}{}{}", k.name(), self.tr(" : ", ": "), self.upscaler_text(*k))).collect::<Vec<_>>().join("   ·   ");
        let rows = [
            (self.tr("Dossier du jeu", "Game folder"), game && !other, if other { self.tr("Ce n'est pas la version 11.51", "Not version 11.51").into() } else if game { parent } else { self.tr("Pas encore choisi", "Not chosen yet").into() }, self.tr("Changer", "Change")),
            (self.tr("Pack anglais (FGOAC scooby)", "English pack (FGOAC scooby)"), english_ok, english, self.tr("Vérifier", "Check")),
            (self.tr("Mise à l'échelle, chez NVIDIA et AMD", "Upscalers, from NVIDIA and AMD"), missing.is_none(), files, if missing.is_some() { self.tr("Télécharger", "Download") } else { self.tr("Ouvrir", "Open") }),
            (self.tr("Moteur du jeu", "Game runtime"), runner.is_file(), runner.display().to_string(), self.tr("Ouvrir", "Open")),
            (self.tr("Sauvegardes", "Saves"), saves.is_dir() || self.session.is_none(), saves.display().to_string(), self.tr("Ouvrir", "Open")),
            (self.tr("Journaux", "Logs"), true, self.cfg.sessions.clone(), self.tr("Ouvrir", "Open")),
            (self.tr("Rapport de bug", "Bug report"), true, self.tr("Version, réglages, Vulkan et fin de stderr.txt (nom masqué par ~)", "Version, settings, Vulkan and end of stderr.txt (name hidden as ~)").into(), self.tr("Copier", "Copy")),
        ];
        self.walk(acts, rows.len());
        let pitch = ((area.height() - 30.0) / rows.len() as f32).min(88.0);
        for (i, (label, ok, detail, action)) in rows.iter().enumerate() {
            let r = Rect::from_min_size(area.min + vec2(0.0, i as f32 * pitch), vec2(area.width(), pitch - 8.0));
            let run = self.touch(ui, r, i, ("install", i)) || (self.focus == i && acts.contains(&Act::Accept));
            self.entry(ui.ctx(), p, r, i);
            p.circle_filled(r.left_center() + vec2(26.0, 0.0), 6.0, if *ok { GOOD } else { WARN });
            p.text(r.left_center() + vec2(48.0, -13.0), Align2::LEFT_CENTER, label, bold(18.0), TEXT);
            fitted(p, r.left_center() + vec2(48.0, 13.0), Align2::LEFT_CENTER, r.width() - 220.0, detail, body(14.0), SOFT);
            button(p, Rect::from_center_size(r.right_center() - vec2(80.0, 0.0), vec2(124.0, 38.0)), action, self.focus == i);
            if run {
                match i {
                    0 => self.pick(ui.ctx(), false),
                    1 => self.check_english(ui.ctx(), true),
                    2 => match missing {
                        Some(kind) => self.fetch_upscaler(ui.ctx(), kind),
                        None => reveal(kinds.iter().find_map(|k| upscalers::ready(&self.cfg, *k)).as_deref().and_then(std::path::Path::parent).unwrap_or(&self.layout.bin)),
                    },
                    3 => reveal(&self.layout.bin),
                    4 => {
                        let _ = std::fs::create_dir_all(&saves);
                        reveal(&saves);
                    }
                    5 => {
                        let _ = std::fs::create_dir_all(&self.cfg.sessions);
                        reveal(std::path::Path::new(&self.cfg.sessions));
                    }
                    _ => self.copy_bug_report(ui.ctx()),
                }
            }
        }
        p.text(area.left_bottom() - vec2(0.0, 8.0), Align2::LEFT_BOTTOM, format!("Project Chaldea  ·  {}", self.update_text()), body(14.0), DIM);
    }

    fn dialog(&mut self, ui: &mut Ui, full: Rect, acts: &[Act]) {
        let Some(mut dialog) = self.dialog.take() else { return };
        let mut r = Rect::from_center_size(full.center(), vec2(620.0, 220.0));
        let mut words = [self.tr("Annuler", "Cancel"), self.tr("Valider", "Confirm")];
        /* one line for each point, or two */
        let mut points = Vec::new();
        if let Dialog::Update { notes, .. } = &dialog {
            words = [self.tr("Plus tard", "Later"), self.tr("Mettre à jour", "Update now")];
            points = notes.iter().map(|n| ui.painter().layout(n.clone(), body(17.0), TEXT, r.width() - 76.0)).collect();
            let high = points.iter().map(|g| g.size().y + 9.0).sum::<f32>();
            r = Rect::from_center_size(full.center(), vec2(620.0, (if points.is_empty() { 190.0 } else { 216.0 + high }).min(full.height() - 20.0)));
        }
        let title = match &dialog {
            Dialog::Restore { backup, .. } => format!("{} {} ?", self.tr("Restaurer la sauvegarde du", "Restore the backup of"), readable_stamp(backup)),
            Dialog::Rename { .. } => self.tr("Nom affiché dans le launcher", "Label shown in the launcher").into(),
            Dialog::Update { version, .. } => format!("{} {version} {}", self.tr("La version", "Version"), self.tr("est prête", "is ready")),
        };
        let mut ok = false;
        let mut cancel = acts.contains(&Act::Back);
        egui::Area::new(Id::unique("dialog-area")).fade_in(false).order(egui::Order::Foreground).fixed_pos(full.min).show(ui.ctx(), |ui| {
            /* a layer of its own, above the page */
            let p = ui.painter().with_clip_rect(full);
            p.rect_filled(full, 0, alpha(NIGHT, 0.82));
            p.rect(r, 10, Color32::from_rgb(15, 25, 48), Stroke::new(1.0, alpha(ICE, 0.6)), StrokeKind::Inside);
            fitted(&p, r.left_top() + vec2(28.0, 40.0), Align2::LEFT_CENTER, r.width() - 56.0, &title, bold(20.0), TEXT);
            match &mut dialog {
                Dialog::Rename { text, .. } => {
                    let edit = egui::TextEdit::singleline(text).font(body(18.0)).char_limit(30).margin(vec2(12.0, 9.0));
                    let field = ui.put(Rect::from_min_size(r.min + vec2(28.0, 72.0), vec2(r.width() - 56.0, 42.0)), edit);
                    field.request_focus();
                    /* Space types; only Enter and the controller confirm */
                    ok |= ui.input(|i| i.key_pressed(egui::Key::Enter)) || (self.pad.active && acts.contains(&Act::Accept));
                }
                Dialog::Restore { .. } => {
                    paragraph(&p, r.min + vec2(28.0, 72.0), r.width() - 56.0, self.lang.pick("La partie actuelle est d'abord gardée en secours, rien n'est perdu.", "The current save is backed up first, nothing is lost."), body(16.0), SOFT);
                    ok |= acts.contains(&Act::Accept);
                }
                Dialog::Update { since, .. } => {
                    let mut y = r.top() + 72.0;
                    if !points.is_empty() {
                        p.text(pos2(r.left() + 28.0, y), Align2::LEFT_TOP, self.tr("Nouveautés", "What's new"), bold(15.0), GOLD);
                        y += 30.0;
                    }
                    for g in &points {
                        p.circle_filled(pos2(r.left() + 33.0, y + 11.0), 3.0, GOLD);
                        p.galley(pos2(r.left() + 48.0, y), g.clone(), TEXT);
                        y += g.size().y + 9.0;
                    }
                    p.text(pos2(r.left() + 28.0, y + 8.0), Align2::LEFT_TOP, self.tr("Tes sauvegardes et tes réglages restent.", "Your saves and settings stay."), body(15.0), SOFT);
                    /* a press that was meant for the page below does not count */
                    ok |= since.elapsed() > Duration::from_millis(700) && acts.contains(&Act::Accept);
                }
            }
            for (k, label) in words.into_iter().enumerate() {
                let b = Rect::from_min_size(pos2(r.right() - 308.0 + k as f32 * 144.0, r.bottom() - 62.0), vec2(136.0, 40.0));
                let response = ui.interact(b, Id::unique(("dialog-button", k)), Sense::click()).on_hover_cursor(CursorIcon::PointingHand);
                button(&p, b, label, k == 1);
                if response.clicked() {
                    if k == 1 { ok = true } else { cancel = true }
                }
            }
        });
        if cancel {
            return;
        }
        if !ok {
            self.dialog = Some(dialog);
            return;
        }
        let mut selected = None;
        let result = match &dialog {
            Dialog::Update { .. } => return self.update_now(ui.ctx()),
            Dialog::Restore { id, backup } => self.store().restore(id, backup).map(|new_id| {
                if let Some(new_id) = new_id {
                    selected = Some(new_id.clone());
                    format!("{} {new_id}.", self.tr("Emplacement endommagé : sauvegarde restaurée dans le nouvel emplacement", "Damaged slot: backup restored to new slot"))
                } else {
                    self.tr("Sauvegarde restaurée.", "Backup restored.").into()
                }
            }),
            Dialog::Rename { id, text } => self.store().set_label(id, text).map(|()| self.tr("Nom enregistré.", "Label saved.").into()),
        };
        self.open(Page::Masters);
        if let Some(new_id) = selected
            && let Ok(list) = &self.masters
            && let Some(index) = list.iter().position(|m| m.id == new_id)
        {
            self.focus = index;
        }
        match result {
            Ok(text) => self.say(text, false),
            Err(e) => self.say(e, true),
        }
    }

    /// The game is being unpacked or recompiled.
    fn preparing(&mut self, ui: &mut Ui, p: &Painter, full: Rect, status: &game::Status, acts: &[Act]) {
        let s = (full.height() / 720.0).clamp(0.75, 1.6);
        let x = full.left() + full.width() * 0.065;
        let y = full.top() + full.height() * 0.30;
        p.text(pos2(x, y), Align2::LEFT_CENTER, self.tr("Préparation du jeu", "Preparing the game"), bold(44.0 * s), TEXT);
        fitted(p, pos2(x, y + 40.0 * s), Align2::LEFT_CENTER, full.width() * 0.5, self.tr("Une seule fois. Tu peux continuer à utiliser ton PC.", "Only once. You can keep using your PC."), body(17.0 * s), SOFT);
        let gb = |n: u64| n as f64 / (1u64 << 30) as f64;
        let (now, part, detail) = match status {
            game::Status::Unpacking(have, all) => (0, *have as f32 / (*all).max(1) as f32, format!("{:.1} / {:.1} GB", gb(*have), gb(*all))),
            game::Status::Checking => (1, 0.0, String::new()),
            game::Status::Compiling(done, total) => (2, *done as f32 / (*total).max(1) as f32, format!("{} %", done * 100 / (*total).max(1))),
            _ => (3, 1.0, String::new()),
        };
        let steps = [self.tr("Décompression", "Unpacking"), self.tr("Vérification", "Checking"), self.tr("Recompilation pour ton PC", "Recompiling for your PC"), self.tr("Assemblage", "Putting it together")];
        for (i, label) in steps.iter().enumerate() {
            let at = pos2(x + 8.0 * s, y + (88.0 + 34.0 * i as f32) * s);
            let (tone, text) = if i < now { (GOOD, SOFT) } else if i == now { (GOLD, TEXT) } else { (alpha(DIM, 0.6), DIM) };
            p.circle_filled(at, 5.0 * s, tone);
            let end = p.text(at + vec2(24.0 * s, 0.0), Align2::LEFT_CENTER, label, body(18.0 * s), text).right();
            if i == now && !detail.is_empty() {
                p.text(pos2(end + 16.0 * s, at.y), Align2::LEFT_CENTER, &detail, bold(18.0 * s), GOLD);
            }
        }
        let bar = Rect::from_min_size(pos2(x, y + 232.0 * s), vec2(full.width() * 0.42, 6.0));
        p.rect_filled(bar, 3, alpha(ICE, 0.15));
        p.rect_filled(Rect::from_min_size(bar.min, vec2(bar.width() * part.clamp(0.0, 1.0), bar.height())), 3, GOLD);
        let spent = if self.frozen.is_some() { 80 } else { self.preparing_since.elapsed().as_secs() };
        p.text(bar.left_bottom() + vec2(0.0, 20.0 * s), Align2::LEFT_CENTER, format!("{} min {:02} s", spent / 60, spent % 60), body(14.0 * s), DIM);
        let b = Rect::from_min_size(pos2(x, y + 282.0 * s), vec2(150.0, 40.0) * s);
        button(p, b, self.tr("Annuler", "Cancel"), true);
        let clicked = ui.interact(b, Id::unique("cancel-preparing"), Sense::click()).on_hover_cursor(CursorIcon::PointingHand).clicked();
        /* not Enter: one press too many would throw away a long unpacking */
        if clicked || acts.contains(&Act::Back) {
            self.game.cancel();
        }
    }

    fn loading(&mut self, ui: &mut Ui, p: &Painter, full: Rect, stage: Stage, t: f32) {
        let s = (full.height() / 720.0).clamp(0.75, 1.6);
        let x = full.left() + full.width() * 0.065;
        let y = full.top() + full.height() * 0.40;
        let running = stage >= Stage::HandedOver;
        let title = if running { self.tr("Le jeu tourne", "The game is running") } else { self.tr("Lancement…", "Starting…") };
        p.text(pos2(x, y), Align2::LEFT_CENTER, title, bold(44.0 * s), TEXT);
        if running {
            paragraph(p, pos2(x, y + 40.0 * s), full.width() * 0.42, self.tr("Tu peux fermer cette fenêtre, la partie continue. F1 (ou Start à la manette) ouvre les réglages dans le jeu.", "You can close this window, the game goes on. F1 (or Start on a controller) opens the settings in the game."), body(17.0 * s), SOFT);
            return;
        }
        let steps = [self.tr("Démarrage", "Starting"), self.tr("Préparation des graphismes", "Preparing the graphics"), self.tr("Chargement du jeu", "Loading the game")];
        let now = stage as usize;
        for (i, label) in steps.iter().enumerate() {
            let at = pos2(x + 8.0 * s, y + (62.0 + 36.0 * i as f32) * s);
            let (tone, text) = if i < now { (GOOD, SOFT) } else if i == now { (GOLD, TEXT) } else { (alpha(DIM, 0.6), DIM) };
            if i == now {
                p.circle_stroke(at, (7.0 + 3.0 * (0.5 + 0.5 * (t * 3.0).sin())) * s, Stroke::new(1.5, alpha(GOLD, 0.6)));
            }
            p.circle_filled(at, 5.0 * s, tone);
            p.text(at + vec2(24.0 * s, 0.0), Align2::LEFT_CENTER, label, body(18.0 * s), text);
        }
        let bar = Rect::from_min_size(pos2(x, y + 182.0 * s), vec2(full.width() * 0.36, 4.0));
        p.rect_filled(bar, 2, alpha(ICE, 0.15));
        let sweep = (t * 0.45).fract();
        let light = Rect::from_min_max(pos2(bar.left() + (sweep * 1.3 - 0.3).max(0.0) * bar.width(), bar.top()), pos2(bar.left() + (sweep * 1.3).min(1.0) * bar.width(), bar.bottom()));
        p.rect_filled(light, 2, GOLD);
        let wait = self.session.as_ref().map(|s| s.elapsed().as_secs()).unwrap_or(0);
        p.text(bar.left_bottom() + vec2(0.0, 20.0 * s), Align2::LEFT_CENTER, format!("{wait} s  ·  {}", self.tr("environ une minute en général", "usually about a minute")), body(14.0 * s), DIM);
        let _ = ui;
    }

    fn footer(&self, p: &Painter, full: Rect) {
        let preparing = self.game.busy() || self.preview_game.is_some();
        let keys: Vec<(&str, &str)> = match (self.pad.active, self.page) {
            (pad, _) if preparing => vec![(if pad { "B" } else { self.tr("Échap", "Esc") }, self.tr("Annuler", "Cancel"))],
            (true, Page::Home) => vec![("A", self.tr("Valider", "Select"))],
            (true, Page::Settings) => vec![("LB RB", self.tr("Onglet", "Tab")), ("← →", self.tr("Changer", "Change")), ("B", self.tr("Retour", "Back"))],
            (true, _) => vec![("A", self.tr("Valider", "Select")), ("B", self.tr("Retour", "Back"))],
            (false, Page::Home) => vec![("↑ ↓", self.tr("Choisir", "Choose")), (self.tr("Entrée", "Enter"), self.tr("Valider", "Select"))],
            (false, Page::Settings) => vec![(self.tr("Page ↑ ↓", "Page ↑ ↓"), self.tr("Onglet", "Tab")), ("← →", self.tr("Changer", "Change")), (self.tr("Échap", "Esc"), self.tr("Retour", "Back"))],
            (false, _) => vec![(self.tr("Entrée", "Enter"), self.tr("Valider", "Select")), (self.tr("Échap", "Esc"), self.tr("Retour", "Back"))],
        };
        let mut x = full.right() - 34.0;
        for (key, label) in keys.iter().rev() {
            let text = p.text(pos2(x, full.bottom() - 28.0), Align2::RIGHT_CENTER, label, body(14.0), SOFT);
            let g = p.layout_no_wrap((*key).to_owned(), bold(13.0), TEXT);
            let r = Rect::from_min_size(pos2(text.left() - g.size().x - 24.0, full.bottom() - 40.0), vec2(g.size().x + 16.0, 24.0));
            p.rect(r, 5, PANEL, Stroke::new(1.0, alpha(ICE, 0.45)), StrokeKind::Inside);
            p.galley(r.center() - g.size() / 2.0, g, TEXT);
            x = r.left() - 22.0;
        }
    }

    fn show_toast(&mut self, p: &Painter, full: Rect) {
        let Some((text, error, at)) = &self.toast else { return };
        if at.elapsed() > Duration::from_secs(if *error { 9 } else { 4 }) {
            self.toast = None;
            return;
        }
        let g = p.layout(text.clone(), body(16.0), TEXT, 640.0);
        let r = Rect::from_min_size(pos2(full.left() + 34.0, full.bottom() - 22.0 - g.size().y - 20.0), g.size() + vec2(40.0, 20.0));
        p.rect(r, 7, Color32::from_rgb(16, 26, 50), Stroke::new(1.0, if *error { BAD } else { GOOD }), StrokeKind::Inside);
        p.galley(r.min + vec2(20.0, 10.0), g, TEXT);
    }
}

pub(crate) fn button(p: &Painter, r: Rect, label: &str, on: bool) {
    p.rect(r, 6, if on { ICE } else { alpha(ICE, 0.08) }, Stroke::new(1.0, alpha(ICE, if on { 1.0 } else { 0.35 })), StrokeKind::Inside);
    p.text(r.center(), Align2::CENTER_CENTER, label, bold(15.0), if on { NIGHT } else { SOFT });
}

/// "20261014-170043-auto" -> "2026-10-14  17:00  (auto)"
fn readable_stamp(name: &str) -> String {
    let b = name.as_bytes();
    if b.len() < 15 || !name.is_ascii() || b[8] != b'-' {
        return name.to_owned();
    }
    let tag = name[15..].trim_start_matches('-');
    let tag = if tag.is_empty() { String::new() } else { format!("  ({tag})") };
    format!("{}-{}-{}  {}:{} UTC{tag}", &name[0..4], &name[4..6], &name[6..8], &name[9..11], &name[11..13])
}

fn reveal(path: &std::path::Path) {
    let _ = open_folder(path);
}

fn open_folder(path: &std::path::Path) -> Result<(), String> {
    let program = if cfg!(windows) { "explorer" } else { "xdg-open" };
    let path = if cfg!(windows) { path.to_string_lossy().replace('/', "\\") } else { path.to_string_lossy().into_owned() };
    let mut child = std::process::Command::new(program).arg(path).spawn().map_err(|e| format!("{program}: {e}"))?;
    std::thread::spawn(move || child.wait());
    Ok(())
}

/// The pages need a height of 600 points. A small screen that asks for large text (the Steam Deck in Gaming Mode: 800 pixels at 2.13) gets a
/// smaller scale, or the last entries would be below its edge.
fn fit(ctx: &Context) {
    let pixels = ctx.content_rect().height() * ctx.pixels_per_point();
    let zoom = zoom_for(pixels, ctx.native_pixels_per_point().unwrap_or(1.0));
    if (zoom - ctx.zoom_factor()).abs() > 0.005 {
        ctx.set_zoom_factor(zoom);
    }
}
fn zoom_for(pixels: f32, scale: f32) -> f32 {
    if pixels < 1.0 || scale <= 0.0 { 1.0 } else { (pixels / 600.0 / scale).clamp(0.2, 1.0) }
}

impl eframe::App for App {
    fn logic(&mut self, ctx: &Context, _: &mut eframe::Frame) {
        fit(ctx);
        if self.session.is_none() && self.frozen.is_none() {
            self.pad.enable(true);
        }
        self.follow(ctx);
    }
    fn ui(&mut self, ui: &mut Ui, _: &mut eframe::Frame) {
        self.scene(ui);
    }
    fn clear_color(&self, _: &egui::Visuals) -> [f32; 4] {
        [0.02, 0.03, 0.07, 1.0]
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn a_small_screen_shows_the_whole_page() {
        assert_eq!(super::zoom_for(720.0, 1.0), 1.0);
        assert_eq!(super::zoom_for(1080.0, 1.5), 1.0);
        /* the Steam Deck in Gaming Mode */
        assert!((800.0 / (2.13 * super::zoom_for(800.0, 2.13)) - 600.0).abs() < 0.01);
        assert_eq!(super::zoom_for(0.0, 0.0), 1.0);
    }
}
