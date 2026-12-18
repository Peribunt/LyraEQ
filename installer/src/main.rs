#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod install;
mod payload;
mod win;

use install::{DeviceSelection, ExistingEngine, InstallEvent, InstallOutcome, InstallPlan};
use payload::{APP_VERSION, LICENSE_TEXT, OUTDATED_ENGINE_NOTICE, PRODUCT_NAME};
use eframe::egui;
use egui::{
    Align, Align2, Color32, CornerRadius, FontData, FontDefinitions, FontFamily, FontId, Layout,
    Margin, Pos2, Rect, RichText, ScrollArea, Sense, Stroke, TextStyle, Ui, Vec2,
};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver};
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::Duration;

const BG: Color32 = Color32::from_rgb(14, 9, 12);
const SURFACE: Color32 = Color32::from_rgb(24, 16, 20);
const SURFACE_RAISED: Color32 = Color32::from_rgb(32, 22, 27);
const SURFACE_SOFT: Color32 = Color32::from_rgb(19, 13, 16);
const INPUT_BG: Color32 = Color32::from_rgb(16, 10, 13);
const BORDER: Color32 = Color32::from_rgb(60, 42, 49);
const BORDER_STRONG: Color32 = Color32::from_rgb(88, 60, 69);
const TEXT: Color32 = Color32::from_rgb(247, 236, 238);
const TEXT_SOFT: Color32 = Color32::from_rgb(198, 165, 172);
const TEXT_FAINT: Color32 = Color32::from_rgb(142, 108, 116);
const ACCENT: Color32 = Color32::from_rgb(248, 113, 113);
const ACCENT_STRONG: Color32 = Color32::from_rgb(239, 68, 68);
const ACCENT_DIM: Color32 = Color32::from_rgb(92, 28, 36);
const SUCCESS: Color32 = Color32::from_rgb(74, 222, 128);
const ERROR: Color32 = Color32::from_rgb(255, 120, 142);
const WARNING: Color32 = Color32::from_rgb(251, 191, 36);

#[derive(Clone, Copy, PartialEq, Eq)]
enum Page {
    Welcome,
    License,
    Directory,
    StartMenu,
    Devices,
    Options,
    Ready,
    Installing,
    Finish,
}

impl Page {
    fn step(self) -> Option<(u8, u8)> {
        match self {
            Page::Welcome => Some((1, 7)),
            Page::License => Some((2, 7)),
            Page::Directory => Some((3, 7)),
            Page::StartMenu => Some((4, 7)),
            Page::Devices => Some((5, 7)),
            Page::Options => Some((6, 7)),
            Page::Ready => Some((7, 7)),
            Page::Installing | Page::Finish => None,
        }
    }

    fn previous(self) -> Page {
        match self {
            Page::License => Page::Welcome,
            Page::Directory => Page::License,
            Page::StartMenu => Page::Directory,
            Page::Devices => Page::StartMenu,
            Page::Options => Page::Devices,
            Page::Ready => Page::Options,
            other => other,
        }
    }

    fn next(self) -> Page {
        match self {
            Page::Welcome => Page::License,
            Page::License => Page::Directory,
            Page::Directory => Page::StartMenu,
            Page::StartMenu => Page::Devices,
            Page::Devices => Page::Options,
            Page::Options => Page::Ready,
            other => other,
        }
    }
}

struct SetupApp {
    page: Page,
    install_dir: String,
    start_menu_folder: String,
    start_menu_shortcut: bool,
    desktop_shortcut: bool,
    launch_after_install: bool,
    license_accepted: bool,
    devices: Vec<DeviceSelection>,
    installer_log: Vec<String>,
    install_progress: u8,
    install_status: String,
    install_result: Option<Result<InstallOutcome, String>>,
    receiver: Option<Receiver<InstallEvent>>,
    elevated: bool,
    engine: ExistingEngine,
    engine_dir: String,
}

fn mix_color(a: Color32, b: Color32, t: f32) -> Color32 {
    let t = t.clamp(0.0, 1.0);
    let mix = |x: u8, y: u8| -> u8 {
        ((x as f32) * (1.0 - t) + (y as f32) * t)
            .round()
            .clamp(0.0, 255.0) as u8
    };
    Color32::from_rgb(mix(a.r(), b.r()), mix(a.g(), b.g()), mix(a.b(), b.b()))
}

fn logo_colors() -> (Color32, Color32, Color32) {
    (
        mix_color(SURFACE, ACCENT, 0.10),
        mix_color(BORDER_STRONG, ACCENT, 0.55),
        ACCENT_STRONG,
    )
}

fn inside_rounded_rect(
    x: f32,
    y: f32,
    min_x: f32,
    min_y: f32,
    max_x: f32,
    max_y: f32,
    radius: f32,
) -> bool {
    let radius = radius
        .min((max_x - min_x) * 0.5)
        .min((max_y - min_y) * 0.5)
        .max(0.0);
    let center_x = x.clamp(min_x + radius, max_x - radius);
    let center_y = y.clamp(min_y + radius, max_y - radius);
    let dx = x - center_x;
    let dy = y - center_y;
    dx * dx + dy * dy <= radius * radius
}

fn inside_polygon(x: f32, y: f32, points: &[(f32, f32)]) -> bool {
    let mut inside = false;
    let mut previous = points.len() - 1;
    for (index, &(xi, yi)) in points.iter().enumerate() {
        let (xj, yj) = points[previous];
        if (yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi {
            inside = !inside;
        }
        previous = index;
    }
    inside
}

fn logo_mark_contains(x: f32, y: f32) -> bool {
    let top_serif = [
        (302.0, 389.0),
        (412.0, 389.0),
        (412.0, 397.0),
        (389.0, 416.0),
        (325.0, 416.0),
        (302.0, 398.0),
    ];
    if inside_polygon(x, y, &top_serif) {
        return true;
    }
    if (326.0..=388.0).contains(&x) && (400.0..=691.0).contains(&y) {
        return true;
    }
    if (302.0..=514.0).contains(&x) && (678.0..=691.0).contains(&y) {
        return true;
    }
    if inside_polygon(x, y, &[(326.0, 658.0), (326.0, 678.0), (310.0, 678.0)]) {
        return true;
    }
    if inside_polygon(
        x,
        y,
        &[(507.0, 615.0), (518.0, 615.0), (515.0, 678.0), (469.0, 678.0)],
    ) {
        return true;
    }
    let bars = [
        (473.5f32, 153.0f32),
        (557.5, 293.0),
        (641.5, 389.0),
        (726.0, 243.0),
        (810.0, 119.0),
    ];
    for &(center_x, height) in &bars {
        if inside_rounded_rect(
            x,
            y,
            center_x - 25.0,
            422.0 - height * 0.5,
            center_x + 25.0,
            422.0 + height * 0.5,
            25.0,
        ) {
            return true;
        }
    }
    false
}

fn render_logo_icon(colors: (Color32, Color32, Color32)) -> egui::IconData {
    const ICON_SIZE: u32 = 64;
    const SUPERSAMPLE: u32 = 4;
    let (logo_fill, logo_border, logo_blue) = colors;
    let total_samples = SUPERSAMPLE * SUPERSAMPLE;
    let mut rgba = Vec::with_capacity((ICON_SIZE * ICON_SIZE * 4) as usize);
    for pixel_y in 0..ICON_SIZE {
        for pixel_x in 0..ICON_SIZE {
            let mut red = 0u32;
            let mut green = 0u32;
            let mut blue = 0u32;
            let mut covered = 0u32;
            for sub_y in 0..SUPERSAMPLE {
                for sub_x in 0..SUPERSAMPLE {
                    let u = (pixel_x as f32 + (sub_x as f32 + 0.5) / SUPERSAMPLE as f32)
                        / ICON_SIZE as f32;
                    let v = (pixel_y as f32 + (sub_y as f32 + 0.5) / SUPERSAMPLE as f32)
                        / ICON_SIZE as f32;
                    let x = 165.0 + u * 823.0;
                    let y = 48.0 + v * 823.0;
                    if !inside_rounded_rect(x, y, 165.0, 48.0, 988.0, 871.0, 155.0) {
                        continue;
                    }
                    let color = if logo_mark_contains(x, y) {
                        logo_blue
                    } else if !inside_rounded_rect(
                        x,
                        y,
                        180.0,
                        63.0,
                        973.0,
                        856.0,
                        140.0,
                    ) {
                        logo_border
                    } else {
                        logo_fill
                    };
                    red += color.r() as u32;
                    green += color.g() as u32;
                    blue += color.b() as u32;
                    covered += 1;
                }
            }
            if covered == 0 {
                rgba.extend_from_slice(&[0, 0, 0, 0]);
            } else {
                rgba.push((red / covered) as u8);
                rgba.push((green / covered) as u8);
                rgba.push((blue / covered) as u8);
                rgba.push(((covered * 255) / total_samples) as u8);
            }
        }
    }
    egui::IconData {
        rgba,
        width: ICON_SIZE,
        height: ICON_SIZE,
    }
}

fn window_icon() -> egui::IconData {
    render_logo_icon(logo_colors())
}

fn program_files_dir() -> PathBuf {
    std::env::var_os("ProgramFiles")
        .map(PathBuf::from)
        .unwrap_or_else(|| PathBuf::from("C:\\Program Files"))
}

fn default_install_dir() -> PathBuf {
    let registered = win::existing_install_path().filter(|path| !path.as_os_str().is_empty());
    if let Some(path) = &registered {
        if path.join("EqualizerAPO.dll").is_file() {
            return path.clone();
        }
    }
    let conventional = program_files_dir().join("EqualizerAPO");
    if conventional.join("EqualizerAPO.dll").is_file() {
        return conventional;
    }
    registered.unwrap_or_else(|| program_files_dir().join("Lyra EQ"))
}

impl SetupApp {
    fn new(elevated: bool, install_dir_override: Option<PathBuf>) -> Self {
        let install_dir = install_dir_override
            .filter(|path| !path.as_os_str().is_empty())
            .unwrap_or_else(default_install_dir);
        let install_text = install_dir.to_string_lossy().to_string();
        let engine = install::inspect_existing_engine(Path::new(&install_text));
        let devices = win::enumerate_devices()
            .into_iter()
            .map(|device| DeviceSelection {
                selected: device.installed,
                device,
            })
            .collect();
        SetupApp {
            page: Page::Welcome,
            install_dir: install_text.clone(),
            start_menu_folder: "Lyra EQ".to_string(),
            start_menu_shortcut: true,
            desktop_shortcut: true,
            launch_after_install: true,
            license_accepted: false,
            devices,
            installer_log: Vec::new(),
            install_progress: 0,
            install_status: String::new(),
            install_result: None,
            receiver: None,
            elevated,
            engine,
            engine_dir: install_text,
        }
    }

    fn refresh_engine_detection(&mut self) {
        let current = self
            .install_dir
            .trim()
            .trim_matches('"')
            .to_string();
        if current != self.engine_dir {
            self.engine_dir = current;
            self.engine = install::inspect_existing_engine(Path::new(&self.engine_dir));
        }
    }

    fn selected_count(&self) -> usize {
        self.devices.iter().filter(|selection| selection.selected).count()
    }

    fn selected_playback(&self) -> usize {
        self.devices
            .iter()
            .filter(|selection| selection.selected && !selection.device.input)
            .count()
    }

    fn selected_capture(&self) -> usize {
        self.devices
            .iter()
            .filter(|selection| selection.selected && selection.device.input)
            .count()
    }

    fn can_continue(&self) -> bool {
        match self.page {
            Page::Welcome => true,
            Page::License => self.license_accepted,
            Page::Directory => !self.install_dir.trim().is_empty(),
            Page::StartMenu => {
                !self.start_menu_shortcut || !self.start_menu_folder.trim().is_empty()
            }
            Page::Devices => self.selected_count() > 0,
            Page::Options => true,
            Page::Ready => true,
            Page::Installing | Page::Finish => false,
        }
    }

    fn refresh_devices(&mut self) {
        let previous: Vec<(String, bool)> = self
            .devices
            .iter()
            .map(|selection| (selection.device.id.clone(), selection.selected))
            .collect();
        let mut next = Vec::new();
        for device in win::enumerate_devices() {
            let selected = previous
                .iter()
                .find(|(id, _)| id.eq_ignore_ascii_case(&device.id))
                .map(|(_, selected)| *selected)
                .unwrap_or(device.installed);
            next.push(DeviceSelection { device, selected });
        }
        self.devices = next;
    }

    fn start_install(&mut self) {
        let plan = InstallPlan {
            install_dir: PathBuf::from(self.install_dir.trim().trim_matches('"')),
            start_menu_folder: self.start_menu_folder.trim().to_string(),
            start_menu_shortcut: self.start_menu_shortcut,
            desktop_shortcut: self.desktop_shortcut,
            launch_after_install: self.launch_after_install,
            devices: self.devices.clone(),
        };
        self.installer_log.clear();
        self.install_progress = 0;
        self.install_status = "Starting installation...".to_string();
        self.install_result = None;
        let (sender, receiver) = mpsc::channel();
        self.receiver = Some(receiver);
        std::thread::spawn(move || install::execute_install(&plan, &sender));
    }

    fn poll_install(&mut self, ctx: &egui::Context) {
        let mut events = Vec::new();
        if let Some(receiver) = &self.receiver {
            while let Ok(event) = receiver.try_recv() {
                events.push(event);
            }
        }
        let mut done: Option<Result<InstallOutcome, String>> = None;
        for event in events {
            match event {
                InstallEvent::Progress(percent, text) => {
                    self.install_progress = percent;
                    self.install_status = text;
                }
                InstallEvent::Log(line) => self.installer_log.push(line),
                InstallEvent::Done(result) => {
                    done = Some(result);
                }
            }
        }
        if let Some(result) = done {
            self.receiver = None;
            self.install_result = Some(result.clone());
            self.page = Page::Finish;
            match result {
                Ok(_) => {
                    self.install_progress = 100;
                    self.install_status = "Installation complete".to_string();
                }
                Err(error) => {
                    self.install_status = "Installation failed".to_string();
                    self.installer_log.push(format!("ERROR: {}", error));
                }
            }
        } else if self.receiver.is_some() {
            ctx.request_repaint_after(Duration::from_millis(50));
        }
    }

    fn draw_header(&self, ctx: &egui::Context) {
        egui::TopBottomPanel::top("setup_header")
            .frame(
                egui::Frame::new()
                    .fill(SURFACE)
                    .stroke(Stroke::new(1.0, BORDER))
                    .inner_margin(Margin::symmetric(22, 14)),
            )
            .show(ctx, |ui| {
                ui.allocate_ui_with_layout(
                    Vec2::new(ui.available_width(), 44.0),
                    Layout::left_to_right(Align::Center),
                    |ui| {
                        brand_mark(ui);
                        ui.add_space(10.0);
                        ui.vertical(|ui| {
                            ui.label(RichText::new("Lyra EQ Setup").font(heading_font(22.0)).color(TEXT));
                            ui.label(
                                RichText::new(format!(
                                    "{} {}  ·  Equalizer APO engine + Lyra EQ desktop app",
                                    PRODUCT_NAME, APP_VERSION
                                ))
                                .font(FontId::proportional(11.0))
                                .color(TEXT_SOFT),
                            );
                        });
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            if let Some((step, total)) = self.page.step() {
                                ui.label(
                                    RichText::new(format!("Step {} of {}", step, total))
                                        .font(heading_font(12.0))
                                        .color(TEXT_SOFT),
                                );
                            }
                            if !self.elevated {
                                ui.label(
                                    RichText::new("Preview (not elevated)")
                                        .font(FontId::proportional(11.0))
                                        .color(WARNING),
                                );
                            }
                        });
                    },
                );
            });
    }

    fn draw_nav(&mut self, ctx: &egui::Context) -> (bool, bool, bool, bool, bool) {
        let mut go_back = false;
        let mut go_next = false;
        let mut cancel = false;
        let mut start_install = false;
        let mut finish = false;
        egui::TopBottomPanel::bottom("setup_nav")
            .frame(
                egui::Frame::new()
                    .fill(SURFACE)
                    .stroke(Stroke::new(1.0, BORDER))
                    .inner_margin(Margin::symmetric(22, 12)),
            )
            .show(ctx, |ui| {
                ui.allocate_ui_with_layout(
                    Vec2::new(ui.available_width(), 36.0),
                    Layout::left_to_right(Align::Center),
                    |ui| {
                        if matches!(
                            self.page,
                            Page::License
                                | Page::Directory
                                | Page::StartMenu
                                | Page::Devices
                                | Page::Options
                                | Page::Ready
                        ) {
                            if nav_button(ui, "Back", false, true).clicked() {
                                go_back = true;
                            }
                        }
                        if !matches!(self.page, Page::Installing | Page::Finish) {
                            ui.add_space(6.0);
                            if nav_button(ui, "Cancel", false, true).clicked() {
                                cancel = true;
                            }
                        }
                        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
                            match self.page {
                                Page::Welcome
                                | Page::License
                                | Page::Directory
                                | Page::StartMenu
                                | Page::Devices
                                | Page::Options => {
                                    let enabled = self.can_continue();
                                    if nav_button(ui, "Next >", true, enabled).clicked() && enabled {
                                        go_next = true;
                                    }
                                }
                                Page::Ready => {
                                    if nav_button(ui, "Install", true, true).clicked() {
                                        start_install = true;
                                    }
                                }
                                Page::Installing => {
                                    ui.label(RichText::new("Installing...").color(TEXT_SOFT));
                                }
                                Page::Finish => {
                                    let label = if self.install_result.as_ref().map(|result| result.is_ok()).unwrap_or(false) {
                                        "Finish"
                                    } else {
                                        "Close"
                                    };
                                    if nav_button(ui, label, true, true).clicked() {
                                        finish = true;
                                    }
                                }
                            }
                        });
                    },
                );
            });
        (go_back, go_next, cancel, start_install, finish)
    }

    fn draw_page(&mut self, ui: &mut Ui) {
        match self.page {
            Page::Welcome => self.draw_welcome(ui),
            Page::License => self.draw_license(ui),
            Page::Directory => self.draw_directory(ui),
            Page::StartMenu => self.draw_start_menu(ui),
            Page::Devices => self.draw_devices(ui),
            Page::Options => self.draw_options(ui),
            Page::Ready => self.draw_ready(ui),
            Page::Installing => self.draw_installing(ui),
            Page::Finish => self.draw_finish(ui),
        }
    }

    fn draw_welcome(&mut self, ui: &mut Ui) {
        page_heading(ui, "Welcome to Lyra EQ Setup");
        ui.add_space(6.0);
        ui.label(body_text(
            "This wizard installs Lyra EQ together with the optimized Equalizer APO audio processing engine.",
            13.0,
            TEXT_SOFT,
        ));
        ui.add_space(12.0);
        engine_notice_card(ui, &self.engine);
        ui.add_space(12.0);
        info_card(ui, |ui| {
            bullet(ui, "Choose the playback and capture audio devices Lyra EQ should process.");
            bullet(ui, "Installs LyraEQ.exe, EqualizerAPO.dll and the optimized audio runtime.");
            bullet(ui, "Preserves existing EQ configuration files and the legacy Equalizer APO Uninstall.exe when upgrading.");
            bullet(ui, "Keeps the refined Equalizer APO engine available to other Equalizer APO-compatible applications.");
            bullet(ui, "Creates optional desktop/Start Menu shortcuts and a dedicated LyraEQ-Uninstall.exe.");
            bullet(ui, "Configures only the audio devices you select for Lyra EQ / Equalizer APO support.");
        });
        ui.add_space(14.0);
        ui.label(body_text(
            "Click Next to review the license agreement and choose your installation options.",
            11.5,
            TEXT_FAINT,
        ));
    }

    fn draw_license(&mut self, ui: &mut Ui) {
        page_heading(ui, "License Agreement");
        ui.add_space(4.0);
        ui.label(body_text(
            "Lyra EQ includes the Equalizer APO audio engine, licensed under the GNU General Public License v2. Please review and accept the agreement to continue.",
            12.0,
            TEXT_SOFT,
        ));
        ui.add_space(10.0);
        egui::Frame::new()
            .fill(SURFACE_SOFT)
            .stroke(Stroke::new(1.0, BORDER))
            .corner_radius(8)
            .inner_margin(Margin::same(12))
            .show(ui, |ui| {
                ScrollArea::vertical()
                    .id_salt("license_scroll")
                    .max_height(310.0)
                    .show(ui, |ui| {
                        ui.label(
                            RichText::new(LICENSE_TEXT)
                                .font(FontId::monospace(10.5))
                                .color(TEXT_SOFT),
                        );
                    });
            });
        ui.add_space(10.0);
        ui.checkbox(
            &mut self.license_accepted,
            RichText::new("I accept the terms of the License Agreement").color(TEXT),
        );
    }

    fn draw_directory(&mut self, ui: &mut Ui) {
        page_heading(ui, "Choose Install Location");
        ui.add_space(4.0);
        ui.label(body_text(
            "Lyra EQ will be installed into the following folder. Existing Equalizer APO configuration files in this folder are left untouched.",
            12.0,
            TEXT_SOFT,
        ));
        ui.add_space(14.0);
        field_label(ui, "Installation folder");
        ui.horizontal(|ui| {
            let button_width = 108.0;
            let edit_width = (ui.available_width() - button_width - 8.0).max(240.0);
            ui.add_sized(
                [edit_width, 32.0],
                egui::TextEdit::singleline(&mut self.install_dir)
                    .vertical_align(Align::Center)
                    .margin(Margin::symmetric(10, 0)),
            );
            if nav_button(ui, "Browse...", false, true).clicked() {
                let start_dir = PathBuf::from(self.install_dir.trim());
                let dialog = rfd::FileDialog::new().set_title("Select installation folder");
                let dialog = if start_dir.exists() {
                    dialog.set_directory(&start_dir)
                } else {
                    dialog
                };
                if let Some(folder) = dialog.pick_folder() {
                    self.install_dir = folder.to_string_lossy().to_string();
                }
            }
        });
        self.refresh_engine_detection();
        ui.add_space(10.0);
        engine_notice_card(ui, &self.engine);
        ui.add_space(10.0);
        let path = Path::new(self.install_dir.trim());
        if !self.install_dir.trim().is_empty() {
            let config_exists = path.join("config").join("config.txt").exists();
            info_card(ui, |ui| {
                ui.label(body_text(
                    "The installer will place LyraEQ.exe, EqualizerAPO.dll, FFT/audio runtime DLLs, license and config templates in this folder.",
                    11.0,
                    TEXT_SOFT,
                ));
                if config_exists {
                    ui.add_space(4.0);
                    ui.label(body_text(
                        "Existing config.txt found — it will be preserved and used by Lyra EQ.",
                        11.0,
                        SUCCESS,
                    ));
                }
            });
        }
    }

    fn draw_start_menu(&mut self, ui: &mut Ui) {
        page_heading(ui, "Start Menu Shortcuts");
        ui.add_space(4.0);
        ui.label(body_text(
            "Choose whether to create Start Menu shortcuts and which Start Menu folder to use.",
            12.0,
            TEXT_SOFT,
        ));
        ui.add_space(14.0);
        ui.checkbox(
            &mut self.start_menu_shortcut,
            RichText::new("Create Start Menu shortcuts").color(TEXT),
        );
        ui.add_space(10.0);
        ui.add_enabled_ui(self.start_menu_shortcut, |ui| {
            field_label(ui, "Start Menu folder");
            ui.add_sized(
                [ui.available_width(), 32.0],
                egui::TextEdit::singleline(&mut self.start_menu_folder)
                    .vertical_align(Align::Center)
                    .margin(Margin::symmetric(10, 0)),
            );
        });
        if self.start_menu_shortcut && self.start_menu_folder.trim().is_empty() {
            ui.add_space(4.0);
            ui.label(body_text(
                "Enter a Start Menu folder name to continue.",
                11.0,
                WARNING,
            ));
        }
        ui.add_space(12.0);
        info_card(ui, |ui| {
            ui.label(body_text(
                if self.start_menu_shortcut {
                    "Shortcuts created in this folder: Lyra EQ and Uninstall Lyra EQ."
                } else {
                    "Start Menu shortcuts will not be created."
                },
                11.0,
                TEXT_SOFT,
            ));
        });
    }

    fn draw_devices(&mut self, ui: &mut Ui) {
        page_heading(ui, "Select Audio Devices");
        ui.add_space(4.0);
        ui.label(body_text(
            "Select the playback and capture devices Lyra EQ should process through Equalizer APO. Installing for a device enables the Lyra EQ / Equalizer APO audio processing object on that device.",
            12.0,
            TEXT_SOFT,
        ));
        ui.add_space(10.0);
        ui.horizontal_wrapped(|ui| {
            if nav_button(ui, "Refresh", false, true).clicked() {
                self.refresh_devices();
            }
            if nav_button(ui, "Select all playback", false, true).clicked() {
                for selection in &mut self.devices {
                    if !selection.device.input {
                        selection.selected = true;
                    }
                }
            }
            if nav_button(ui, "Select all capture", false, true).clicked() {
                for selection in &mut self.devices {
                    if selection.device.input {
                        selection.selected = true;
                    }
                }
            }
            if nav_button(ui, "Clear", false, true).clicked() {
                for selection in &mut self.devices {
                    selection.selected = false;
                }
            }
        });
        ui.add_space(8.0);
        ui.label(body_text(
            format!(
                "{} selected ({} playback, {} capture)",
                self.selected_count(),
                self.selected_playback(),
                self.selected_capture()
            ),
            11.5,
            if self.selected_count() > 0 { SUCCESS } else { WARNING },
        ));
        ui.add_space(6.0);
        egui::Frame::new()
            .fill(SURFACE_SOFT)
            .stroke(Stroke::new(1.0, BORDER))
            .corner_radius(8)
            .inner_margin(Margin::same(10))
            .show(ui, |ui| {
                ScrollArea::vertical()
                    .id_salt("devices_scroll")
                    .auto_shrink([false, false])
                    .max_height(292.0)
                    .show(ui, |ui| {
                        if self.devices.is_empty() {
                            ui.label(body_text(
                                "No audio devices were found. Connect or enable an audio device, then click Refresh.",
                                12.0,
                                TEXT_FAINT,
                            ));
                        }
                        let playback: Vec<usize> = (0..self.devices.len())
                            .filter(|&index| !self.devices[index].device.input)
                            .collect();
                        let capture: Vec<usize> = (0..self.devices.len())
                            .filter(|&index| self.devices[index].device.input)
                            .collect();
                        device_group(ui, "Playback devices", &playback, &mut self.devices);
                        ui.add_space(8.0);
                        device_group(ui, "Capture devices", &capture, &mut self.devices);
                    });
            });
        ui.add_space(6.0);
        if self.selected_count() == 0 {
            ui.label(body_text(
                "Select at least one audio device to continue.",
                11.0,
                WARNING,
            ));
        }
        if !self.elevated {
            ui.label(body_text(
                "Preview mode: run without --no-elevate to install with administrator rights.",
                10.5,
                WARNING,
            ));
        }
    }

    fn draw_options(&mut self, ui: &mut Ui) {
        page_heading(ui, "Installation Options");
        ui.add_space(4.0);
        ui.label(body_text(
            "All required Lyra EQ and Equalizer APO components will be installed.",
            12.0,
            TEXT_SOFT,
        ));
        ui.add_space(12.0);
        info_card(ui, |ui| {
            component_row(ui, "Lyra EQ desktop application (LyraEQ.exe)");
            component_row(ui, "Equalizer APO engine — optimized x64 runtime (EqualizerAPO.dll, FFT/audio libraries)");
            component_row(ui, "Equalizer APO configuration examples and License.txt");
            component_row(ui, "Uninstaller and optional desktop / Start Menu shortcuts");
        });
        ui.add_space(14.0);
        field_label(ui, "Additional options");
        ui.checkbox(
            &mut self.desktop_shortcut,
            RichText::new("Create a desktop shortcut").color(TEXT),
        );
        ui.add_space(6.0);
        ui.checkbox(
            &mut self.start_menu_shortcut,
            RichText::new("Create Start Menu shortcuts").color(TEXT),
        );
        ui.add_space(6.0);
        ui.checkbox(
            &mut self.launch_after_install,
            RichText::new("Launch Lyra EQ after installation").color(TEXT),
        );
        ui.add_space(12.0);
        ui.label(body_text(
            "The Windows Audio service will be restarted automatically after installation so the updated engine can load.",
            11.0,
            TEXT_FAINT,
        ));
    }

    fn draw_ready(&mut self, ui: &mut Ui) {
        page_heading(ui, "Ready to Install");
        ui.add_space(4.0);
        ui.label(body_text(
            "Review the installation summary below, then click Install to begin.",
            12.0,
            TEXT_SOFT,
        ));
        ui.add_space(14.0);
        info_card(ui, |ui| {
            summary_row(ui, "Install folder", self.install_dir.trim());
            let start_menu_summary = if !self.start_menu_shortcut {
                "No".to_string()
            } else if self.start_menu_folder.trim().is_empty() {
                "Yes (folder required)".to_string()
            } else {
                self.start_menu_folder.trim().to_string()
            };
            summary_row(ui, "Start Menu shortcuts", &start_menu_summary);
            summary_row(
                ui,
                "Audio devices",
                &format!(
                    "{} selected ({} playback, {} capture)",
                    self.selected_count(),
                    self.selected_playback(),
                    self.selected_capture()
                ),
            );
            summary_row(ui, "Equalizer APO engine", engine_summary(&self.engine));
            if self.engine.is_legacy() {
                summary_row(ui, "Legacy backup", "Full backup before upgrade");
            }
            summary_row(ui, "Desktop shortcut", if self.desktop_shortcut { "Yes" } else { "No" });
            summary_row(ui, "Launch after install", if self.launch_after_install { "Yes" } else { "No" });
        });
        if let ExistingEngine::Legacy { path } = &self.engine {
            ui.add_space(10.0);
            info_card(ui, |ui| {
                ui.label(body_text(
                    "The existing legacy Equalizer APO installation will be upgraded to the refined engine bundled with Lyra EQ.",
                    11.0,
                    WARNING,
                ));
                ui.add_space(3.0);
                ui.label(body_text(
                    format!(
                        "Backup destination: {}",
                        install::legacy_backup_preview(path)
                    ),
                    11.0,
                    TEXT_SOFT,
                ));
            });
        } else if let ExistingEngine::Outdated { path } = &self.engine {
            ui.add_space(10.0);
            info_card(ui, |ui| {
                ui.label(body_text(OUTDATED_ENGINE_NOTICE, 11.0, WARNING));
                ui.add_space(3.0);
                ui.label(body_text(
                    format!(
                        "The Equalizer APO engine at {} will be updated to the version bundled with this installer. Configuration, device setup and any existing legacy backup are preserved.",
                        path.display()
                    ),
                    11.0,
                    TEXT_SOFT,
                ));
            });
        } else if self.engine.is_refined() {
            ui.add_space(10.0);
            ui.label(body_text(
                "The refined Equalizer APO engine is already installed — no legacy backup is required.",
                11.0,
                SUCCESS,
            ));
        }
        ui.add_space(12.0);
        if !self.elevated {
            ui.label(body_text(
                "Preview mode: installation requires administrator privileges.",
                11.0,
                WARNING,
            ));
        }
        ui.label(body_text(
            "Audio playback may briefly stop while the Windows Audio service restarts.",
            11.0,
            TEXT_FAINT,
        ));
    }

    fn draw_installing(&mut self, ui: &mut Ui) {
        page_heading(ui, "Installing Lyra EQ");
        ui.add_space(8.0);
        ui.label(body_text(
            if self.install_status.is_empty() {
                "Preparing installation..."
            } else {
                &self.install_status
            },
            12.5,
            TEXT,
        ));
        ui.add_space(10.0);
        let progress = (self.install_progress as f32 / 100.0).clamp(0.0, 1.0);
        let (rect, _) = ui.allocate_exact_size(Vec2::new(ui.available_width(), 18.0), Sense::hover());
        let painter = ui.painter();
        painter.rect_filled(rect, CornerRadius::same(6), SURFACE_SOFT);
        let fill = Rect::from_min_size(rect.min, Vec2::new(rect.width() * progress, rect.height()));
        if progress > 0.0 {
            painter.rect_filled(fill, CornerRadius::same(6), ACCENT_STRONG);
        }
        painter.text(
            rect.center(),
            Align2::CENTER_CENTER,
            format!("{}%", self.install_progress),
            heading_font(11.0),
            TEXT,
        );
        ui.add_space(12.0);
        egui::Frame::new()
            .fill(SURFACE_SOFT)
            .stroke(Stroke::new(1.0, BORDER))
            .corner_radius(8)
            .inner_margin(Margin::same(10))
            .show(ui, |ui| {
                ScrollArea::vertical()
                    .id_salt("install_log_scroll")
                    .auto_shrink([false, false])
                    .max_height(260.0)
                    .stick_to_bottom(true)
                    .show(ui, |ui| {
                        if self.installer_log.is_empty() {
                            ui.label(body_text("Waiting for installation steps...", 11.0, TEXT_FAINT));
                        }
                        for line in &self.installer_log {
                            ui.label(
                                RichText::new(line)
                                    .font(FontId::monospace(10.5))
                                    .color(if line.starts_with("Warning") || line.starts_with("ERROR") {
                                        WARNING
                                    } else {
                                        TEXT_SOFT
                                    }),
                            );
                        }
                    });
            });
    }

    fn draw_finish(&mut self, ui: &mut Ui) {
        let outcome = match &self.install_result {
            Some(Ok(outcome)) => Some(outcome.clone()),
            _ => None,
        };
        if let Some(outcome) = outcome {
            ui.label(RichText::new("Installation complete").font(heading_font(22.0)).color(SUCCESS));
            ui.add_space(8.0);
            ui.label(body_text(
                "Lyra EQ and the Equalizer APO engine were installed successfully.",
                13.0,
                TEXT,
            ));
            ui.add_space(10.0);
            info_card(ui, |ui| {
                summary_row(ui, "Install folder", self.install_dir.trim());
                summary_row(
                    ui,
                    "Devices configured",
                    &format!(
                        "{} ({} playback, {} capture)",
                        self.selected_count(),
                        self.selected_playback(),
                        self.selected_capture()
                    ),
                );
                summary_row(ui, "Equalizer APO engine", engine_outcome_summary(&outcome.previous_engine));
            });
            if let Some(backup) = &outcome.legacy_backup {
                ui.add_space(10.0);
                info_card(ui, |ui| {
                    ui.label(body_text(
                        "Backup of the previous legacy Equalizer APO installation",
                        11.5,
                        WARNING,
                    ));
                    ui.add_space(3.0);
                    ui.label(body_text(backup.to_string_lossy().to_string(), 11.0, TEXT_SOFT));
                });
            } else if outcome.previous_engine.is_outdated() {
                ui.add_space(10.0);
                ui.label(body_text(
                    "Outdated Lyra Equalizer APO engine updated to the current bundled version.",
                    11.0,
                    SUCCESS,
                ));
            } else if outcome.previous_engine.is_refined() {
                ui.add_space(10.0);
                ui.label(body_text(
                    "Refined Equalizer APO was already installed — no legacy backup was required.",
                    11.0,
                    SUCCESS,
                ));
            }
            ui.add_space(12.0);
            ui.checkbox(
                &mut self.launch_after_install,
                RichText::new("Launch Lyra EQ when I click Finish").color(TEXT),
            );
            ui.add_space(6.0);
            ui.label(body_text(
                "If audio does not update immediately, restart Windows Audio or reboot Windows.",
                11.0,
                TEXT_FAINT,
            ));
        } else {
            ui.label(RichText::new("Installation failed").font(heading_font(22.0)).color(ERROR));
            ui.add_space(8.0);
            let error = self
                .install_result
                .as_ref()
                .and_then(|result| result.as_ref().err())
                .cloned()
                .unwrap_or_else(|| "Unknown error".to_string());
            ui.label(body_text(&error, 12.0, ERROR));
            ui.add_space(10.0);
            ui.label(body_text(
                "Fix the issue above and run Lyra EQ Setup again.",
                11.5,
                TEXT_SOFT,
            ));
            if !self.installer_log.is_empty() {
                ui.add_space(10.0);
                egui::Frame::new()
                    .fill(SURFACE_SOFT)
                    .stroke(Stroke::new(1.0, BORDER))
                    .corner_radius(8)
                    .inner_margin(Margin::same(10))
                    .show(ui, |ui| {
                        ScrollArea::vertical()
                            .id_salt("finish_log_scroll")
                            .auto_shrink([false, false])
                            .max_height(190.0)
                            .stick_to_bottom(true)
                            .show(ui, |ui| {
                                for line in &self.installer_log {
                                    ui.label(
                                        RichText::new(line)
                                            .font(FontId::monospace(10.5))
                                            .color(TEXT_SOFT),
                                    );
                                }
                            });
                    });
            }
        }
    }
}

impl eframe::App for SetupApp {
    fn clear_color(&self, _visuals: &egui::Visuals) -> [f32; 4] {
        [BG.r() as f32 / 255.0, BG.g() as f32 / 255.0, BG.b() as f32 / 255.0, 1.0]
    }

    fn update(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        apply_dark_titlebar();
        self.refresh_engine_detection();
        self.poll_install(ctx);
        self.draw_header(ctx);
        let (go_back, go_next, cancel, start_install, finish) = self.draw_nav(ctx);
        egui::CentralPanel::default()
            .frame(
                egui::Frame::new()
                    .fill(BG)
                    .inner_margin(Margin::symmetric(28, 22)),
            )
            .show(ctx, |ui| {
                egui::Frame::new()
                    .fill(SURFACE)
                    .stroke(Stroke::new(1.0, BORDER))
                    .corner_radius(12)
                    .inner_margin(Margin::same(22))
                    .show(ui, |ui| {
                        ui.set_min_width(ui.available_width());
                        ScrollArea::vertical()
                            .id_salt("page_scroll")
                            .auto_shrink([false, false])
                            .show(ui, |ui| {
                                ui.set_width(ui.available_width());
                                self.draw_page(ui);
                            });
                    });
            });
        if go_back {
            self.page = self.page.previous();
        }
        if go_next {
            self.page = self.page.next();
        }
        if start_install {
            self.page = Page::Installing;
            self.start_install();
        }
        if cancel {
            ctx.send_viewport_cmd(egui::ViewportCommand::Close);
        }
        if finish {
            let success = self.install_result.as_ref().map(|result| result.is_ok()).unwrap_or(false);
            if success && self.launch_after_install {
                let exe = PathBuf::from(self.install_dir.trim()).join("LyraEQ.exe");
                if let Err(error) = win::launch_unelevated(&exe) {
                    win::show_warning("Lyra EQ", &format!("Could not launch Lyra EQ: {}", error));
                }
            }
            ctx.send_viewport_cmd(egui::ViewportCommand::Close);
        }
    }
}

fn page_heading(ui: &mut Ui, text: &str) {
    ui.label(RichText::new(text).font(heading_font(22.0)).color(TEXT));
}

fn field_label(ui: &mut Ui, text: &str) {
    ui.label(RichText::new(text).font(FontId::proportional(11.5)).color(TEXT_FAINT));
    ui.add_space(3.0);
}

fn body_text(text: impl Into<String>, size: f32, color: Color32) -> RichText {
    RichText::new(text.into()).font(FontId::proportional(size)).color(color)
}

fn heading_font(size: f32) -> FontId {
    FontId::new(size, FontFamily::Name("semibold".into()))
}

fn nav_button(ui: &mut Ui, text: &str, primary: bool, enabled: bool) -> egui::Response {
    let (fill, stroke, fg) = if primary {
        (ACCENT_DIM, ACCENT, Color32::WHITE)
    } else {
        (SURFACE_RAISED, BORDER_STRONG, TEXT)
    };
    let button = egui::Button::new(RichText::new(text).font(FontId::proportional(12.5)).color(fg))
        .fill(fill)
        .stroke(Stroke::new(1.0, stroke))
        .corner_radius(6)
        .min_size(Vec2::new(108.0, 34.0));
    ui.add_enabled(enabled, button)
}

fn engine_summary(engine: &ExistingEngine) -> &'static str {
    match engine {
        ExistingEngine::Legacy { .. } => "Legacy — will be upgraded + backed up",
        ExistingEngine::Refined { .. } => "Refined engine already installed",
        ExistingEngine::Outdated { .. } => "Outdated Lyra Equalizer APO — will be updated",
        ExistingEngine::None => "Fresh refined engine installation",
    }
}

fn engine_outcome_summary(engine: &ExistingEngine) -> &'static str {
    match engine {
        ExistingEngine::Legacy { .. } => "Legacy installation upgraded to refined engine",
        ExistingEngine::Refined { .. } => "Refined engine already installed",
        ExistingEngine::Outdated { .. } => "Outdated Lyra Equalizer APO updated",
        ExistingEngine::None => "Fresh refined engine installed",
    }
}

fn engine_notice_card(ui: &mut Ui, engine: &ExistingEngine) {
    match engine {
        ExistingEngine::Legacy { path } => {
            let body = format!(
                "Found at {}. Lyra EQ will upgrade this legacy Equalizer APO installation to the refined Equalizer APO engine that is part of Lyra EQ. A full backup of the old installation will be created before any files are replaced.",
                path.display()
            );
            let detail = format!(
                "Backup folder: {}",
                install::legacy_backup_preview(path)
            );
            engine_card(
                ui,
                "Existing legacy Equalizer APO installation detected",
                &body,
                Some(&detail),
                WARNING,
                Color32::from_rgb(42, 31, 16),
            );
        }
        ExistingEngine::Outdated { path } => {
            let body = format!(
                "Found at {}. This installation contains an older Lyra Equalizer APO engine. Lyra EQ will update the Equalizer APO engine files to the version bundled with this installer while preserving configuration, device setup and any existing legacy backup.",
                path.display()
            );
            engine_card(
                ui,
                OUTDATED_ENGINE_NOTICE,
                &body,
                None,
                WARNING,
                Color32::from_rgb(42, 31, 16),
            );
        }
        ExistingEngine::Refined { path } => {
            let body = format!(
                "Found at {}. This installation already uses the refined Equalizer APO engine bundled with Lyra EQ, so it will be kept in place and no legacy backup is needed.",
                path.display()
            );
            engine_card(
                ui,
                "Refined Equalizer APO installation detected",
                &body,
                None,
                SUCCESS,
                Color32::from_rgb(16, 34, 24),
            );
        }
        ExistingEngine::None => {
            engine_card(
                ui,
                "No existing Equalizer APO installation detected",
                "A fresh installation using the refined Equalizer APO engine bundled with Lyra EQ will be created.",
                None,
                TEXT_FAINT,
                SURFACE_SOFT,
            );
        }
    }
}

fn engine_card(
    ui: &mut Ui,
    title: &str,
    body: &str,
    detail: Option<&str>,
    accent: Color32,
    fill: Color32,
) {
    egui::Frame::new()
        .fill(fill)
        .stroke(Stroke::new(1.0, accent))
        .corner_radius(8)
        .inner_margin(Margin::same(14))
        .show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.label(RichText::new(title).font(heading_font(13.0)).color(accent));
            ui.add_space(4.0);
            ui.label(body_text(body, 11.5, TEXT_SOFT));
            if let Some(detail) = detail {
                ui.add_space(4.0);
                ui.label(body_text(detail, 10.5, accent));
            }
        });
}

fn info_card(ui: &mut Ui, add_contents: impl FnOnce(&mut Ui)) {
    egui::Frame::new()
        .fill(SURFACE_SOFT)
        .stroke(Stroke::new(1.0, BORDER))
        .corner_radius(8)
        .inner_margin(Margin::same(14))
        .show(ui, |ui| {
            ui.set_width(ui.available_width());
            ui.vertical(|ui| {
                ui.set_width(ui.available_width());
                add_contents(ui);
            });
        });
}

fn bullet(ui: &mut Ui, text: &str) {
    ui.horizontal(|ui| {
        ui.label(RichText::new("•").color(ACCENT));
        ui.label(body_text(text, 12.0, TEXT_SOFT));
    });
}

fn component_row(ui: &mut Ui, text: &str) {
    ui.horizontal(|ui| {
        ui.label(RichText::new("✓").color(SUCCESS));
        ui.label(body_text(text, 12.0, TEXT_SOFT));
    });
}

fn summary_row(ui: &mut Ui, label: &str, value: &str) {
    ui.horizontal(|ui| {
        ui.label(body_text(label, 11.5, TEXT_FAINT));
        ui.with_layout(Layout::right_to_left(Align::Center), |ui| {
            ui.label(body_text(value, 12.0, TEXT));
        });
    });
}

fn device_group(ui: &mut Ui, title: &str, indices: &[usize], devices: &mut [DeviceSelection]) {
    ui.label(RichText::new(title).font(heading_font(12.5)).color(TEXT_SOFT));
    ui.add_space(4.0);
    if indices.is_empty() {
        ui.label(body_text("None found", 11.0, TEXT_FAINT));
        return;
    }
    for &index in indices {
        let device = devices[index].device.clone();
        let state_color = if device.installed {
            SUCCESS
        } else if device.disabled || device.unplugged {
            WARNING
        } else {
            TEXT_FAINT
        };
        egui::Frame::new()
            .fill(SURFACE)
            .stroke(Stroke::new(1.0, if devices[index].selected { ACCENT_DIM } else { BORDER }))
            .corner_radius(6)
            .inner_margin(Margin::symmetric(10, 8))
            .show(ui, |ui| {
                ui.set_width(ui.available_width());
                ui.horizontal(|ui| {
                    ui.checkbox(&mut devices[index].selected, "");
                    ui.vertical(|ui| {
                        ui.label(RichText::new(&device.name).font(FontId::proportional(12.5)).color(TEXT));
                        ui.label(
                            RichText::new(format!("{} · {}", device.kind_label(), device.state_label()))
                                .font(FontId::proportional(10.5))
                                .color(state_color),
                        );
                    });
                });
            });
        ui.add_space(4.0);
    }
}

fn brand_mark(ui: &mut Ui) {
    let (logo_fill, logo_border, logo_blue) = logo_colors();
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(42.0), Sense::hover());
    let painter = ui.painter();
    let scale = rect.width() / 823.0;
    let point = |x: f32, y: f32| {
        Pos2::new(
            rect.left() + (x - 165.0) * scale,
            rect.top() + (y - 48.0) * scale,
        )
    };
    let corner = CornerRadius::same((rect.width() * 0.19).round().clamp(0.0, 255.0) as u8);
    painter.rect_filled(rect, corner, logo_fill);

    let polygon = |points: &[(f32, f32)]| {
        painter.add(egui::Shape::convex_polygon(
            points.iter().map(|&(x, y)| point(x, y)).collect(),
            logo_blue,
            Stroke::NONE,
        ));
    };

    //
    // Serif capital L: flared top serif, straight stem, flat foot and the
    // raised terminals at both ends of the foot.
    //
    polygon(&[
        (302.0, 389.0),
        (412.0, 389.0),
        (412.0, 397.0),
        (389.0, 416.0),
        (325.0, 416.0),
        (302.0, 398.0),
    ]);
    painter.rect_filled(
        Rect::from_min_max(point(326.0, 400.0), point(388.0, 691.0)),
        CornerRadius::same(0),
        logo_blue,
    );
    painter.rect_filled(
        Rect::from_min_max(point(302.0, 678.0), point(514.0, 691.0)),
        CornerRadius::same(0),
        logo_blue,
    );
    polygon(&[(326.0, 658.0), (326.0, 678.0), (310.0, 678.0)]);
    polygon(&[
        (507.0, 615.0),
        (518.0, 615.0),
        (515.0, 678.0),
        (469.0, 678.0),
    ]);

    //
    // Five capsule waveform bars on a shared centerline; heights match the
    // supplied Lyra EQ mark (middle bar tallest, outer bars shorter).
    //
    let bars = [
        (473.5f32, 153.0f32),
        (557.5, 293.0),
        (641.5, 389.0),
        (726.0, 243.0),
        (810.0, 119.0),
    ];
    let center_y = 422.0;
    let bar_corner = CornerRadius::same(((25.0 * scale).round() as u8).max(1));
    for (center_x, height) in bars {
        let bar = Rect::from_min_max(
            point(center_x - 25.0, center_y - height / 2.0),
            point(center_x + 25.0, center_y + height / 2.0),
        );
        painter.rect_filled(bar, bar_corner, logo_blue);
    }

    painter.rect_stroke(
        rect,
        corner,
        Stroke::new((rect.width() * 0.019).max(1.0), logo_border),
        egui::StrokeKind::Inside,
    );
}

fn configure_style(ctx: &egui::Context) {
    let mut fonts = FontDefinitions::default();
    let mut proportional = fonts
        .families
        .get(&FontFamily::Proportional)
        .cloned()
        .unwrap_or_default();
    if let Ok(bytes) = std::fs::read("C:/Windows/Fonts/segoeui.ttf") {
        fonts.font_data.insert("segoe_ui".to_string(), FontData::from_owned(bytes).into());
        proportional.insert(0, "segoe_ui".to_string());
        fonts.families.insert(FontFamily::Proportional, proportional.clone());
    }
    let mut semibold = Vec::new();
    if let Ok(bytes) = std::fs::read("C:/Windows/Fonts/seguisb.ttf") {
        fonts.font_data.insert("segoe_semibold".to_string(), FontData::from_owned(bytes).into());
        semibold.push("segoe_semibold".to_string());
    }
    semibold.extend(proportional.iter().cloned());
    fonts.families.insert(FontFamily::Name("semibold".into()), semibold);
    if let Ok(bytes) = std::fs::read("C:/Windows/Fonts/consola.ttf") {
        fonts.font_data.insert("consolas".to_string(), FontData::from_owned(bytes).into());
        fonts.families.insert(FontFamily::Monospace, vec!["consolas".to_string()]);
    }
    ctx.set_fonts(fonts);

    let mut style = (*ctx.style()).clone();
    let mut visuals = egui::Visuals::dark();
    visuals.panel_fill = BG;
    visuals.window_fill = SURFACE_RAISED;
    visuals.window_stroke = Stroke::new(1.0, BORDER_STRONG);
    visuals.extreme_bg_color = INPUT_BG;
    visuals.code_bg_color = SURFACE_SOFT;
    visuals.override_text_color = Some(TEXT);
    visuals.hyperlink_color = ACCENT;
    visuals.selection.bg_fill = ACCENT_DIM;
    visuals.selection.stroke = Stroke::new(1.0, ACCENT);
    visuals.widgets.noninteractive.bg_fill = INPUT_BG;
    visuals.widgets.noninteractive.bg_stroke = Stroke::new(1.0, BORDER);
    visuals.widgets.noninteractive.fg_stroke = Stroke::new(1.0, TEXT_SOFT);
    visuals.widgets.inactive.bg_fill = SURFACE_RAISED;
    visuals.widgets.inactive.weak_bg_fill = SURFACE_RAISED;
    visuals.widgets.inactive.bg_stroke = Stroke::new(1.0, BORDER_STRONG);
    visuals.widgets.inactive.fg_stroke = Stroke::new(1.0, TEXT);
    visuals.widgets.hovered.bg_fill = ACCENT_DIM;
    visuals.widgets.hovered.weak_bg_fill = ACCENT_DIM;
    visuals.widgets.hovered.bg_stroke = Stroke::new(1.0, ACCENT);
    visuals.widgets.hovered.fg_stroke = Stroke::new(1.0, Color32::WHITE);
    visuals.widgets.active.bg_fill = ACCENT_DIM;
    visuals.widgets.active.weak_bg_fill = ACCENT_DIM;
    visuals.widgets.active.bg_stroke = Stroke::new(1.0, ACCENT);
    visuals.widgets.active.fg_stroke = Stroke::new(1.0, Color32::WHITE);
    visuals.widgets.open.bg_fill = SURFACE_RAISED;
    visuals.widgets.open.bg_stroke = Stroke::new(1.0, ACCENT);
    style.visuals = visuals;
    style.text_styles.insert(TextStyle::Body, FontId::new(12.5, FontFamily::Proportional));
    style.text_styles.insert(TextStyle::Button, FontId::new(12.5, FontFamily::Proportional));
    style.spacing.item_spacing = Vec2::new(8.0, 6.0);
    style.spacing.button_padding = Vec2::new(12.0, 6.0);
    style.spacing.scroll = egui::style::ScrollStyle::thin();
    ctx.set_theme(egui::ThemePreference::Dark);
    ctx.set_style_of(egui::Theme::Dark, style.clone());
    ctx.set_style_of(egui::Theme::Light, style);
}

fn apply_dark_titlebar() {
    static APPLIED: AtomicBool = AtomicBool::new(false);
    if APPLIED.load(Ordering::Relaxed) {
        return;
    }
    #[link(name = "user32")]
    extern "system" {
        fn FindWindowW(class_name: *const u16, window_name: *const u16) -> isize;
    }
    #[link(name = "dwmapi")]
    extern "system" {
        fn DwmSetWindowAttribute(
            hwnd: isize,
            attribute: u32,
            value: *const core::ffi::c_void,
            value_size: u32,
        ) -> i32;
    }
    let title: Vec<u16> = "Lyra EQ Setup".encode_utf16().chain(std::iter::once(0)).collect();
    let hwnd = unsafe { FindWindowW(std::ptr::null(), title.as_ptr()) };
    if hwnd == 0 {
        return;
    }
    let dark: u32 = 1;
    let caption: u32 = 0x000C_0A0E;
    let border: u32 = 0x0031_2A3C;
    unsafe {
        DwmSetWindowAttribute(hwnd, 20, &dark as *const u32 as *const core::ffi::c_void, 4);
        DwmSetWindowAttribute(hwnd, 35, &caption as *const u32 as *const core::ffi::c_void, 4);
        DwmSetWindowAttribute(hwnd, 34, &border as *const u32 as *const core::ffi::c_void, 4);
    }
    APPLIED.store(true, Ordering::Relaxed);
}

fn run_silent_update(relaunch: bool, install_dir_override: Option<PathBuf>) -> Result<(), String> {
    let install_dir = install_dir_override.unwrap_or_else(default_install_dir);
    let (start_menu_shortcut, start_menu_folder) = match win::existing_start_menu_folder_raw() {
        Some(folder) if folder.trim().is_empty() => (false, String::new()),
        Some(folder) => (true, folder.trim().to_string()),
        None => (true, "Lyra EQ".to_string()),
    };
    let desktop_shortcut = win::public_desktop_dir().join("Lyra EQ.lnk").is_file();
    let devices = win::enumerate_devices()
        .into_iter()
        .map(|device| DeviceSelection {
            selected: device.installed,
            device,
        })
        .collect();
    let plan = InstallPlan {
        install_dir: install_dir.clone(),
        start_menu_folder,
        start_menu_shortcut,
        desktop_shortcut,
        launch_after_install: relaunch,
        devices,
    };
    let (sender, receiver) = mpsc::channel();
    install::execute_install(&plan, &sender);
    let mut result: Option<Result<InstallOutcome, String>> = None;
    while let Ok(event) = receiver.try_recv() {
        if let InstallEvent::Done(outcome) = event {
            result = Some(outcome);
        }
    }
    let _outcome = result
        .unwrap_or_else(|| Err("installer did not report completion".to_string()))?;
    if relaunch {
        if let Err(error) = win::launch_unelevated(&install_dir.join("LyraEQ.exe")) {
            win::show_warning(
                "Lyra EQ Update",
                &format!("Update installed, but Lyra EQ could not be restarted:\n\n{}", error),
            );
        }
    }
    Ok(())
}

fn main() -> eframe::Result<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let exe_name = std::env::current_exe()
        .ok()
        .and_then(|path| path.file_stem().map(|stem| stem.to_string_lossy().to_lowercase()))
        .unwrap_or_default();
    let uninstall_mode = args.iter().any(|arg| arg == "--uninstall") || exe_name.starts_with("uninstall");
    let silent_update = args.iter().any(|arg| arg == "--silent-update");
    let relaunch_after_update = args.iter().any(|arg| arg == "--relaunch");
    let no_elevate = args.iter().any(|arg| arg == "--no-elevate");
    let install_dir_override = args
        .windows(2)
        .find(|pair| pair[0] == "--install-dir")
        .map(|pair| PathBuf::from(&pair[1]));
    let elevated = win::is_elevated();
    if !elevated && !no_elevate {
        let mut pass_args = args.clone();
        if uninstall_mode && !pass_args.iter().any(|arg| arg == "--uninstall") {
            pass_args.push("--uninstall".to_string());
        }
        match win::relaunch_elevated(&pass_args) {
            Ok(()) => return Ok(()),
            Err(error) => {
                win::message_box(
                    "Lyra EQ Setup",
                    &format!("Administrator privileges are required to install or uninstall Lyra EQ.\n\n{}", error),
                    true,
                );
                return Ok(());
            }
        }
    }
    if silent_update {
        match run_silent_update(relaunch_after_update, install_dir_override) {
            Ok(()) => {}
            Err(error) => win::message_box(
                "Lyra EQ Update",
                &format!("Automatic update failed:\n\n{}", error),
                true,
            ),
        }
        return Ok(());
    }
    if uninstall_mode {
        if !win::confirm_yes_no(
            "Uninstall Lyra EQ",
            "Remove Lyra EQ, the Equalizer APO audio engine integration, shortcuts, and registry entries from this PC?\n\nYour EQ configuration files in the install folder's config directory are preserved.",
        ) {
            return Ok(());
        }
        match install::uninstall_now() {
            Ok(()) => win::message_box(
                "Lyra EQ",
                "Lyra EQ and its Equalizer APO device integration were removed.\n\nUser EQ configuration files were preserved.",
                false,
            ),
            Err(error) => win::message_box(
                "Lyra EQ Uninstall",
                &format!("Uninstall completed with errors:\n\n{}", error),
                true,
            ),
        }
        return Ok(());
    }

    let options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_inner_size([900.0, 660.0])
            .with_min_inner_size([820.0, 600.0])
            .with_title("Lyra EQ Setup")
            .with_icon(window_icon()),
        ..Default::default()
    };
    eframe::run_native(
        "Lyra EQ Setup",
        options,
        Box::new(move |creation_context| {
            configure_style(&creation_context.egui_ctx);
            Ok(Box::new(SetupApp::new(elevated, install_dir_override)) as Box<dyn eframe::App>)
        }),
    )
}
