//! Who made what: the page for the people, and the notices their licences ask for.
use super::{App, Page, input::Act, theme::*};
use eframe::egui::{Align2, Painter, Pos2, Rect, Ui, pos2, vec2};

impl App {
    pub(super) fn credits_page(&mut self, _: &mut Ui, p: &Painter, full: Rect, acts: &[Act]) {
        let title = self.tr("Crédits", "Credits");
        let note = self.tr("Projet de fans, sans lien avec TYPE-MOON, Aniplex, Lasengle ou SEGA. Le jeu leur appartient.", "A fan project, not affiliated with TYPE-MOON, Aniplex, Lasengle or SEGA. The game is theirs.");
        let area = self.frame(p, full, title, note, acts);
        if self.page != Page::Credits {
            return;
        }
        let people = [
            ("Dimi-Sama", self.tr("Project Chaldea : la recompilation, le moteur et ce launcher.", "Project Chaldea: the recompilation, the runtime and this launcher.")),
            ("Cloud23333, Three Colors", self.tr("Leur travail pour faire tourner le jeu sur PC.", "Their work on running the game on a PC.")),
            ("scooby", self.tr("La traduction anglaise, FGOAC scooby, téléchargée depuis son dépôt.", "The English translation, FGOAC scooby, downloaded from its own repository.")),
        ];
        let made = [
            ("NVIDIA DLSS", self.tr("© NVIDIA Corporation. NVIDIA, NVIDIA DLSS, NVIDIA NGX et RTX sont des marques de NVIDIA Corporation. Téléchargé chez NVIDIA si tu choisis DLSS.", "© NVIDIA Corporation. NVIDIA, NVIDIA DLSS, NVIDIA NGX and RTX are trademarks of NVIDIA Corporation. Downloaded from NVIDIA when you choose DLSS.")),
            ("AMD FidelityFX Super Resolution", self.tr("© Advanced Micro Devices, Inc. AMD, FidelityFX et FSR sont des marques d'AMD. FSR 1 et 2 sont inclus ; FSR 4.1 est téléchargé chez AMD si tu le choisis ; sous Linux il marche grâce à fsr4up-vk, de auz466.", "© Advanced Micro Devices, Inc. AMD, FidelityFX and FSR are trademarks of AMD. FSR 1 and 2 are included; FSR 4.1 is downloaded from AMD when you choose it; on Linux it runs through fsr4up-vk by auz466.")),
            ("Ghidra SLEIGH · LLVM · SDL · glslang · ash · egui · unRAR · Unifont", self.tr("Les autres outils et bibliothèques utilisés.", "The other tools and libraries in use.")),
        ];
        let half = (area.width() - 28.0) / 2.0;
        for (column, (head, list)) in [(self.tr("Les gens", "People"), &people), (self.tr("Technologies", "Technology"), &made)].into_iter().enumerate() {
            let r = Rect::from_min_size(area.min + vec2(column as f32 * (half + 28.0), 0.0), vec2(half, area.height() - 40.0));
            p.rect_filled(r, 8, PANEL);
            p.rect_filled(Rect::from_min_size(r.min, vec2(r.width(), 2.0)), 0, GOLD);
            p.text(r.min + vec2(22.0, 32.0), Align2::LEFT_CENTER, head, bold(20.0), GOLD);
            let mut y = r.top() + 60.0;
            for (name, text) in list {
                let mut line = |text: &str, font, color, gap| {
                    let at: Pos2 = pos2(r.left() + 22.0, y);
                    y += paragraph(p, at, r.width() - 44.0, text, font, color) + gap;
                };
                line(name, bold(17.0), TEXT, 4.0);
                line(text, body(15.0), SOFT, 18.0);
            }
        }
        let end = self.tr("Logiciel libre, licence GNU GPL version 3, sans garantie. Tous les textes de licence sont dans le dossier du launcher.", "Free software under the GNU GPL version 3, without any warranty. All licence texts are in the launcher's folder.");
        fitted(p, area.left_bottom() - vec2(0.0, 8.0), Align2::LEFT_BOTTOM, area.width(), end, body(14.0), DIM);
    }
}
