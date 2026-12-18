#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod app;
mod audio_endpoint;
mod dsp;
mod head_tracking;
mod peak_meter;
mod room_acoustics;
mod room_audio;
mod room_config;
mod room_data;
mod room_shared;
mod room_simd;
mod room_topdown;
mod room_ui;
mod room_view3d;
mod studio;
mod ui_theme;
mod update;

use app::StudioApp;
use studio::Studio;

fn window_icon() -> eframe::egui::IconData {
    ui_theme::logo_icon_data()
}

fn main() -> eframe::Result<()> {
    let cli = studio::parse_cli();
    if cli.help {
        println!("{}", studio::usage());
        return Ok(());
    }
    let auto_update = !cli.no_update;
    let studio = match Studio::new(cli.config_path, cli.data_dir, cli.no_sync) {
        Ok(studio) => studio,
        Err(error) => {
            eprintln!("Could not initialise Lyra EQ: {}", error);
            std::process::exit(1);
        }
    };
    let options = eframe::NativeOptions {
        viewport: eframe::egui::ViewportBuilder::default()
            .with_inner_size([1480.0, 980.0])
            .with_min_inner_size([1080.0, 700.0])
            .with_title("Lyra EQ")
            .with_icon(window_icon()),
        ..Default::default()
    };
    eframe::run_native(
        "Lyra EQ",
        options,
        Box::new(move |creation_context| {
            let app = StudioApp::new(studio, auto_update);
            ui_theme::configure_style(&creation_context.egui_ctx);
            Ok(Box::new(app) as Box<dyn eframe::App>)
        }),
    )
}
