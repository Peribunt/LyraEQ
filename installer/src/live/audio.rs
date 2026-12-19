//! Do not force-stop dependent services or silently ignore a failed stop.
use super::*;
use std::time::{Duration, Instant};

type ServiceHandle = *mut c_void;
const STOPPED: u32 = 1;
const STOP_PENDING: u32 = 3;
const RUNNING: u32 = 4;

#[repr(C)]
#[derive(Default)]
struct Status {
    kind: u32,
    state: u32,
    controls: u32,
    exit_code: u32,
    service_exit: u32,
    checkpoint: u32,
    wait_hint: u32,
}

#[link(name = "advapi32")]
extern "system" {
    fn OpenSCManagerW(machine: *const u16, database: *const u16, access: u32) -> ServiceHandle;
    fn OpenServiceW(manager: ServiceHandle, name: *const u16, access: u32) -> ServiceHandle;
    fn CloseServiceHandle(service: ServiceHandle) -> i32;
    fn QueryServiceStatus(service: ServiceHandle, status: *mut Status) -> i32;
    fn ControlService(service: ServiceHandle, control: u32, status: *mut Status) -> i32;
    fn StartServiceW(service: ServiceHandle, count: u32, args: *const *const u16) -> i32;
}

struct WindowsAudio {
    handle: ServiceHandle,
    stopped: bool,
}

impl WindowsAudio {
    fn open() -> Result<Self, String> {
        const SC_MANAGER_CONNECT: u32 = 1;
        const QUERY_START_STOP: u32 = 0x04 | 0x10 | 0x20;
        let manager = unsafe { OpenSCManagerW(null(), null(), SC_MANAGER_CONNECT) };
        if manager.is_null() { return Err(last_error("Open Service Control Manager")); }
        let handle = unsafe { OpenServiceW(manager, wide("Audiosrv").as_ptr(), QUERY_START_STOP) };
        let result = if handle.is_null() {
            Err(last_error("Open Windows Audio"))
        } else {
            Ok(Self { handle, stopped: false })
        };
        unsafe { CloseServiceHandle(manager); }
        result
    }

    fn state(&self) -> Result<u32, String> {
        let mut status = Status::default();
        if unsafe { QueryServiceStatus(self.handle, &mut status) } == 0 {
            return Err(last_error("Query Windows Audio"));
        }
        Ok(status.state)
    }

    fn wait(&self, target: u32) -> Result<(), String> {
        let deadline = Instant::now() + Duration::from_secs(20);
        while self.state()? != target {
            if Instant::now() >= deadline { return Err("Timed out waiting for Windows Audio.".into()); }
            std::thread::sleep(Duration::from_millis(100));
        }
        Ok(())
    }

    fn stop(&mut self) -> Result<(), String> {
        if self.state()? != RUNNING {
            return Err("Start Windows Audio before changing outputs.".into());
        }
        let mut status = Status::default();
        if unsafe { ControlService(self.handle, 1, &mut status) } == 0 {
            return Err(last_error("Stop Windows Audio"));
        }
        self.stopped = true;
        self.wait(STOPPED)
    }

    fn restore(&mut self) -> Result<(), String> {
        if !self.stopped { return Ok(()); }
        self.stopped = false;
        if self.state()? == STOP_PENDING { self.wait(STOPPED)?; }
        if self.state()? == STOPPED && unsafe { StartServiceW(self.handle, 0, null()) } == 0 {
            return Err(last_error("Restart Windows Audio"));
        }
        self.wait(RUNNING)
    }
}

impl Drop for WindowsAudio {
    fn drop(&mut self) {
        let _ = self.restore();
        unsafe { CloseServiceHandle(self.handle); }
    }
}

pub(super) fn with_stopped_audio(change: impl FnOnce() -> Result<(), String>) -> Result<i32, String> {
    let mut audio = WindowsAudio::open()?;
    let result = audio.stop().and_then(|()| change());
    match (result, audio.restore()) {
        (result, Ok(())) => result.map(|()| 0),
        (Ok(()), Err(error)) => {
            show_warning(TITLE, &format!("Settings saved. {error}\nRestart Windows to restore audio."));
            Ok(3010)
        }
        (Err(error), Err(restart)) => Err(format!("{error}\n{restart}\nRestart Windows to restore audio.")),
    }
}
