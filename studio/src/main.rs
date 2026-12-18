#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

mod app;
mod peak_meter_ui;
mod room_topdown;
mod room_ui;
mod room_view3d;
mod ui_theme;

use app::StudioApp;
use lyra_eq_backend::studio::{parse_cli, usage, Studio};

fn window_icon() -> eframe::egui::IconData {
    ui_theme::logo_icon_data()
}

fn main() -> eframe::Result<()> {
    let args: Vec<String> = std::env::args().collect();
    if let Some(index) = args.iter().position(|arg| arg == "--device-job") {
        let Some(path) = args.get(index + 1) else {
            std::process::exit(2);
        };
        match lyra_eq_backend::audio_devices::run_device_job_file(std::path::Path::new(path)) {
            Ok(()) => std::process::exit(0),
            Err(_) => std::process::exit(1),
        }
    }
    let cli = parse_cli();
    if cli.help {
        println!("{}", usage());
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
