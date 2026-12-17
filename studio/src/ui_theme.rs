//! Shared visual theme for Lyra EQ: dark palettes selectable at runtime and
//! rendered through native egui with system fonts.

use eframe::egui;
use egui::{
    Align, Color32, CornerRadius, FontData, FontDefinitions, FontFamily, FontId, Layout, Margin,
    Pos2, Rect, RichText, Sense, Shadow, Stroke, StrokeKind, TextStyle, Ui, Vec2,
};
use std::ops::RangeInclusive;
use std::sync::atomic::{AtomicU8, Ordering};

#[repr(u8)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum ThemeId {
    Crimson = 0,
    Cyan = 1,
    Ember = 2,
    Emerald = 3,
    Violet = 4,
    Cobalt = 5,
}

impl ThemeId {
    pub const ALL: [ThemeId; 6] = [
        ThemeId::Crimson,
        ThemeId::Cyan,
        ThemeId::Ember,
        ThemeId::Emerald,
        ThemeId::Violet,
        ThemeId::Cobalt,
    ];

    pub fn id(self) -> &'static str {
        match self {
            ThemeId::Crimson => "crimson",
            ThemeId::Cyan => "cyan",
            ThemeId::Ember => "ember",
            ThemeId::Emerald => "emerald",
            ThemeId::Violet => "violet",
            ThemeId::Cobalt => "cobalt",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            ThemeId::Crimson => "Crimson (Red)",
            ThemeId::Cyan => "Cyan",
            ThemeId::Ember => "Ember (Orange)",
            ThemeId::Emerald => "Emerald (Green)",
            ThemeId::Violet => "Violet",
            ThemeId::Cobalt => "Cobalt (Blue)",
        }
    }

    pub fn from_id(id: &str) -> Option<ThemeId> {
        match id.trim().to_ascii_lowercase().as_str() {
            "crimson" | "red" => Some(ThemeId::Crimson),
            "cyan" => Some(ThemeId::Cyan),
            "ember" | "orange" | "amber" => Some(ThemeId::Ember),
            "emerald" | "green" => Some(ThemeId::Emerald),
            "violet" | "purple" => Some(ThemeId::Violet),
            "cobalt" | "blue" => Some(ThemeId::Cobalt),
            _ => None,
        }
    }

    /// Palette preview swatches: background, raised surface, strong accent,
    /// accent, and foreground text.
    pub fn palette_preview(self) -> [Color32; 5] {
        let palette = self.palette();
        [
            palette.bg,
            palette.surface_raised,
            palette.accent_strong,
            palette.accent,
            palette.text,
        ]
    }

    fn from_index(index: u8) -> ThemeId {
        match index {
            1 => ThemeId::Cyan,
            2 => ThemeId::Ember,
            3 => ThemeId::Emerald,
            4 => ThemeId::Violet,
            5 => ThemeId::Cobalt,
            _ => ThemeId::Crimson,
        }
    }

    fn palette(self) -> Palette {
        match self {
            ThemeId::Crimson => Palette {
                bg: Color32::from_rgb(14, 9, 12),
                surface: Color32::from_rgb(24, 16, 20),
                surface_raised: Color32::from_rgb(32, 22, 27),
                surface_soft: Color32::from_rgb(19, 13, 16),
                input_bg: Color32::from_rgb(16, 10, 13),
                border: Color32::from_rgb(60, 42, 49),
                border_strong: Color32::from_rgb(88, 60, 69),
                text: Color32::from_rgb(247, 236, 238),
                text_header: Color32::from_rgb(244, 228, 231),
                text_soft: Color32::from_rgb(198, 165, 172),
                text_faint: Color32::from_rgb(142, 108, 116),
                text_muted: Color32::from_rgb(156, 127, 134),
                accent: Color32::from_rgb(248, 113, 113),
                accent_strong: Color32::from_rgb(239, 68, 68),
                accent_dim: Color32::from_rgb(92, 28, 36),
                selected: Color32::from_rgb(251, 191, 36),
                danger: Color32::from_rgb(251, 113, 133),
                danger_soft: Color32::from_rgb(60, 24, 34),
                success: Color32::from_rgb(74, 222, 128),
                warning: Color32::from_rgb(251, 191, 36),
                warning_soft: Color32::from_rgb(42, 29, 11),
                graph_bg: Color32::from_rgb(11, 7, 9),
            },
            ThemeId::Cyan => Palette {
                bg: Color32::from_rgb(9, 13, 18),
                surface: Color32::from_rgb(16, 22, 30),
                surface_raised: Color32::from_rgb(21, 29, 39),
                surface_soft: Color32::from_rgb(12, 18, 25),
                input_bg: Color32::from_rgb(11, 17, 24),
                border: Color32::from_rgb(38, 49, 62),
                border_strong: Color32::from_rgb(54, 68, 85),
                text: Color32::from_rgb(230, 237, 245),
                text_header: Color32::from_rgb(220, 230, 240),
                text_soft: Color32::from_rgb(150, 164, 181),
                text_faint: Color32::from_rgb(100, 116, 135),
                text_muted: Color32::from_rgb(113, 131, 151),
                accent: Color32::from_rgb(103, 232, 249),
                accent_strong: Color32::from_rgb(34, 211, 238),
                accent_dim: Color32::from_rgb(22, 78, 99),
                selected: Color32::from_rgb(251, 191, 36),
                danger: Color32::from_rgb(251, 113, 133),
                danger_soft: Color32::from_rgb(60, 24, 34),
                success: Color32::from_rgb(74, 222, 128),
                warning: Color32::from_rgb(251, 191, 36),
                warning_soft: Color32::from_rgb(42, 29, 11),
                graph_bg: Color32::from_rgb(8, 13, 18),
            },
            ThemeId::Ember => Palette {
                bg: Color32::from_rgb(16, 11, 7),
                surface: Color32::from_rgb(27, 18, 11),
                surface_raised: Color32::from_rgb(37, 25, 16),
                surface_soft: Color32::from_rgb(21, 14, 9),
                input_bg: Color32::from_rgb(17, 11, 7),
                border: Color32::from_rgb(67, 47, 28),
                border_strong: Color32::from_rgb(98, 70, 42),
                text: Color32::from_rgb(249, 239, 229),
                text_header: Color32::from_rgb(246, 232, 217),
                text_soft: Color32::from_rgb(204, 172, 139),
                text_faint: Color32::from_rgb(148, 117, 86),
                text_muted: Color32::from_rgb(162, 134, 105),
                accent: Color32::from_rgb(251, 146, 60),
                accent_strong: Color32::from_rgb(245, 124, 32),
                accent_dim: Color32::from_rgb(96, 47, 16),
                selected: Color32::from_rgb(250, 204, 21),
                danger: Color32::from_rgb(251, 113, 133),
                danger_soft: Color32::from_rgb(60, 24, 34),
                success: Color32::from_rgb(74, 222, 128),
                warning: Color32::from_rgb(250, 204, 21),
                warning_soft: Color32::from_rgb(42, 29, 11),
                graph_bg: Color32::from_rgb(12, 8, 5),
            },
            ThemeId::Emerald => Palette {
                bg: Color32::from_rgb(8, 14, 12),
                surface: Color32::from_rgb(15, 25, 21),
                surface_raised: Color32::from_rgb(21, 34, 29),
                surface_soft: Color32::from_rgb(12, 20, 17),
                input_bg: Color32::from_rgb(10, 17, 14),
                border: Color32::from_rgb(38, 62, 52),
                border_strong: Color32::from_rgb(54, 88, 74),
                text: Color32::from_rgb(232, 245, 239),
                text_header: Color32::from_rgb(220, 240, 231),
                text_soft: Color32::from_rgb(160, 191, 176),
                text_faint: Color32::from_rgb(106, 137, 125),
                text_muted: Color32::from_rgb(119, 149, 137),
                accent: Color32::from_rgb(52, 211, 153),
                accent_strong: Color32::from_rgb(34, 197, 134),
                accent_dim: Color32::from_rgb(18, 80, 60),
                selected: Color32::from_rgb(251, 191, 36),
                danger: Color32::from_rgb(251, 113, 133),
                danger_soft: Color32::from_rgb(60, 24, 34),
                success: Color32::from_rgb(74, 222, 128),
                warning: Color32::from_rgb(251, 191, 36),
                warning_soft: Color32::from_rgb(42, 29, 11),
                graph_bg: Color32::from_rgb(7, 12, 10),
            },
            ThemeId::Violet => Palette {
                bg: Color32::from_rgb(12, 8, 17),
                surface: Color32::from_rgb(21, 15, 29),
                surface_raised: Color32::from_rgb(29, 21, 40),
                surface_soft: Color32::from_rgb(17, 12, 24),
                input_bg: Color32::from_rgb(14, 10, 20),
                border: Color32::from_rgb(53, 40, 71),
                border_strong: Color32::from_rgb(76, 58, 100),
                text: Color32::from_rgb(241, 235, 250),
                text_header: Color32::from_rgb(234, 224, 245),
                text_soft: Color32::from_rgb(184, 166, 207),
                text_faint: Color32::from_rgb(128, 108, 153),
                text_muted: Color32::from_rgb(140, 122, 165),
                accent: Color32::from_rgb(167, 139, 250),
                accent_strong: Color32::from_rgb(139, 92, 246),
                accent_dim: Color32::from_rgb(56, 36, 105),
                selected: Color32::from_rgb(251, 191, 36),
                danger: Color32::from_rgb(251, 113, 133),
                danger_soft: Color32::from_rgb(60, 24, 34),
                success: Color32::from_rgb(74, 222, 128),
                warning: Color32::from_rgb(251, 191, 36),
                warning_soft: Color32::from_rgb(42, 29, 11),
                graph_bg: Color32::from_rgb(9, 6, 13),
            },
            ThemeId::Cobalt => Palette {
                bg: Color32::from_rgb(8, 12, 18),
                surface: Color32::from_rgb(15, 21, 29),
                surface_raised: Color32::from_rgb(21, 29, 39),
                surface_soft: Color32::from_rgb(12, 17, 24),
                input_bg: Color32::from_rgb(10, 15, 21),
                border: Color32::from_rgb(38, 51, 68),
                border_strong: Color32::from_rgb(54, 73, 96),
                text: Color32::from_rgb(230, 238, 246),
                text_header: Color32::from_rgb(220, 232, 243),
                text_soft: Color32::from_rgb(154, 171, 191),
                text_faint: Color32::from_rgb(100, 118, 139),
                text_muted: Color32::from_rgb(113, 132, 154),
                accent: Color32::from_rgb(96, 165, 250),
                accent_strong: Color32::from_rgb(59, 130, 246),
                accent_dim: Color32::from_rgb(30, 58, 95),
                selected: Color32::from_rgb(251, 191, 36),
                danger: Color32::from_rgb(251, 113, 133),
                danger_soft: Color32::from_rgb(60, 24, 34),
                success: Color32::from_rgb(74, 222, 128),
                warning: Color32::from_rgb(251, 191, 36),
                warning_soft: Color32::from_rgb(42, 29, 11),
                graph_bg: Color32::from_rgb(7, 10, 15),
            },
        }
    }
}

#[derive(Clone, Copy)]
struct Palette {
    bg: Color32,
    surface: Color32,
    surface_raised: Color32,
    surface_soft: Color32,
    input_bg: Color32,
    border: Color32,
    border_strong: Color32,
    text: Color32,
    text_header: Color32,
    text_soft: Color32,
    text_faint: Color32,
    text_muted: Color32,
    accent: Color32,
    accent_strong: Color32,
    accent_dim: Color32,
    selected: Color32,
    danger: Color32,
    danger_soft: Color32,
    success: Color32,
    warning: Color32,
    warning_soft: Color32,
    graph_bg: Color32,
}

static CURRENT_THEME: AtomicU8 = AtomicU8::new(ThemeId::Crimson as u8);

pub fn current_theme() -> ThemeId {
    ThemeId::from_index(CURRENT_THEME.load(Ordering::Relaxed))
}

pub fn set_theme(theme: ThemeId) {
    CURRENT_THEME.store(theme as u8, Ordering::Relaxed);
}

fn palette() -> Palette {
    current_theme().palette()
}

pub fn bg() -> Color32 { palette().bg }
pub fn surface() -> Color32 { palette().surface }
pub fn surface_raised() -> Color32 { palette().surface_raised }
pub fn surface_soft() -> Color32 { palette().surface_soft }
pub fn input_bg() -> Color32 { palette().input_bg }
pub fn border() -> Color32 { palette().border }
pub fn border_strong() -> Color32 { palette().border_strong }
pub fn text() -> Color32 { palette().text }
pub fn text_header() -> Color32 { palette().text_header }
pub fn text_soft() -> Color32 { palette().text_soft }
pub fn text_faint() -> Color32 { palette().text_faint }
pub fn text_muted() -> Color32 { palette().text_muted }
pub fn accent() -> Color32 { palette().accent }
pub fn accent_strong() -> Color32 { palette().accent_strong }
pub fn accent_dim() -> Color32 { palette().accent_dim }
pub fn selected() -> Color32 { palette().selected }
pub fn danger() -> Color32 { palette().danger }
pub fn danger_soft() -> Color32 { palette().danger_soft }
pub fn success() -> Color32 { palette().success }
pub fn warning() -> Color32 { palette().warning }
pub fn warning_soft() -> Color32 { palette().warning_soft }
pub fn graph_bg() -> Color32 { palette().graph_bg }

pub fn blend(a: Color32, b: Color32, t: f32) -> Color32 {
    let t = t.clamp(0.0, 1.0);
    let mix = |x: u8, y: u8| -> u8 {
        ((x as f32) * (1.0 - t) + (y as f32) * t).round().clamp(0.0, 255.0) as u8
    };
    Color32::from_rgb(
        mix(a.r(), b.r()),
        mix(a.g(), b.g()),
        mix(a.b(), b.b()),
    )
}

pub fn with_alpha(color: Color32, alpha: u8) -> Color32 {
    Color32::from_rgba_unmultiplied(color.r(), color.g(), color.b(), alpha)
}

pub fn accent_alpha(alpha: u8) -> Color32 {
    with_alpha(accent(), alpha)
}

pub fn accent_strong_alpha(alpha: u8) -> Color32 {
    with_alpha(accent_strong(), alpha)
}

fn faint_bg() -> Color32 { blend(bg(), surface_raised(), 0.5) }
fn inactive_fg() -> Color32 { blend(text(), text_soft(), 0.15) }
fn hover_bg() -> Color32 { blend(input_bg(), accent(), 0.13) }
fn hover_stroke() -> Color32 { blend(border_strong(), accent(), 0.28) }
fn active_bg() -> Color32 { blend(surface(), accent(), 0.24) }
fn active_weak_bg() -> Color32 { blend(surface_raised(), accent(), 0.26) }
fn active_stroke() -> Color32 { blend(border_strong(), accent(), 0.68) }
fn active_fg() -> Color32 { blend(text(), accent(), 0.16) }
fn open_weak_bg() -> Color32 { blend(surface(), accent(), 0.12) }
fn button_normal_fill() -> Color32 { blend(surface_raised(), accent(), 0.08) }
fn button_normal_hover() -> Color32 { blend(surface_raised(), accent(), 0.16) }
fn button_normal_active() -> Color32 { blend(surface_raised(), accent(), 0.24) }
fn button_normal_fg() -> Color32 { blend(text(), text_soft(), 0.20) }
fn button_primary_fill() -> Color32 { blend(surface(), accent(), 0.26) }
fn button_primary_hover() -> Color32 { blend(surface(), accent(), 0.36) }
fn button_primary_active() -> Color32 { blend(surface(), accent(), 0.46) }
fn button_primary_stroke() -> Color32 { blend(border_strong(), accent(), 0.50) }
fn button_primary_hover_stroke() -> Color32 { blend(border_strong(), accent(), 0.80) }
fn button_primary_fg() -> Color32 { blend(text(), accent(), 0.15) }
fn button_danger_fill() -> Color32 { blend(surface_raised(), danger(), 0.10) }
fn button_danger_hover() -> Color32 { blend(surface_raised(), danger(), 0.20) }
fn button_danger_active() -> Color32 { blend(surface_raised(), danger(), 0.30) }
fn button_danger_stroke() -> Color32 { blend(border_strong(), danger(), 0.25) }
fn button_danger_hover_stroke() -> Color32 { blend(border_strong(), danger(), 0.50) }
fn button_danger_fg() -> Color32 { blend(text(), danger(), 0.20) }
fn info_fill() -> Color32 { blend(surface(), accent(), 0.10) }
fn info_stroke() -> Color32 { blend(border(), accent(), 0.48) }
pub fn info_text() -> Color32 { blend(text(), accent(), 0.18) }
fn error_fill() -> Color32 { blend(bg(), danger_soft(), 0.55) }
fn error_stroke() -> Color32 { blend(border(), danger(), 0.40) }
pub fn error_text() -> Color32 { blend(text(), danger(), 0.25) }

pub fn room_floor() -> Color32 { blend(bg(), accent_dim(), 0.10) }
pub fn room_grid() -> Color32 { blend(surface(), accent(), 0.12) }
pub fn room_edge() -> Color32 { blend(border_strong(), accent(), 0.22) }
pub fn room_speaker_fill() -> Color32 { blend(surface(), accent_dim(), 0.18) }
pub fn room_listener_ear() -> Color32 { blend(text_soft(), text(), 0.50) }
pub fn room_overlay_bg() -> Color32 { with_alpha(bg(), 225) }
pub fn room_panel_bg() -> Color32 { with_alpha(bg(), 226) }
pub fn room_face_colors() -> [Color32; 6] {
    let bg = bg();
    let surface = surface();
    let raised = surface_raised();
    let accent = accent();
    let strong = accent_strong();
    let dim = accent_dim();
    [
        with_alpha(blend(bg, dim, 0.25), 235),
        with_alpha(blend(surface, accent, 0.12), 36),
        with_alpha(blend(surface, strong, 0.20), 30),
        with_alpha(blend(raised, dim, 0.18), 55),
        with_alpha(blend(raised, dim, 0.18), 55),
        with_alpha(blend(raised, dim, 0.18), 55),
    ]
}

pub fn table_header_bg() -> Color32 { surface_raised() }
pub fn table_row_selected() -> Color32 { blend(surface_raised(), accent(), 0.16) }
pub fn table_row_even() -> Color32 { blend(surface_soft(), bg(), 0.35) }
pub fn table_row_odd() -> Color32 { blend(surface_soft(), surface(), 0.35) }
pub fn graph_border() -> Color32 { blend(border(), accent(), 0.12) }
pub fn graph_grid_major() -> Color32 { blend(border(), accent(), 0.16) }
pub fn graph_grid_minor() -> Color32 { blend(surface_raised(), border(), 0.30) }
pub fn graph_grid_zero() -> Color32 { blend(border_strong(), accent(), 0.20) }
pub fn band_enabled_stroke() -> Color32 { blend(text(), accent(), 0.35) }
pub fn band_handle_bg() -> Color32 { blend(surface_soft(), accent_dim(), 0.18) }

pub fn semibold_family() -> FontFamily {
    FontFamily::Name("semibold".into())
}

pub fn heading_font(size: f32) -> FontId {
    FontId::new(size, semibold_family())
}

pub fn heading_text(text: impl Into<String>, size: f32, color: Color32) -> RichText {
    RichText::new(text.into()).font(heading_font(size)).color(color)
}

pub fn body_text(text: impl Into<String>, size: f32, color: Color32) -> RichText {
    RichText::new(text.into()).font(FontId::proportional(size)).color(color)
}

/// Dimmed placeholder color used for empty text-input suggestions.
pub fn placeholder_text(text: impl Into<String>) -> RichText {
    RichText::new(text.into()).color(with_alpha(text_faint(), 175))
}

pub fn configure_style(ctx: &egui::Context) {
    // System Segoe UI fonts give the native app the same Windows typography as
    // the legacy web UI instead of egui's bundled thin font.
    let mut fonts = FontDefinitions::default();
    let mut proportional_fallbacks = fonts
        .families
        .get(&FontFamily::Proportional)
        .cloned()
        .unwrap_or_default();
    if let Ok(bytes) = std::fs::read("C:/Windows/Fonts/segoeui.ttf") {
        fonts.font_data.insert("segoe_ui".to_string(), FontData::from_owned(bytes).into());
        proportional_fallbacks.insert(0, "segoe_ui".to_string());
        fonts.families.insert(FontFamily::Proportional, proportional_fallbacks.clone());
    }
    let mut semibold_fallbacks: Vec<String> = Vec::new();
    if let Ok(bytes) = std::fs::read("C:/Windows/Fonts/seguisb.ttf") {
        fonts.font_data.insert("segoe_semibold".to_string(), FontData::from_owned(bytes).into());
        semibold_fallbacks.push("segoe_semibold".to_string());
    }
    semibold_fallbacks.extend(proportional_fallbacks.iter().cloned());
    fonts.families.insert(FontFamily::Name("semibold".into()), semibold_fallbacks);
    if let Ok(bytes) = std::fs::read("C:/Windows/Fonts/consola.ttf") {
        fonts.font_data.insert("consolas".to_string(), FontData::from_owned(bytes).into());
        let mut mono = vec!["consolas".to_string()];
        if let Some(existing) = fonts.families.get(&FontFamily::Monospace) {
            mono.extend(existing.iter().cloned());
        }
        fonts.families.insert(FontFamily::Monospace, mono);
    }
    ctx.set_fonts(fonts);
    apply_style(ctx);
}

pub fn apply_style(ctx: &egui::Context) {
    let mut style = (*ctx.style()).clone();
    let mut visuals = egui::Visuals::dark();
    visuals.panel_fill = bg();
    visuals.window_fill = surface_raised();
    visuals.window_stroke = Stroke::new(1.0, border_strong());
    visuals.window_corner_radius = CornerRadius::same(12);
    visuals.menu_corner_radius = CornerRadius::same(8);
    visuals.window_shadow = Shadow {
        offset: [0, 16],
        blur: 48,
        spread: 0,
        color: Color32::from_black_alpha(130),
    };
    visuals.popup_shadow = Shadow {
        offset: [0, 8],
        blur: 24,
        spread: 0,
        color: Color32::from_black_alpha(100),
    };
    visuals.extreme_bg_color = input_bg();
    visuals.faint_bg_color = faint_bg();
    visuals.code_bg_color = graph_bg();
    visuals.hyperlink_color = accent();
    visuals.warn_fg_color = warning();
    visuals.error_fg_color = danger();
    visuals.override_text_color = Some(text());
    visuals.selection.bg_fill = accent_dim();
    visuals.selection.stroke = Stroke::new(1.0, accent());
    visuals.widgets.noninteractive.bg_fill = input_bg();
    visuals.widgets.noninteractive.weak_bg_fill = surface_soft();
    visuals.widgets.noninteractive.bg_stroke = Stroke::new(1.0, border());
    visuals.widgets.noninteractive.fg_stroke = Stroke::new(1.0, text_soft());
    visuals.widgets.noninteractive.corner_radius = CornerRadius::same(6);
    visuals.widgets.inactive.bg_fill = input_bg();
    visuals.widgets.inactive.weak_bg_fill = input_bg();
    visuals.widgets.inactive.bg_stroke = Stroke::new(1.0, border_strong());
    visuals.widgets.inactive.fg_stroke = Stroke::new(1.0, inactive_fg());
    visuals.widgets.inactive.corner_radius = CornerRadius::same(5);
    visuals.widgets.hovered.bg_fill = hover_bg();
    visuals.widgets.hovered.weak_bg_fill = hover_bg();
    visuals.widgets.hovered.bg_stroke = Stroke::new(1.0, hover_stroke());
    visuals.widgets.hovered.fg_stroke = Stroke::new(1.0, Color32::WHITE);
    visuals.widgets.hovered.corner_radius = CornerRadius::same(5);
    visuals.widgets.active.bg_fill = active_bg();
    visuals.widgets.active.weak_bg_fill = active_weak_bg();
    visuals.widgets.active.bg_stroke = Stroke::new(1.0, active_stroke());
    visuals.widgets.active.fg_stroke = Stroke::new(1.0, active_fg());
    visuals.widgets.active.corner_radius = CornerRadius::same(5);
    visuals.widgets.open.weak_bg_fill = open_weak_bg();
    visuals.widgets.open.bg_fill = input_bg();
    visuals.widgets.open.bg_stroke = Stroke::new(1.0, accent_dim());
    visuals.widgets.open.fg_stroke = Stroke::new(1.0, accent());
    visuals.widgets.open.corner_radius = CornerRadius::same(5);
    style.visuals = visuals;

    style.text_styles.insert(TextStyle::Body, FontId::new(13.0, FontFamily::Proportional));
    style.text_styles.insert(TextStyle::Button, FontId::new(12.0, FontFamily::Proportional));
    style.text_styles.insert(TextStyle::Small, FontId::new(11.0, FontFamily::Proportional));
    style.text_styles.insert(TextStyle::Heading, FontId::new(16.0, semibold_family()));
    style.text_styles.insert(TextStyle::Monospace, FontId::new(12.0, FontFamily::Monospace));

    style.spacing.item_spacing = Vec2::new(8.0, 6.0);
    style.spacing.button_padding = Vec2::new(12.0, 6.0);
    style.spacing.interact_size = Vec2::new(120.0, 28.0);
    style.spacing.slider_width = 150.0;
    style.spacing.combo_width = 160.0;
    style.spacing.indent = 14.0;
    style.spacing.window_margin = Margin::same(12);
    style.spacing.menu_margin = Margin::same(6);
    style.spacing.scroll = egui::style::ScrollStyle::thin();
    style.visuals.slider_trailing_fill = true;
    style.visuals.striped = true;
    // egui switches between independent dark/light styles based on the OS
    // theme. Lock to dark and install our style in both slots so ComboBox,
    // DragValue and TextEdit never fall back to the light (white) widgets.
    ctx.set_theme(egui::ThemePreference::Dark);
    ctx.set_style_of(egui::Theme::Dark, style.clone());
    ctx.set_style_of(egui::Theme::Light, style);
}

pub fn card_frame() -> egui::Frame {
    egui::Frame::new()
        .fill(surface())
        .stroke(Stroke::new(1.0, border()))
        .corner_radius(10)
        .inner_margin(Margin::same(16))
        .shadow(Shadow {
            offset: [0, 8],
            blur: 28,
            spread: 0,
            color: Color32::from_black_alpha(28),
        })
}

fn vertical_child<R>(ui: &mut Ui, width: f32, add_contents: impl FnOnce(&mut Ui) -> R) -> R {
    ui.allocate_ui_with_layout(
        Vec2::new(width.max(1.0), 0.0),
        Layout::top_down(Align::Min),
        |ui| {
            ui.set_width(width.max(1.0));
            add_contents(ui)
        },
    )
    .inner
}

pub fn card<R>(ui: &mut Ui, add_contents: impl FnOnce(&mut Ui) -> R) -> egui::InnerResponse<R> {
    card_frame().show(ui, |ui| {
        let width = ui.available_width();
        vertical_child(ui, width, add_contents)
    })
}

/// Card that stretches to consume the remaining vertical space of its parent
/// so the frame bottom snaps to the bottom of the window.
pub fn fill_card<R>(ui: &mut Ui, add_contents: impl FnOnce(&mut Ui) -> R) -> egui::InnerResponse<R> {
    let remaining = ui.available_height().max(160.0);
    let content_height = (remaining - 32.0).max(96.0);
    card_frame().show(ui, |ui| {
        let width = ui.available_width();
        ui.allocate_ui_with_layout(
            Vec2::new(width, content_height),
            Layout::top_down(Align::Min),
            |ui| {
                ui.set_width(width);
                add_contents(ui)
            },
        )
        .inner
    })
}

pub fn panel_card<R>(ui: &mut Ui, add_contents: impl FnOnce(&mut Ui) -> R) -> egui::InnerResponse<R> {
    egui::Frame::new()
        .fill(surface_raised())
        .stroke(Stroke::new(1.0, border()))
        .corner_radius(10)
        .inner_margin(Margin::same(16))
        .show(ui, |ui| {
            let width = ui.available_width();
            vertical_child(ui, width, add_contents)
        })
}

pub fn soft_card<R>(ui: &mut Ui, add_contents: impl FnOnce(&mut Ui) -> R) -> egui::InnerResponse<R> {
    egui::Frame::new()
        .fill(surface_soft())
        .stroke(Stroke::new(1.0, border()))
        .corner_radius(8)
        .inner_margin(Margin::same(10))
        .show(ui, |ui| {
            let width = ui.available_width();
            vertical_child(ui, width, add_contents)
        })
}

pub fn field_label(ui: &mut Ui, text: &str) {
    ui.label(body_text(text, 11.0, text_soft()));
}

pub fn section_header(ui: &mut Ui, title: &str, subtitle: &str) {
    ui.label(heading_text(title, 14.0, text_header()));
    if !subtitle.is_empty() {
        ui.label(body_text(subtitle, 11.0, text_faint()));
    }
}

pub fn styled_drag_value(
    ui: &mut Ui,
    value: &mut f64,
    range: RangeInclusive<f64>,
    speed: f64,
    max_decimals: usize,
    width: f32,
) -> egui::Response {
    let frame = egui::Frame::new()
        .fill(input_bg())
        .stroke(Stroke::new(1.0, border_strong()))
        .corner_radius(5)
        .inner_margin(Margin::symmetric(8, 4));
    let inner_width = (width - 16.0).max(36.0);
    frame
        .show(ui, |ui| {
            ui.set_width(inner_width);
            let saved_inactive = ui.visuals().widgets.inactive.clone();
            let saved_hovered = ui.visuals().widgets.hovered.clone();
            let saved_active = ui.visuals().widgets.active.clone();
            {
                let visuals = ui.visuals_mut();
                visuals.widgets.inactive.weak_bg_fill = Color32::TRANSPARENT;
                visuals.widgets.inactive.bg_stroke = Stroke::NONE;
                visuals.widgets.inactive.fg_stroke = Stroke::new(1.0, text());
                visuals.widgets.hovered.weak_bg_fill = hover_bg();
                visuals.widgets.hovered.bg_stroke = Stroke::NONE;
                visuals.widgets.active.weak_bg_fill = open_weak_bg();
                visuals.widgets.active.bg_stroke = Stroke::NONE;
            }
            let response = ui.add(
                egui::DragValue::new(value)
                    .range(range)
                    .speed(speed)
                    .max_decimals(max_decimals),
            );
            {
                let visuals = ui.visuals_mut();
                visuals.widgets.inactive = saved_inactive;
                visuals.widgets.hovered = saved_hovered;
                visuals.widgets.active = saved_active;
            }
            response
        })
        .inner
}

#[derive(Clone, Copy)]
pub enum ButtonKind {
    Normal,
    Primary,
    Danger,
}

pub fn styled_button(ui: &mut Ui, text: &str, kind: ButtonKind, full_width: bool) -> egui::Response {
    let (inactive_fill, hover_fill, active_fill, inactive_stroke, hover_stroke, inactive_fg, hover_fg) = match kind {
        ButtonKind::Normal => (
            button_normal_fill(),
            button_normal_hover(),
            button_normal_active(),
            border_strong(),
            hover_stroke(),
            button_normal_fg(),
            Color32::WHITE,
        ),
        ButtonKind::Primary => (
            button_primary_fill(),
            button_primary_hover(),
            button_primary_active(),
            button_primary_stroke(),
            button_primary_hover_stroke(),
            button_primary_fg(),
            Color32::WHITE,
        ),
        ButtonKind::Danger => (
            button_danger_fill(),
            button_danger_hover(),
            button_danger_active(),
            button_danger_stroke(),
            button_danger_hover_stroke(),
            button_danger_fg(),
            Color32::WHITE,
        ),
    };
    let (saved_inactive, saved_hovered, saved_active) = {
        let visuals = ui.visuals();
        (
            visuals.widgets.inactive.clone(),
            visuals.widgets.hovered.clone(),
            visuals.widgets.active.clone(),
        )
    };
    {
        let visuals = ui.visuals_mut();
        visuals.widgets.inactive.weak_bg_fill = inactive_fill;
        visuals.widgets.inactive.bg_stroke = Stroke::new(1.0, inactive_stroke);
        visuals.widgets.inactive.fg_stroke = Stroke::new(1.0, inactive_fg);
        visuals.widgets.hovered.weak_bg_fill = hover_fill;
        visuals.widgets.hovered.bg_stroke = Stroke::new(1.0, hover_stroke);
        visuals.widgets.hovered.fg_stroke = Stroke::new(1.0, hover_fg);
        visuals.widgets.active.weak_bg_fill = active_fill;
        visuals.widgets.active.bg_stroke = Stroke::new(1.0, hover_stroke);
        visuals.widgets.active.fg_stroke = Stroke::new(1.0, hover_fg);
    }
    let button = egui::Button::new(text).min_size(Vec2::new(0.0, 34.0)).corner_radius(6);
    let response = if full_width {
        ui.add_sized([ui.available_width(), 34.0], button)
    } else {
        ui.add(button)
    };
    {
        let visuals = ui.visuals_mut();
        visuals.widgets.inactive = saved_inactive;
        visuals.widgets.hovered = saved_hovered;
        visuals.widgets.active = saved_active;
    }
    response
}

pub fn theme_swatches(ui: &mut Ui, theme: ThemeId, swatch: f32) -> egui::Response {
    let colors = theme.palette_preview();
    let gap = 2.0f32;
    let total = colors.len() as f32 * swatch + (colors.len() - 1) as f32 * gap;
    let (rect, response) = ui.allocate_exact_size(Vec2::new(total, swatch), Sense::hover());
    let painter = ui.painter();
    for (index, color) in colors.iter().enumerate() {
        let chip = Rect::from_min_size(
            Pos2::new(rect.left() + index as f32 * (swatch + gap), rect.top()),
            Vec2::splat(swatch),
        );
        painter.rect_filled(chip, CornerRadius::same(2), *color);
        painter.rect_stroke(
            chip,
            CornerRadius::same(2),
            Stroke::new(1.0, border()),
            StrokeKind::Inside,
        );
    }
    response.on_hover_text("Palette preview: background, surface, strong accent, accent, text")
}

pub fn theme_option_row(ui: &mut Ui, theme: ThemeId, selected: bool) -> egui::Response {
    let row_width = 190.0f32;
    let (rect, response) = ui.allocate_exact_size(Vec2::new(row_width, 28.0), Sense::click());
    let hovered = response.hovered();
    let painter = ui.painter();
    if selected || hovered {
        painter.rect_filled(
            rect,
            CornerRadius::same(5),
            if selected { accent_dim() } else { hover_bg() },
        );
    }
    if selected {
        painter.rect_stroke(
            rect,
            CornerRadius::same(5),
            Stroke::new(1.0, accent()),
            StrokeKind::Inside,
        );
    }
    let colors = theme.palette_preview();
    let swatch = 12.0f32;
    let gap = 3.0f32;
    let start_x = rect.left() + 8.0;
    let swatch_y = rect.center().y - swatch * 0.5;
    for (index, color) in colors.iter().enumerate() {
        let chip = Rect::from_min_size(
            Pos2::new(start_x + index as f32 * (swatch + gap), swatch_y),
            Vec2::splat(swatch),
        );
        painter.rect_filled(chip, CornerRadius::same(2), *color);
        painter.rect_stroke(
            chip,
            CornerRadius::same(2),
            Stroke::new(1.0, border()),
            StrokeKind::Inside,
        );
    }
    let text_x = start_x + colors.len() as f32 * (swatch + gap) + 6.0;
    painter.text(
        Pos2::new(text_x, rect.center().y),
        egui::Align2::LEFT_CENTER,
        theme.label(),
        FontId::proportional(12.0),
        if selected || hovered { text() } else { text_soft() },
    );
    response.on_hover_text("Preview palette: background, surface, strong accent, accent, text")
}

pub fn nav_tab(ui: &mut Ui, selected: bool, text: &str) -> egui::Response {
    let (fill, stroke, color) = if selected {
        (accent_dim(), accent(), accent())
    } else {
        (surface_soft(), border(), text_soft())
    };
    ui.add(
        egui::Button::new(RichText::new(text).size(13.0).color(color))
            .fill(fill)
            .stroke(Stroke::new(1.0, stroke))
            .corner_radius(8)
            .min_size(Vec2::new(110.0, 34.0)),
    )
}

fn brand_colors_for(p: &Palette) -> (Color32, Color32, Color32) {
    (
        blend(p.surface, p.accent, 0.10),
        blend(p.border_strong, p.accent, 0.55),
        p.accent_strong,
    )
}

fn brand_colors() -> (Color32, Color32, Color32) {
    brand_colors_for(&palette())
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
        &[
            (507.0, 615.0),
            (518.0, 615.0),
            (515.0, 678.0),
            (469.0, 678.0),
        ],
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
    let total_samples = (SUPERSAMPLE * SUPERSAMPLE) as u32;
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

pub fn logo_icon_data() -> egui::IconData {
    render_logo_icon(brand_colors())
}

pub fn sync_window_icon(ctx: &egui::Context) {
    static LAST_THEME: AtomicU8 = AtomicU8::new(255);
    static PENDING_FRAMES: AtomicU8 = AtomicU8::new(0);
    let theme = current_theme() as u8;
    if LAST_THEME.load(Ordering::Relaxed) != theme {
        LAST_THEME.store(theme, Ordering::Relaxed);
        PENDING_FRAMES.store(2, Ordering::Relaxed);
    }
    if PENDING_FRAMES.load(Ordering::Relaxed) == 0 {
        return;
    }
    PENDING_FRAMES.fetch_sub(1, Ordering::Relaxed);
    ctx.send_viewport_cmd(egui::ViewportCommand::Icon(Some(std::sync::Arc::new(
        logo_icon_data(),
    ))));
    ctx.request_repaint();
}

pub fn brand_mark(ui: &mut Ui) {
    let (logo_fill, logo_border, logo_blue) = brand_colors();
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(43.0), Sense::hover());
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
        StrokeKind::Inside,
    );
}

pub fn status_badge(ui: &mut Ui, label: &str, value: &str, value_color: Color32) -> egui::Response {
    let (rect, response) = ui.allocate_exact_size(Vec2::new(116.0, 48.0), Sense::click());
    let hovered = response.hovered();
    let painter = ui.painter();
    let fill = if hovered {
        blend(surface_soft(), accent(), 0.08)
    } else {
        surface_soft()
    };
    let stroke = if hovered { border_strong() } else { border() };
    painter.rect_filled(rect, CornerRadius::same(8), fill);
    painter.rect_stroke(rect, CornerRadius::same(8), Stroke::new(1.0, stroke), StrokeKind::Inside);
    painter.text(
        Pos2::new(rect.left() + 12.0, rect.top() + 8.0),
        egui::Align2::LEFT_TOP,
        label.to_uppercase(),
        FontId::proportional(9.5),
        text_faint(),
    );
    painter.text(
        Pos2::new(rect.left() + 12.0, rect.bottom() - 8.0),
        egui::Align2::LEFT_BOTTOM,
        value,
        heading_font(13.0),
        value_color,
    );
    response
}

pub fn status_dot(ui: &mut Ui, color: Color32) {
    let (rect, _) = ui.allocate_exact_size(Vec2::splat(8.0), Sense::hover());
    ui.painter().circle_filled(rect.center(), 3.5, color);
}

pub fn table_cell(ui: &mut Ui, width: f32, add: impl FnOnce(&mut Ui)) {
    ui.allocate_ui_with_layout(
        Vec2::new(width, 26.0),
        Layout::left_to_right(Align::Center),
        |ui| {
            ui.set_width(width);
            add(ui);
        },
    );
}

pub fn readout_card(ui: &mut Ui, label: &str, value: &str) {
    let (rect, _) = ui.allocate_exact_size(Vec2::new(144.0, 46.0), Sense::hover());
    let painter = ui.painter();
    painter.rect_filled(rect, CornerRadius::same(8), surface_soft());
    painter.rect_stroke(rect, CornerRadius::same(8), Stroke::new(1.0, border()), StrokeKind::Inside);
    let clip = painter.with_clip_rect(rect.shrink(4.0));
    clip.text(
        Pos2::new(rect.left() + 10.0, rect.top() + 7.0),
        egui::Align2::LEFT_TOP,
        label.to_uppercase(),
        FontId::proportional(9.5),
        text_faint(),
    );
    clip.text(
        Pos2::new(rect.left() + 10.0, rect.bottom() - 7.0),
        egui::Align2::LEFT_BOTTOM,
        value,
        heading_font(12.5),
        text(),
    );
}

pub fn error_notice<R>(ui: &mut Ui, add_contents: impl FnOnce(&mut Ui) -> R) -> egui::InnerResponse<R> {
    egui::Frame::new()
        .fill(error_fill())
        .stroke(Stroke::new(1.0, error_stroke()))
        .corner_radius(8)
        .inner_margin(Margin::symmetric(14, 10))
        .show(ui, |ui| {
            let width = ui.available_width();
            vertical_child(ui, width, add_contents)
        })
}

pub fn info_notice<R>(ui: &mut Ui, add_contents: impl FnOnce(&mut Ui) -> R) -> egui::InnerResponse<R> {
    egui::Frame::new()
        .fill(info_fill())
        .stroke(Stroke::new(1.0, info_stroke()))
        .corner_radius(8)
        .inner_margin(Margin::symmetric(14, 10))
        .show(ui, |ui| {
            let width = ui.available_width();
            vertical_child(ui, width, add_contents)
        })
}

#[cfg(target_os = "windows")]
pub fn apply_dark_titlebar() {
    use std::sync::atomic::AtomicU8;
    static APPLIED_THEME: AtomicU8 = AtomicU8::new(255);
    let theme = current_theme() as u8;
    if APPLIED_THEME.load(Ordering::Relaxed) == theme {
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
    let title: Vec<u16> = "Lyra EQ"
        .encode_utf16()
        .chain(std::iter::once(0))
        .collect();
    let hwnd = unsafe { FindWindowW(std::ptr::null(), title.as_ptr()) };
    if hwnd == 0 {
        return;
    }
    let p = palette();
    let dark: u32 = 1;
    let caption: u32 = ((p.bg.b() as u32) << 16) | ((p.bg.g() as u32) << 8) | (p.bg.r() as u32);
    let border_color: u32 =
        ((p.border.b() as u32) << 16) | ((p.border.g() as u32) << 8) | (p.border.r() as u32);
    unsafe {
        DwmSetWindowAttribute(hwnd, 20, &dark as *const u32 as *const core::ffi::c_void, 4);
        DwmSetWindowAttribute(hwnd, 35, &caption as *const u32 as *const core::ffi::c_void, 4);
        DwmSetWindowAttribute(hwnd, 34, &border_color as *const u32 as *const core::ffi::c_void, 4);
    }
    APPLIED_THEME.store(theme, Ordering::Relaxed);
}

#[cfg(not(target_os = "windows"))]
pub fn apply_dark_titlebar() {}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn theme_ids_round_trip_and_palettes_change_accent() {
        for theme in ThemeId::ALL {
            assert_eq!(ThemeId::from_id(theme.id()), Some(theme));
        }
        let mut previews: Vec<[Color32; 5]> = Vec::new();
        let mut logo_colors: Vec<(Color32, Color32, Color32)> = Vec::new();
        for theme in ThemeId::ALL {
            let palette = theme.palette();
            let preview = theme.palette_preview();
            assert_eq!(preview[2], palette.accent_strong);
            assert!(!previews.contains(&preview), "each theme needs a distinct palette preview");
            previews.push(preview);
            let colors = brand_colors_for(&palette);
            assert_eq!(colors.2, palette.accent_strong);
            assert_ne!(colors.0, colors.1);
            assert_ne!(colors.1, colors.2);
            assert!(!logo_colors.contains(&colors), "each theme needs a distinct logo palette");
            logo_colors.push(colors);
        }
        assert_eq!(ThemeId::Crimson.palette_preview()[2], Color32::from_rgb(239, 68, 68));
        assert_eq!(ThemeId::Cyan.palette_preview()[2], Color32::from_rgb(34, 211, 238));
        set_theme(ThemeId::Cyan);
        assert_eq!(accent(), Color32::from_rgb(103, 232, 249));
        set_theme(ThemeId::Cobalt);
        assert_eq!(accent(), Color32::from_rgb(96, 165, 250));
        set_theme(ThemeId::Crimson);
        assert_eq!(accent(), Color32::from_rgb(248, 113, 113));
    }
}
