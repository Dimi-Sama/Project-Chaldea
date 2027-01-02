//! Settings: rows changed with left / right and saved at once, in the files the in-game menu edits too.
use super::{App, Lang, Page, input::Act, theme::*};
use crate::core::{config::RENDER_MODES, settings::*, update, upscalers::{self, Kind}};
use eframe::egui::{Align2, CursorIcon, Id, Painter, Rect, Sense, Ui, pos2, vec2};

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Key {
    Resolution,
    Upscaler,
    Quality,
    Rate,
    Vsync,
    Display,
    Overlay,
    Gpu,
    Shadows,
    Taa,
    Bloom,
    Depth,
    Blur,
    Sound,
    Volume,
    Language,
    UiLanguage,
    Gamepad,
    InputConfig,
    Updates,
}

struct Row {
    key: Key,
    label: &'static str,
    value: String,
    help: &'static str,
}

fn step(list: &[&str], value: &mut String, by: i32) {
    let at = list.iter().position(|v| v == value).unwrap_or(0) as i32;
    *value = list[(at + by).rem_euclid(list.len() as i32) as usize].to_owned();
}

impl App {
    fn rows(&self) -> Vec<Row> {
        let t = |fr, en| self.lang.pick(fr, en);
        let on = |v: bool| if v { t("Activé", "On") } else { t("Désactivé", "Off") }.to_owned();
        let s = &self.set;
        let row = |key, label, value: String, help| Row { key, label, value, help };
        match self.tab {
            0 => {
                let mut rows = vec![
                    row(Key::Resolution, t("Résolution", "Resolution"), match self.cfg.render_mode.as_str() {
                        "hdtv720" => "1280 × 720".into(),
                        "wxga3" => "1600 × 900".into(),
                        "wqhd" => "2560 × 1440".into(),
                        "uhd" => "3840 × 2160 (4K)".into(),
                        "hdtv1080" => "1920 × 1080".into(),
                        _ => t("Automatique", "Automatic").into(),
                    }, t("Taille de l'image calculée par le jeu. La 4K demande une bonne carte graphique.", "Size of the picture the game renders. 4K needs a strong graphics card.")),
                    row(Key::Upscaler, t("Mise à l'échelle", "Upscaling"), match s.upscaler.as_str() {
                        "fsr1" => "AMD FSR 1".into(),
                        "fsr2" => "AMD FSR 2".into(),
                        other if let Some(kind) = Kind::of(other) => match self.upscalers.status() {
                            upscalers::Status::Downloading(k, have, all) if k == kind => format!("{} · {} %", kind.name(), have * 100 / all.max(1)),
                            _ => kind.name().into(),
                        },
                        _ => t("Aucune", "None").to_owned(),
                    }, t("Calcule la 3D plus petite puis l'agrandit proprement : plus d'images par seconde. DLSS demande une carte RTX. Les fichiers de DLSS et de FSR 4.1 (36 à 59 Mo) sont téléchargés chez NVIDIA ou AMD quand tu les choisis. Si le mode n'est pas disponible, le jeu garde son image normale.", "Renders the 3D smaller, then enlarges it cleanly: more frames per second. DLSS needs an RTX card. The files of DLSS and FSR 4.1 (36 to 59 MB) are downloaded from NVIDIA or AMD when you choose them. When a mode is not available the game keeps its normal picture.")),
                ];
                if ["fsr2", "dlss", "fsr"].contains(&s.upscaler.as_str()) {
                    rows.push(row(Key::Quality, t("Qualité", "Quality"), match s.quality.as_str() {
                        "native" => t("Native (la plus belle)", "Native (best looking)"),
                        "balanced" => t("Équilibrée", "Balanced"),
                        "performance" => "Performance",
                        "ultra" => t("Ultra performance", "Ultra performance"),
                        "follow" => t("Celle du jeu", "The game's own"),
                        _ => t("Qualité", "Quality"),
                    }.into(), t("Native : la plus belle image. Performance : le plus d'images par seconde.", "Native: the best picture. Performance: the most frames per second.")));
                }
                rows.extend([
                    row(Key::Rate, t("Images par seconde", "Frame rate"), format!("{} FPS", s.target_fps), t("Le jeu original tourne à 60. Au-dessus, sa vitesse ne change pas, seule l'image est plus fluide.", "The original runs at 60. Above that its speed does not change, only the picture is smoother.")),
                    row(Key::Vsync, "V-Sync", on(s.vsync), t("Évite l'image coupée en deux, avec un peu plus de délai.", "Avoids tearing, with slightly more delay.")),
                    row(Key::Display, t("Affichage", "Display"), match s.display.as_str() { "windowed" => t("Fenêtre", "Window"), "fullscreen" => t("Plein écran", "Full screen"), _ => t("Automatique", "Automatic") }.into(), t("Fenêtre ou plein écran.", "Window or full screen.")),
                    row(Key::Overlay, t("Compteur FPS", "FPS counter"), match s.fps_overlay.as_str() { "compact" => t("Simple", "Compact"), "advanced" => t("Détaillé", "Detailed"), _ => t("Désactivé", "Off") }.into(), t("Affiche les images par seconde pendant le jeu.", "Shows the frame rate while playing.")),
                    row(Key::Gpu, t("Carte graphique", "Graphics card"), match s.gpu.as_str() { "nvidia" => "NVIDIA", "amd" => "AMD", "intel" => "Intel", _ => t("Automatique", "Automatic") }.into(), t("Automatique choisit la carte dédiée. À changer seulement sur un PC portable qui prend la mauvaise.", "Automatic picks the dedicated card. Change it only on a laptop that uses the wrong one.")),
                ]);
                rows
            }
            1 => vec![
                row(Key::Shadows, t("Ombres", "Shadows"), if s.shadows == "default" { t("Celles du jeu", "The game's own").into() } else { s.shadows.clone() }, t("Finesse des ombres. Plus haut, plus lourd.", "Shadow detail. Higher is heavier.")),
                row(Key::Taa, t("Anticrénelage", "Anti-aliasing"), on(s.taa), t("Lisse les bords, avec le système du jeu lui-même.", "Smooths edges with the game's own technique.")),
                row(Key::Bloom, t("Lumières diffuses", "Bloom"), on(s.bloom), t("Halo autour des lumières vives.", "Glow around bright lights.")),
                row(Key::Depth, t("Flou d'arrière-plan", "Depth of field"), on(s.depth_of_field), t("Rend flou ce qui est loin de l'action.", "Blurs what is far from the action.")),
                row(Key::Blur, t("Flou de mouvement", "Motion blur"), on(s.motion_blur), t("Flou dans les mouvements rapides.", "Blur in fast movements.")),
            ],
            2 => vec![
                row(Key::Sound, t("Son du jeu", "Game sound"), on(s.sound), t("Le son original du jeu.", "The game's original sound.")),
                row(Key::Volume, "Volume", format!("{} %", s.volume), t("Volume du jeu seulement.", "Volume of the game only.")),
            ],
            _ => {
                let mut rows = vec![
                row(Key::Language, t("Langue du jeu", "Game language"), if self.cfg.language == "en" { "English" } else { "日本語 (original)" }.into(), t("Le pack anglais est téléchargé et mis à jour tout seul. Les voix restent en japonais.", "The English pack is downloaded and kept up to date by itself. Voices stay Japanese.")),
                row(Key::UiLanguage, t("Langue du launcher", "Launcher language"), if self.cfg.ui_language == "fr" { "Français" } else { "English" }.into(), t("Langue de l'interface du launcher. Enregistrée dans launcher.cfg.", "Language of the launcher interface. Saved in launcher.cfg.")),
                row(Key::Gamepad, t("Manette", "Controller"), match self.cfg.gamepad.as_str() { "sdl3" => "SDL3", "xinput" => "XInput", "none" => t("Aucune", "None"), _ => t("Automatique", "Automatic") }.into(), t("Automatique reconnaît les manettes Xbox, PlayStation et Switch Pro. Clavier et souris marchent toujours.", "Automatic handles Xbox, PlayStation and Switch Pro controllers. Keyboard and mouse always work.")),
                row(Key::InputConfig, t("Config. contrôles", "Input config"), if self.cfg.input_config.trim().is_empty() { t("Par défaut", "Default").into() } else { self.cfg.input_config.clone() }, t("Chemin du fichier de touches personnalisées chargé au lancement (input_config dans launcher.cfg). Lecture seule ici.", "Path of the custom key bindings file loaded at launch (input_config in launcher.cfg). Read-only here.")),
                ];
                if self.place.is_some() {
                    rows.push(row(Key::Updates, t("Mises à jour du launcher", "Launcher updates"), match self.cfg.updates.as_str() { "beta" => t("Bêta", "Beta"), "off" => t("Désactivées", "Off"), _ => "Stable" }.into(), t("Téléchargées toutes seules, puis mises en place au démarrage suivant, dans le même dossier. Tes sauvegardes et tes réglages restent. Bêta : les nouveautés plus tôt, avec plus de bugs.", "Downloaded by themselves, then put in place at the next start, in the same folder. Your saves and settings stay. Beta: new things earlier, with more bugs.")));
                }
                rows
            }
        }
    }

    /// Changes one setting and saves it; a failed save puts the old value back.
    fn change(&mut self, key: Key, by: i32) {
        let (cfg, set) = (self.cfg.clone(), self.set.clone());
        let s = &mut self.set;
        match key {
            Key::Resolution => {
                if self.cfg.render_mode.is_empty() {
                    self.cfg.render_mode = "auto".into();
                }
                step(RENDER_MODES, &mut self.cfg.render_mode, by);
            }
            Key::Upscaler => step(UPSCALERS, &mut s.upscaler, by),
            Key::Quality => step(QUALITIES, &mut s.quality, by),
            Key::Rate => {
                let at = RATES.iter().position(|r| *r == s.target_fps).unwrap_or(0) as i32;
                s.target_fps = RATES[(at + by).rem_euclid(RATES.len() as i32) as usize];
            }
            Key::Vsync => s.vsync = !s.vsync,
            Key::Display => step(DISPLAYS, &mut s.display, by),
            Key::Overlay => step(OVERLAYS, &mut s.fps_overlay, by),
            Key::Gpu => step(GPUS, &mut s.gpu, by),
            Key::Shadows => step(SHADOWS, &mut s.shadows, by),
            Key::Taa => s.taa = !s.taa,
            Key::Bloom => s.bloom = !s.bloom,
            Key::Depth => s.depth_of_field = !s.depth_of_field,
            Key::Blur => s.motion_blur = !s.motion_blur,
            Key::Sound => s.sound = !s.sound,
            Key::Volume => s.volume = s.volume.saturating_add_signed(by * 5).min(100),
            Key::Language => step(crate::core::config::LANGUAGES, &mut self.cfg.language, by),
            Key::UiLanguage => {
                if self.cfg.ui_language.is_empty() {
                    self.cfg.ui_language = "en".into();
                }
                step(crate::core::config::UI_LANGUAGES, &mut self.cfg.ui_language, by);
            }
            Key::Gamepad => step(crate::core::config::GAMEPADS, &mut self.cfg.gamepad, by),
            Key::InputConfig => {}
            Key::Updates => step(update::CHANNELS, &mut self.cfg.updates, by),
        }
        let mut result = Ok(());
        if self.cfg != cfg {
            result = self.cfg.save(Some(&cfg), &self.layout);
        }
        if result.is_ok() {
            result = self.set.save(&set, &self.layout.settings());
        }
        if let Err(e) = result {
            (self.cfg, self.set) = (cfg, set);
            self.say(format!("{}: {e}", self.tr("Réglage non enregistré", "Setting not saved")), true);
        } else if key == Key::UiLanguage {
            self.lang = if self.cfg.ui_language == "fr" { Lang::Fr } else { Lang::En };
        }
    }

    pub(super) fn settings_page(&mut self, ui: &mut Ui, p: &Painter, full: Rect, acts: &[Act]) {
        let title = self.tr("Réglages", "Settings");
        let note = self.tr("Enregistrés tout de suite. Les mêmes se changent aussi dans le jeu avec F1.", "Saved at once. The same settings can be changed in the game with F1.");
        let area = self.frame(p, full, title, note, acts);
        if self.page != Page::Settings {
            return;
        }
        let tabs = [self.tr("Image", "Picture"), self.tr("Effets", "Effects"), self.tr("Son", "Sound"), self.tr("Langue et divers", "Language and more")];
        for a in acts {
            match a {
                Act::PrevTab => self.set_tab((self.tab.min(3) + 3) % 4),
                Act::NextTab => self.set_tab((self.tab.min(3) + 1) % 4),
                _ => {}
            }
        }
        self.tab = self.tab.min(3);
        let mut x = area.left();
        for (i, label) in tabs.iter().enumerate() {
            let on = self.tab == i;
            let g = p.layout_no_wrap((*label).to_owned(), bold(17.0), if on { TEXT } else { DIM });
            let r = Rect::from_min_size(pos2(x, area.top()), vec2(g.size().x + 28.0, 36.0));
            if ui.interact(r, Id::unique(("tab", i)), Sense::click()).on_hover_cursor(CursorIcon::PointingHand).clicked() {
                self.set_tab(i);
            }
            let color = if on { TEXT } else { DIM };
            p.galley(r.center() - g.size() / 2.0, g, color);
            if on {
                p.rect_filled(Rect::from_min_size(pos2(r.left() + 14.0, r.bottom() - 3.0), vec2(r.width() - 28.0, 3.0)), 1, GOLD);
            }
            x = r.right() + 6.0;
        }
        let rows = self.rows();
        self.walk(acts, rows.len());
        let top = area.top() + 52.0;
        let width = area.width() * 0.62;
        let pitch = ((area.bottom() - top) / rows.len().max(8) as f32).min(58.0);
        let mut change = None;
        for (i, row) in rows.iter().enumerate() {
            let r = Rect::from_min_size(pos2(area.left(), top + i as f32 * pitch), vec2(width, pitch - 6.0));
            let readonly = row.key == Key::InputConfig;
            if self.touch(ui, r, i, ("setting", self.tab, i)) && !readonly {
                change = Some((row.key, 1));
            }
            self.entry(ui.ctx(), p, r, i);
            p.text(r.left_center() + vec2(18.0, 0.0), Align2::LEFT_CENTER, row.label, body(17.0), TEXT);
            let on = self.focus == i;
            let mid = r.right() - 150.0;
            fitted(p, pos2(mid, r.center().y), Align2::CENTER_CENTER, 220.0, &row.value, bold(16.0), if readonly { SOFT } else if on { GOLD } else { SOFT });
            if !readonly {
                for (right, dx) in [(false, -126.0), (true, 126.0)] {
                    let c = pos2(mid + dx, r.center().y);
                    let hit = ui.interact(Rect::from_center_size(c, vec2(36.0, r.height())), Id::unique(("arrow", self.tab, i, right)), Sense::click()).on_hover_cursor(CursorIcon::PointingHand);
                    arrow(p, c, right, 5.5, if hit.hovered() { TEXT } else if on { GOLD } else { alpha(DIM, 0.6) });
                    if hit.clicked() {
                        self.focus = i;
                        change = Some((row.key, if right { 1 } else { -1 }));
                    }
                }
                if on {
                    for a in acts {
                        match a {
                            Act::Left => change = Some((row.key, -1)),
                            Act::Right | Act::Accept => change = Some((row.key, 1)),
                            _ => {}
                        }
                    }
                }
            }
        }
        if let Some(row) = rows.get(self.focus) {
            let help = Rect::from_min_max(pos2(area.left() + width + 28.0, top), pos2(area.right(), top + 330.0));
            p.rect_filled(help, 8, PANEL);
            p.rect_filled(Rect::from_min_size(help.min, vec2(help.width(), 2.0)), 0, GOLD);
            p.text(help.min + vec2(22.0, 34.0), Align2::LEFT_CENTER, row.label, bold(19.0), TEXT);
            paragraph(p, help.min + vec2(22.0, 58.0), help.width() - 44.0, row.help, body(16.0), SOFT);
        }
        if let Some((key, by)) = change {
            self.change(key, by);
            if key == Key::Language {
                self.check_english(ui.ctx(), false);
            }
            if key == Key::Updates {
                self.check_update(ui.ctx());
            }
        }
    }
}
