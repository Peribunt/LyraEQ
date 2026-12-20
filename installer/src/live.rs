//! Standalone Desk helper: no wizard, application payload, or Cargo dependencies.
#![cfg_attr(not(test), windows_subsystem = "windows")]

mod win;

fn main() {
    let status = match win::live::run() {
        Ok(status) => status,
        Err(error) => {
            win::dialog("Audio setup failed", &error, None, win::DialogTone::Error);
            1
        }
    };
    std::process::exit(status);
}
