//! egui rendering for the backend peak meter snapshot.

use crate::ui_theme::{border, danger, graph_bg, success, text_faint, text_soft, warning, with_alpha};
use eframe::egui;
use egui::{Align2, CornerRadius, FontId, Pos2, Rect, Sense, Stroke, StrokeKind, Vec2};
use lyra_eq_backend::peak_meter::{format_peak, linear_to_db, peak_fraction, PeakMeter};
use std::time::Duration;

const REPAINT_INTERVAL_MS: u64 = 50;
const METER_WIDTH: f32 = 246.0;
const SPLIT_METER_WIDTH: f32 = 336.0;
const METER_HEIGHT: f32 = 28.0;
const PEAK_RED_DB: f32 = -1.0;
const PEAK_WARNING_DB: f32 = -6.0;

pub fn extra_width(meter: &PeakMeter) -> f32 {
    if meter.is_split() {
        SPLIT_METER_WIDTH - METER_WIDTH
    } else {
        0.0
    }
}

pub fn ui(meter: &mut PeakMeter, ui: &mut egui::Ui) {
    let snapshot = meter.snapshot();
    let width = if snapshot.split { SPLIT_METER_WIDTH } else { METER_WIDTH };
    let (rect, response) =
        ui.allocate_exact_size(Vec2::new(width, METER_HEIGHT), Sense::click());
    let painter = ui.painter_at(rect);
    if snapshot.split {
        let row_height = METER_HEIGHT / 2.0;
        for channel in 0..2 {
            let row = Rect::from_min_size(
                Pos2::new(rect.left(), rect.top() + channel as f32 * row_height),
                Vec2::new(rect.width(), row_height),
            );
            let center_y = row.center().y;
            let current = snapshot.current[channel];
            let hold = snapshot.hold[channel];
            let clipped = snapshot.clipped[channel];
            let hot = clipped || linear_to_db(hold) >= PEAK_RED_DB;
            let label_color = if hot { danger() } else { text_faint() };
            painter.text(
                Pos2::new(row.left() + 1.0, center_y),
                Align2::LEFT_CENTER,
                if channel == 0 { "L" } else { "R" },
                FontId::proportional(9.5),
                label_color,
            );
            let bar_rect = Rect::from_min_size(
                Pos2::new(row.left() + 16.0, center_y - 3.0),
                Vec2::new(196.0, 6.0),
            );
            draw_meter_bar(&painter, bar_rect, current, hold, clipped);
            let value_text = if snapshot.error.is_some() && hold <= 0.0 {
                "--".to_string()
            } else {
                format_peak(hold)
            };
            let value_color = if hot {
                danger()
            } else if linear_to_db(hold) >= PEAK_WARNING_DB {
                warning()
            } else {
                text_soft()
            };
            painter.text(
                Pos2::new(row.right() - 1.0, center_y),
                Align2::RIGHT_CENTER,
                value_text,
                FontId::proportional(10.0),
                value_color,
            );
        }
    } else {
        let current = snapshot.current[0].max(snapshot.current[1]);
        let hold = snapshot.hold[0].max(snapshot.hold[1]);
        let clipped = snapshot.clipped[0] || snapshot.clipped[1];
        let hot = clipped || linear_to_db(hold) >= PEAK_RED_DB;
        let label_color = if hot { danger() } else { text_faint() };
        painter.text(
            Pos2::new(rect.left() + 1.0, rect.center().y),
            Align2::LEFT_CENTER,
            if clipped { "CLIP" } else { "PEAK" },
            FontId::proportional(9.5),
            label_color,
        );
        let bar_rect = Rect::from_min_size(
            Pos2::new(rect.left() + 34.0, rect.center().y - 5.0),
            Vec2::new(112.0, 10.0),
        );
        draw_meter_bar(&painter, bar_rect, current, hold, clipped);
        let value_text = if snapshot.error.is_some() && hold <= 0.0 {
            "--".to_string()
        } else {
            format_peak(hold)
        };
        let value_color = if hot {
            danger()
        } else if linear_to_db(hold) >= PEAK_WARNING_DB {
            warning()
        } else {
            text_soft()
        };
        painter.text(
            Pos2::new(rect.right() - 1.0, rect.center().y),
            Align2::RIGHT_CENTER,
            value_text,
            FontId::proportional(10.5),
            value_color,
        );
    }
    let current_text = if snapshot.split {
        format!(
            "L {} / R {}",
            format_peak(snapshot.current[0]),
            format_peak(snapshot.current[1])
        )
    } else {
        format_peak(snapshot.current[0].max(snapshot.current[1]))
    };
    let hold_text = if snapshot.split {
        format!(
            "L {} / R {}",
            format_peak(snapshot.hold[0]),
            format_peak(snapshot.hold[1])
        )
    } else {
        format_peak(snapshot.hold[0].max(snapshot.hold[1]))
    };
    let clip_text = if snapshot.clipped[0] && snapshot.clipped[1] {
        " (L+R clipped)"
    } else if snapshot.clipped[0] {
        " (L clipped)"
    } else if snapshot.clipped[1] {
        " (R clipped)"
    } else {
        ""
    };
    let source_text = if snapshot.source_is_apo {
        "Post-processing output tap (after Equalizer APO preamp, filters and room simulation)."
    } else {
        "Default-output peak via WASAPI loopback (post-Equalizer APO fallback)."
    };
    let mut tooltip = format!(
        "{} Current: {}. Held peak: {}{}. Click to reset peak hold and clip.",
        source_text, current_text, hold_text, clip_text
    );
    if let Some(error) = &snapshot.error {
        tooltip.push_str(&format!(" Meter error: {error}"));
    }
    let response = response.on_hover_text(tooltip);
    if response.clicked() {
        meter.reset_hold();
    }
    ui.ctx()
        .request_repaint_after(Duration::from_millis(REPAINT_INTERVAL_MS));
}

fn draw_meter_bar(painter: &egui::Painter, bar_rect: Rect, current: f32, hold: f32, clipped: bool) {
    let hot = clipped || linear_to_db(hold.max(current)) >= PEAK_RED_DB;
    let background = if hot {
        with_alpha(danger(), 36)
    } else {
        graph_bg()
    };
    painter.rect_filled(bar_rect, CornerRadius::same(3), background);
    painter.rect_stroke(
        bar_rect,
        CornerRadius::same(3),
        Stroke::new(1.0, if hot { danger() } else { border() }),
        StrokeKind::Inside,
    );
    let current_fraction = peak_fraction(current);
    if current_fraction > 0.0 {
        let fill_rect = Rect::from_min_size(
            bar_rect.min,
            Vec2::new(bar_rect.width() * current_fraction, bar_rect.height()),
        );
        let db = linear_to_db(current);
        let color = if hot || db >= PEAK_RED_DB {
            danger()
        } else if db >= PEAK_WARNING_DB {
            warning()
        } else {
            success()
        };
        painter.rect_filled(fill_rect, CornerRadius::same(2), color);
    }
    let hold_fraction = peak_fraction(hold);
    if hold_fraction > 0.0 {
        let x = bar_rect.left() + bar_rect.width() * hold_fraction;
        let color = if hot { danger() } else { text_soft() };
        painter.line_segment(
            [
                Pos2::new(x, bar_rect.top() - 1.0),
                Pos2::new(x, bar_rect.bottom() + 1.0),
            ],
            Stroke::new(1.5, color),
        );
    }
}
