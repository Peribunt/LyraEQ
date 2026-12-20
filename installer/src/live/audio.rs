//! Stop only active dependents of Windows Audio, using normal SCM controls.
use super::*;
use std::time::{Duration, Instant};

type ServiceHandle = *mut c_void;
const STOPPED: u32 = 1;
const STOP_PENDING: u32 = 3;
const RUNNING: u32 = 4;
const QUERY_ENUMERATE: u32 = 0x04 | 0x08;
const START_STOP: u32 = 0x10 | 0x20;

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

#[repr(C)]
struct Dependent {
    name: *const u16,
    display_name: *const u16,
    status: Status,
}

#[link(name = "advapi32")]
extern "system" {
    fn OpenSCManagerW(machine: *const u16, database: *const u16, access: u32) -> ServiceHandle;
    fn OpenServiceW(manager: ServiceHandle, name: *const u16, access: u32) -> ServiceHandle;
    fn CloseServiceHandle(service: ServiceHandle) -> i32;
    fn EnumDependentServicesW(service: ServiceHandle, state: u32, entries: *mut Dependent,
        size: u32, needed: *mut u32, count: *mut u32) -> i32;
    fn QueryServiceStatus(service: ServiceHandle, status: *mut Status) -> i32;
    fn ControlService(service: ServiceHandle, control: u32, status: *mut Status) -> i32;
    fn StartServiceW(service: ServiceHandle, count: u32, args: *const *const u16) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn lstrlenW(text: *const u16) -> i32;
}

struct Handle(ServiceHandle);
impl Drop for Handle {
    fn drop(&mut self) { unsafe { CloseServiceHandle(self.0); } }
}

struct Service {
    handle: Handle,
    name: String,
    stopped: bool,
}

impl Service {
    fn error(&self, operation: &str) -> String {
        let error = std::io::Error::last_os_error();
        format!("{operation} {}: {error}", self.name)
    }

    fn dependents(&self) -> Result<Vec<String>, String> {
        const SERVICE_ACTIVE: u32 = 1;
        let (mut size, mut count) = (0, 0);
        if unsafe { EnumDependentServicesW(self.handle.0, SERVICE_ACTIVE, null_mut(), 0, &mut size, &mut count) } != 0 {
            return Ok(Vec::new());
        }
        if std::io::Error::last_os_error().raw_os_error() != Some(ERROR_MORE_DATA) {
            return Err(self.error("List services depending on"));
        }
        // SCM puts the UTF-16 names after the aligned ENUM_SERVICE_STATUSW entries.
        let mut buffer = Vec::<Dependent>::with_capacity((size as usize).div_ceil(std::mem::size_of::<Dependent>()));
        unsafe {
            if EnumDependentServicesW(self.handle.0, SERVICE_ACTIVE, buffer.as_mut_ptr(), size, &mut size, &mut count) == 0 {
                return Err(self.error("List services depending on"));
            }
            buffer.set_len(count as usize);
            Ok(buffer.iter().map(|entry| {
                let units = std::slice::from_raw_parts(entry.name, lstrlenW(entry.name) as usize);
                String::from_utf16_lossy(units)
            }).collect())
        }
    }

    fn state(&self) -> Result<u32, String> {
        let mut status = Status::default();
        if unsafe { QueryServiceStatus(self.handle.0, &mut status) } == 0 {
            return Err(self.error("Query"));
        }
        Ok(status.state)
    }

    fn wait(&self, target: u32) -> Result<(), String> {
        let deadline = Instant::now() + Duration::from_secs(20);
        while self.state()? != target {
            if Instant::now() >= deadline { return Err(format!("Timed out waiting for {}.", self.name)); }
            std::thread::sleep(Duration::from_millis(100));
        }
        Ok(())
    }

    fn stop(&mut self) -> Result<(), String> {
        match self.state()? {
            RUNNING => (),
            STOPPED if self.name != "Audiosrv" => return Ok(()),
            STOP_PENDING if self.name != "Audiosrv" => return self.wait(STOPPED),
            _ => return Err(format!("{} is not running. Start it before changing outputs.", self.name)),
        }
        let mut status = Status::default();
        if unsafe { ControlService(self.handle.0, 1, &mut status) } == 0 {
            return Err(self.error("Stop"));
        }
        // A timeout after SCM accepted the stop still needs a restart attempt.
        self.stopped = true;
        self.wait(STOPPED)
    }

    fn restore(&mut self) -> Result<(), String> {
        if !self.stopped { return Ok(()); }
        self.stopped = false;
        if self.state()? == STOP_PENDING { self.wait(STOPPED)?; }
        if self.state()? == STOPPED && unsafe { StartServiceW(self.handle.0, 0, null()) } == 0 {
            return Err(self.error("Restart"));
        }
        self.wait(RUNNING)
    }
}

impl Drop for Service {
    fn drop(&mut self) { let _ = self.restore(); }
}

// Open the entire tree before interrupting playback. Shared dependents must
// stop once, ahead of every service they depend on (SCM error 1051).
fn restart_order(access: u32) -> Result<Vec<Service>, String> {
    fn visit(manager: &Handle, name: String, access: u32, services: &mut Vec<Service>) -> Result<(), String> {
        if services.iter().any(|s| s.name.eq_ignore_ascii_case(&name)) { return Ok(()); }
        let key = wide(&name);
        let handle = unsafe { OpenServiceW(manager.0, key.as_ptr(), access) };
        if handle.is_null() {
            let error = std::io::Error::last_os_error();
            return Err(format!("Open {name}: {error}"));
        }
        let service = Service { handle: Handle(handle), name, stopped: false };
        for child in service.dependents()? { visit(manager, child, access, services)?; }
        services.push(service);
        Ok(())
    }
    const SC_MANAGER_CONNECT: u32 = 1;
    let manager = unsafe { OpenSCManagerW(null(), null(), SC_MANAGER_CONNECT) };
    if manager.is_null() { return Err(last_error("Open Service Control Manager")); }
    let mut services = Vec::new();
    visit(&Handle(manager), "Audiosrv".into(), access, &mut services)?;
    services.reverse();
    Ok(services)
}

pub(super) fn with_stopped_audio(change: impl FnOnce() -> Result<(), String>) -> Result<i32, String> {
    let mut services = restart_order(QUERY_ENUMERATE | START_STOP)?;
    let result = services.iter_mut().rev().try_for_each(Service::stop).and_then(|()| change());
    // On partial shutdown or a failed change, restore every service we stopped,
    // even if another service fails to come back.
    let errors: Vec<_> = services.iter_mut().filter_map(|service| service.restore().err()).collect();
    if errors.is_empty() { return result.map(|()| 0); }
    let restart = errors.join("\n");
    match result {
        Ok(()) => {
            show_warning(TITLE, &format!("Settings saved. {restart}\nRestart Windows to restore audio."));
            Ok(3010)
        }
        Err(error) => Err(format!("{error}\n{restart}\nRestart Windows to restore audio.")),
    }
}

#[test]
fn audio_dependency_order_avoids_1051_without_stopping_services() {
    // Query-only handles: this exercises Windows' actual dependency graph, not audio control.
    let services = restart_order(QUERY_ENUMERATE).unwrap();
    assert_eq!(services[0].name, "Audiosrv");
    for (index, service) in services.iter().enumerate() {
        println!("Restart {}: {}", index + 1, service.name);
        for child in service.dependents().unwrap() {
            let matches: Vec<_> = services.iter().enumerate()
                .filter(|(_, s)| s.name.eq_ignore_ascii_case(&child)).collect();
            assert_eq!(matches.len(), 1);
            assert!(matches[0].0 > index, "{} must stop before {}", child, service.name);
        }
    }
}
