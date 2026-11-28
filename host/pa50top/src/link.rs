//! Connection to the board: a background thread that owns the serial port
//! (or the built-in simulator), delivers received lines and sends commands.

use std::sync::mpsc::{self, Receiver, Sender, TryRecvError};
use std::thread;
use std::time::{Duration, Instant};

pub const BAUD: u32 = 38400;
/// Pause between commands: the board parses one line at a time from a small buffer.
const CMD_GAP: Duration = Duration::from_millis(150);
const RECONNECT_EVERY: Duration = Duration::from_secs(2);

pub enum LinkEvent {
    Connected(String),
    Disconnected(String),
    Line(String),
}

pub struct Link {
    pub events: Receiver<LinkEvent>,
    cmds: Sender<String>,
}

impl Link {
    pub fn send(&self, cmd: impl Into<String>) {
        let _ = self.cmds.send(cmd.into());
    }

    pub fn serial(port: Option<String>) -> Link {
        let (ev_tx, events) = mpsc::channel();
        let (cmds, cmd_rx) = mpsc::channel();
        thread::spawn(move || serial_thread(port, ev_tx, cmd_rx));
        Link { events, cmds }
    }

    pub fn demo() -> Link {
        let (ev_tx, events) = mpsc::channel();
        let (cmds, cmd_rx) = mpsc::channel();
        thread::spawn(move || crate::sim::run(ev_tx, cmd_rx));
        Link { events, cmds }
    }
}

/// Picks the most likely USB-UART: CH340 / FTDI / CP210x / CDC names, `cu.*` on macOS.
pub fn guess_port() -> Option<String> {
    let mut names: Vec<String> = serialport::available_ports()
        .ok()?
        .into_iter()
        .map(|p| p.port_name)
        .filter(|n| !n.starts_with("/dev/tty.")) // macOS: the cu.* twin does not wait for DCD
        .collect();
    names.sort();
    let score = |n: &str| {
        let n = n.to_lowercase();
        if n.contains("wchusbserial") || n.contains("usbserial") || n.contains("ttyusb") {
            0
        } else if n.contains("usbmodem") || n.contains("ttyacm") {
            1
        } else if n.starts_with("com") {
            2
        } else {
            3
        }
    };
    names.into_iter().filter(|n| score(n) < 3 || cfg!(windows)).min_by_key(|n| score(n))
}

fn serial_thread(fixed: Option<String>, ev: Sender<LinkEvent>, cmds: Receiver<String>) {
    loop {
        let Some(name) = fixed.clone().or_else(guess_port) else {
            if ev.send(LinkEvent::Disconnected("no serial port found".into())).is_err() {
                return;
            }
            thread::sleep(RECONNECT_EVERY);
            continue;
        };
        match serialport::new(&name, BAUD).timeout(Duration::from_millis(20)).open() {
            Ok(port) => {
                if ev.send(LinkEvent::Connected(name.clone())).is_err() {
                    return;
                }
                let why = pump(port, &ev, &cmds);
                if ev.send(LinkEvent::Disconnected(format!("{name}: {why}"))).is_err() {
                    return;
                }
            }
            Err(e) => {
                if ev.send(LinkEvent::Disconnected(format!("{name}: {e}"))).is_err() {
                    return;
                }
            }
        }
        thread::sleep(RECONNECT_EVERY);
    }
}

/// Moves data until the port fails; returns the reason.
fn pump(mut port: Box<dyn serialport::SerialPort>, ev: &Sender<LinkEvent>, cmds: &Receiver<String>) -> String {
    let mut buf = [0u8; 512];
    let mut line = Vec::<u8>::new();
    let mut queue = std::collections::VecDeque::<String>::new();
    let mut last_cmd = Instant::now() - CMD_GAP;
    loop {
        match port.read(&mut buf) {
            Ok(0) => {}
            Ok(n) => {
                for &b in &buf[..n] {
                    match b {
                        b'\n' | b'\r' => {
                            if !line.is_empty() {
                                let s = String::from_utf8_lossy(&line).into_owned();
                                line.clear();
                                if ev.send(LinkEvent::Line(s)).is_err() {
                                    return "closed".into();
                                }
                            }
                        }
                        _ if line.len() < 512 => line.push(b),
                        _ => {}
                    }
                }
            }
            Err(e) if e.kind() == std::io::ErrorKind::TimedOut => {}
            Err(e) => return e.to_string(),
        }
        loop {
            match cmds.try_recv() {
                Ok(c) => queue.push_back(c),
                Err(TryRecvError::Empty) => break,
                Err(TryRecvError::Disconnected) => return "closed".into(),
            }
        }
        if last_cmd.elapsed() >= CMD_GAP {
            if let Some(c) = queue.pop_front() {
                if let Err(e) = port.write_all(format!("{c}\r").as_bytes()) {
                    return e.to_string();
                }
                last_cmd = Instant::now();
            }
        }
    }
}
