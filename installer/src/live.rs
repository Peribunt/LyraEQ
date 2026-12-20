//! Standalone Desk helper: no wizard, application payload, or Cargo dependencies.
#![cfg_attr(not(test), windows_subsystem = "windows")]

mod win;

fn main() {
    let status = match win::live::run() {
        Ok(status) => status,
        Err(error) => {
            win::message_box("Lyra Desk audio setup error",
                &format!("{error}\n\nPress Ctrl+C while this dialog is open to copy the report."), true);
            1
        }
    };
    std::process::exit(status);
}
