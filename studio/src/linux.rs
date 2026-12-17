//! A PipeWire recording stream presented as a virtual sink. Pin playback to the
//! original sink by serial so selecting Lyra as the default cannot feed it back.
mod processor;

use crate::dsp::EqState;
use processor::{Processor, BLOCK};
use std::io::{Read, Write};
use std::path::PathBuf;
use std::process::{Child, Command, Stdio};
use std::sync::{Arc, Mutex};
use std::thread;

pub fn user_dir(key: &str, fallback: &str) -> PathBuf {
    std::env::var_os(key)
        .map(PathBuf::from)
        .filter(|path| path.is_absolute())
        .unwrap_or_else(|| {
            std::env::home_dir()
                .unwrap_or_else(|| PathBuf::from("."))
                .join(fallback)
        })
        .join("lyra-eq")
}

fn output_serial() -> Result<String, String> {
    let output = Command::new("wpctl")
        .args(["inspect", "@DEFAULT_AUDIO_SINK@"])
        .output()
        .map_err(|e| format!("Install WirePlumber (wpctl): {e}"))?;
    let info = String::from_utf8_lossy(&output.stdout);
    let property = |name: &str| {
        info.lines().find_map(|line| {
            let (key, value) = line.trim_start_matches([' ', '*']).split_once(" = ")?;
            (key == name).then(|| value.trim_matches('"'))
        })
    };
    if property("node.name") == Some("lyra_eq") {
        return Err("Select a physical output before starting Lyra EQ.".into());
    }
    property("object.serial")
        .and_then(|s| s.parse::<u64>().ok())
        .map(|n| n.to_string())
        .ok_or_else(|| "No default PipeWire output. Check WirePlumber and select an output.".into())
}

fn stream(mode: &str, target: &str, props: &str) -> Command {
    // Buffered pw-cat stdout can defer a full quantum and cause alternating
    // underflows on playback. Forward every capture block immediately.
    let mut cmd = if mode == "-r" {
        let mut unbuffered = Command::new("stdbuf");
        unbuffered.args(["-o0", "pw-cat"]);
        unbuffered
    } else {
        Command::new("pw-cat")
    };
    cmd.args([
        mode,
        "--target",
        target,
        "-P",
        props,
        "--raw",
        "--format",
        "f32",
        "--rate",
        "48000",
        "--channels",
        "2",
        "--latency",
        "512",
        "-",
    ]);
    cmd
}

struct Process(Child);
impl Drop for Process {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}

struct Session {
    target: String,
    capture: Process,
    playback: Process,
    pending: Arc<Mutex<Option<Processor>>>,
    worker: thread::JoinHandle<std::io::Result<()>>,
}

#[derive(Default)]
pub struct Audio {
    session: Option<Session>,
    room: Option<[Vec<f32>; 4]>,
}

impl Audio {
    pub fn set_room(&mut self, channels: [&[f32]; 4]) {
        self.room = Some(channels.map(<[f32]>::to_vec));
    }

    pub fn output(&self) -> Option<&str> {
        self.session.as_ref().map(|s| s.target.as_str())
    }

    pub fn running(&self) -> bool {
        self.session.is_some()
    }

    pub fn stop(&mut self) {
        if let Some(session) = self.session.take() {
            drop(session.capture);
            drop(session.playback);
            let _ = session.worker.join();
        }
    }

    pub fn poll_error(&mut self) -> Option<String> {
        let s = self.session.as_mut()?;
        if s.worker.is_finished()
            || s.capture.0.try_wait().ok().flatten().is_some()
            || s.playback.0.try_wait().ok().flatten().is_some()
        {
            self.stop();
            return Some("PipeWire stream stopped. Check your output and restart EQ.".into());
        }
        None
    }

    pub fn update(&self, eq: &EqState, applied: bool, mix: Option<f64>) {
        if let Some(session) = &self.session {
            let next = Processor::new(eq, self.room.as_ref().filter(|_| applied), mix);
            *session.pending.lock().unwrap() = Some(next);
        }
    }

    pub fn start(&mut self, eq: &EqState, applied: bool, mix: Option<f64>) -> Result<(), String> {
        let target = output_serial()?;
        let processor = Processor::new(eq, self.room.as_ref().filter(|_| applied), mix);
        let err = |e| format!("Could not start PipeWire (pw-cat and stdbuf required): {e}");

        let mut playback = Process(stream("-p", &target,
            "{ node.name=lyra_output node.dont-reconnect=true node.dont-fallback=true node.dont-move=true media.name=\"Lyra EQ output\" }")
            .stdin(Stdio::piped()).spawn().map_err(err)?);
        let mut capture = Process(stream("-r", "0",
            "{ media.class=Audio/Sink node.name=lyra_eq node.description=\"Lyra EQ\" node.virtual=true node.always-process=true priority.session=1 }")
            .stdout(Stdio::piped()).spawn().map_err(err)?);
        let mut input = capture.0.stdout.take().unwrap();
        let mut output = playback.0.stdin.take().unwrap();
        let pending = Arc::new(Mutex::new(None::<Processor>));
        let updates = pending.clone();
        let worker = thread::spawn(move || {
            let mut active = processor;
            let mut bytes = [0; BLOCK * 8];
            // Start playback with two blocks of headroom for scheduling jitter.
            input.read_exact(&mut bytes)?;
            output.write_all(&[0; BLOCK * 8 * 2])?;
            loop {
                let mut samples = [[0.0; BLOCK]; 2];
                for (i, chunk) in bytes.chunks_exact(4).enumerate() {
                    samples[i % 2][i / 2] = f32::from_ne_bytes(chunk.try_into().unwrap());
                }
                let next = updates.try_lock().ok().and_then(|mut slot| slot.take());
                if let Some(mut next) = next {
                    let mut old = samples;
                    active.process(&mut old);
                    next.process(&mut samples);
                    for ch in 0..2 {
                        for i in 0..BLOCK {
                            let t = (i + 1) as f32 / BLOCK as f32;
                            samples[ch][i] = old[ch][i] * (1.0 - t) + samples[ch][i] * t;
                        }
                    }
                    active = next;
                } else {
                    active.process(&mut samples);
                }
                for (i, chunk) in bytes.chunks_exact_mut(4).enumerate() {
                    let x = samples[i % 2][i / 2];
                    let safe = if x.is_finite() {
                        x.clamp(-1.0, 1.0)
                    } else {
                        0.0
                    };
                    chunk.copy_from_slice(&safe.to_ne_bytes());
                }
                output.write_all(&bytes)?;
                input.read_exact(&mut bytes)?;
            }
        });
        self.session = Some(Session {
            target,
            capture,
            playback,
            pending,
            worker,
        });
        Ok(())
    }
}

pub mod playback {
    use super::*;
    use std::sync::Mutex;
    pub(super) static PLAYER: Mutex<Option<Process>> = Mutex::new(None);

    pub fn play_file(path: &std::path::Path, output: Option<&str>) -> Result<(), String> {
        // Retain the open file descriptor after the UI unlinks its temporary WAV.
        let file = std::fs::File::open(path).map_err(|e| e.to_string())?;
        let mut command = Command::new("pw-cat");
        // The preview is already convolved. Skip the live room filter.
        if let Some(serial) = output {
            command.args(["--target", serial]);
        }
        let child = command
            .args(["-p", "/proc/self/fd/0"])
            .stdin(file)
            .spawn()
            .map_err(|e| format!("pw-cat: {e}"))?;
        *PLAYER.lock().unwrap() = Some(Process(child));
        Ok(())
    }

    pub fn stop() {
        PLAYER.lock().unwrap().take();
    }
}

#[test]
#[ignore = "requires a private PipeWire session with a testout null sink"]
fn pipewire_roundtrip() {
    use std::time::Duration;
    assert_eq!(
        std::env::var("LYRA_TEST_PIPEWIRE").as_deref(),
        Ok("isolated")
    );
    let mut audio = Audio::default();
    let eq = EqState {
        preamp: -6.0206,
        ..Default::default()
    };
    audio.start(&eq, false, None).unwrap();
    thread::sleep(Duration::from_millis(500));
    let mut monitor = Process(
        stream("-r", "testout", "{ stream.capture.sink=true }")
            .stdout(Stdio::piped())
            .spawn()
            .unwrap(),
    );
    let mut recorded = monitor.0.stdout.take().unwrap();
    let reader = thread::spawn(move || {
        let mut data = vec![];
        recorded.read_to_end(&mut data).unwrap();
        data.chunks_exact(4)
            .map(|x| f32::from_ne_bytes(x.try_into().unwrap()))
            .collect::<Vec<_>>()
    });
    thread::sleep(Duration::from_millis(300));
    let mut source = Process(
        stream("-p", "lyra_eq", "{}")
            .stdin(Stdio::piped())
            .spawn()
            .unwrap(),
    );
    let mut pipe = source.0.stdin.take().unwrap();
    for gain in [false, true] {
        if gain {
            audio.update(&EqState::default(), false, None);
        }
        for _ in 0..140 {
            pipe.write_all(&0.25f32.to_ne_bytes().repeat(BLOCK * 2))
                .unwrap();
        }
    }
    drop(pipe);
    assert!(source.0.wait().unwrap().success());
    thread::sleep(Duration::from_millis(300));
    drop(monitor);
    audio.stop();
    let data = reader.join().unwrap();
    let mut total = 0;
    for level in [0.125, 0.25] {
        let count = data.iter().filter(|x| (**x - level).abs() < 0.001).count();
        eprintln!("{count} samples at {level}");
        assert!(count > 100_000);
        total += count;
    }
    // Allow for the crossfade and scheduling jitter, but catch dropped blocks.
    assert!(total > 280 * BLOCK * 2 * 95 / 100);
    let wav = crate::room_audio::encode_pcm16_wav(&[0.1; 4800], &[0.1; 4800], 48000);
    let mut temp = tempfile::NamedTempFile::new().unwrap();
    temp.write_all(&wav).unwrap();
    playback::play_file(temp.path(), None).unwrap();
    drop(temp);
    assert!(playback::PLAYER
        .lock()
        .unwrap()
        .take()
        .unwrap()
        .0
        .wait()
        .unwrap()
        .success());
}
