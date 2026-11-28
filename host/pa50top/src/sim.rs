//! A rough simulator of the board for `--demo`: prints the same lines as the
//! firmware (banner, telemetry, events, replies to commands). Lets the UI be
//! tried and developed without the amplifier.

use crate::link::LinkEvent;
use std::sync::mpsc::{Receiver, Sender};
use std::thread;
use std::time::{Duration, Instant};

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> f64 {
        self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        ((self.0 >> 11) as f64) / ((1u64 << 53) as f64)
    }
    fn noise(&mut self, a: f64) -> f64 {
        (self.next() - 0.5) * 2.0 * a
    }
}

const BANDS: [(&str, u32); 6] = [("80m", 3573), ("40m", 7074), ("20m", 14074), ("17m", 18100), ("15m", 21074), ("10m", 28074)];

struct Sim {
    rng: Rng,
    t0: Instant,
    tele_ms: u64,
    last_tele: Instant,
    settings: Vec<(String, String)>,
    meter: bool,
    err: u8,
    state: &'static str,
    phase_until: Instant,
    band: usize,
    temp: f64,
    p: f64,
    tx_peak: f64,
    vref: u32,
    vsup_div: f64,
    curves: [Vec<(u32, f64)>; 4],
    faults: Vec<String>,
}

impl Sim {
    fn ms(&self) -> u64 {
        self.t0.elapsed().as_millis() as u64
    }
    fn stamp(&self) -> String {
        let ms = self.ms();
        format!("[{}.{:03}] ", ms / 1000, ms % 1000)
    }
    fn get_line(&self) -> String {
        self.settings.iter().map(|(k, v)| format!("{k}={v}")).collect::<Vec<_>>().join(" ")
    }
    fn lpf(&self) -> usize {
        crate::proto::band_lpf(BANDS[self.band].0).unwrap_or(0)
    }
    fn swr(&self) -> f64 {
        1.15 + 0.08 * self.band as f64
    }
    fn tele(&mut self) -> String {
        let tx = self.state == "TX";
        let p = if tx { self.p } else { 0.0 };
        let pr = p * ((self.swr() - 1.0) / (self.swr() + 1.0)).powi(2);
        let vf = (p.sqrt() * 300.0) as u32;
        let v = 13.85 - p * 0.012 + self.rng.noise(0.02);
        let swr = if tx { format!("{:.2}", self.swr() + self.rng.noise(0.02)) } else { "--".into() };
        let mode = if self.err != 0 { "ERR" } else if self.meter { "BYP" } else { "AMP" };
        let khz = if tx { BANDS[self.band].1 } else { 0 };
        format!(
            "TM ms={} st={} mode={mode} band={} khz={khz} p={p:.1} pr={pr:.1} swr={swr} vf={vf} vr={} v={v:.2} t={:.1} fan={} err={:02X}",
            self.ms(), self.state, BANDS[self.band].0, (pr.sqrt() * 300.0) as u32, self.temp,
            if self.temp >= 38.0 || tx { 1 } else { 0 }, self.err
        )
    }
    fn step(&mut self, out: &mut Vec<String>) {
        let now = Instant::now();
        let tx = self.state == "TX";
        self.temp += if tx { 0.004 * self.p / 10.0 } else { -0.01 * (self.temp - 27.0) / 10.0 };
        if tx {
            let target = 38.0 + 6.0 * (self.band as f64 / 5.0);
            self.p += (target - self.p) * 0.3 + self.rng.noise(1.2);
            self.p = self.p.max(0.0);
            self.tx_peak = self.tx_peak.max(self.p);
        }
        if now < self.phase_until {
            return;
        }
        let st = self.stamp();
        if tx {
            out.push(format!("{st}TX -> HANG  Pmax={:.1}W SWR={:.2}", self.tx_peak, self.swr()));
            out.push(format!("{}HANG -> RX", self.stamp()));
            self.state = "RX";
            self.phase_until = now + Duration::from_millis(2000 + (self.rng.next() * 3000.0) as u64);
        } else if self.err == 0 && self.state != "BIAS" {
            if self.rng.next() < 0.3 {
                self.band = (self.rng.next() * BANDS.len() as f64) as usize % BANDS.len();
            }
            let (b, khz) = BANDS[self.band];
            out.push(format!("{st}RX -> MEASURE"));
            out.push(format!("{st}MEASURE -> TX  f={khz}kHz Vf=820mV band={b}"));
            self.state = "TX";
            self.p = 5.0;
            self.tx_peak = 0.0;
            self.phase_until = now + Duration::from_millis(1500 + (self.rng.next() * 4500.0) as u64);
        } else {
            self.phase_until = now + Duration::from_secs(1);
        }
    }
    fn command(&mut self, line: &str, out: &mut Vec<String>) {
        let mut it = line.split_whitespace();
        let cmd = it.next().unwrap_or("");
        let a1 = it.next();
        let a2 = it.next();
        if self.state == "BIAS" {
            self.state = "RX";
            out.push("bias mode off".into());
            return;
        }
        match cmd {
            "" => {}
            "help" => out.push("ver s get set defaults tele meter reset bias log cal (see README)".into()),
            "ver" => out.push("Micro PA50 fw demo by enthru".into()),
            "s" | "status" => {
                let t = self.tele();
                out.push(t);
                out.push(self.get_line());
            }
            "get" => out.push(self.get_line()),
            "set" => match (a1, a2) {
                (Some(k), Some(v)) => {
                    if let Some(e) = self.settings.iter_mut().find(|(kk, _)| kk == k) {
                        e.1 = v.to_string();
                        out.push(self.get_line());
                    } else {
                        out.push("unknown key (help)".into());
                    }
                }
                _ => out.push("usage: set <key> <value> (help)".into()),
            },
            "defaults" => {
                self.settings = default_settings();
                out.push("settings reset to defaults (calibration kept)".into());
                out.push(self.get_line());
            }
            "tele" => {
                match a1 {
                    Some("off") => self.tele_ms = 0,
                    Some("on") => self.tele_ms = 500,
                    Some(v) => self.tele_ms = v.parse().unwrap_or(500).clamp(100, 10000),
                    None => {}
                }
                out.push(if self.tele_ms > 0 { "telemetry on" } else { "telemetry off" }.into());
            }
            "meter" => {
                self.meter = match a1 { Some("on") => true, Some("off") => false, _ => !self.meter };
                out.push(if self.meter { "power meter mode: bypass, protections off" } else { "amplifier mode" }.into());
            }
            "reset" => {
                self.err = 0;
                out.push("errors cleared".into());
            }
            "bias" => {
                self.state = "BIAS";
                out.push("BIAS MODE: TX without RF, max 60 s. DUMMY LOAD! Enter exits.".into());
            }
            "log" => {
                if a1 == Some("clear") {
                    self.faults.clear();
                    out.push("log cleared".into());
                } else if self.faults.is_empty() {
                    out.push("no faults".into());
                } else {
                    for (i, f) in self.faults.iter().enumerate() {
                        out.push(format!("{}:{f}", i + 1));
                    }
                }
            }
            "trip" => {
                // Demo only: simulate an SWR trip.
                self.err |= 0x10;
                self.faults.insert(0, format!(" SWR P={:.1}W SWR=2.71 f={}kHz T={:.1}", self.p, BANDS[self.band].1, self.temp));
                self.faults.truncate(8);
                self.state = "RX";
                out.push(format!("{}protection: 0x{:02X} (status for details)", self.stamp(), self.err));
            }
            "cal" => self.cal(a1, a2, out),
            _ => out.push("unknown command, try help".into()),
        }
    }
    fn cal(&mut self, sub: Option<&str>, arg: Option<&str>, out: &mut Vec<String>) {
        match sub {
            None => {
                out.push(format!("vref={}mV vsup_div={:.3}", self.vref, self.vsup_div));
                for (i, c) in self.curves.iter().enumerate() {
                    let pts = if c.is_empty() {
                        " uncalibrated".to_string()
                    } else {
                        c.iter().map(|(mv, w)| format!(" {mv}mV={w:.1}W")).collect()
                    };
                    out.push(format!("{}:{pts}", crate::proto::LPF_NAMES[i]));
                }
            }
            Some("pwr") => match arg.and_then(|a| a.parse::<f64>().ok()) {
                Some(w) => {
                    let mv = (w.sqrt() * 300.0) as u32;
                    let l = self.lpf();
                    self.curves[l].push((mv, w));
                    self.curves[l].sort_by_key(|p| p.0);
                    out.push(format!("{}: {mv}mV = {w:.1}W (from last carrier) added, cal save to keep", crate::proto::LPF_NAMES[l]));
                }
                None => out.push("usage: cal pwr <W>, e.g. cal pwr 12.5".into()),
            },
            Some("clear") => {
                if arg == Some("all") {
                    self.curves.iter_mut().for_each(Vec::clear);
                    out.push("all curves cleared".into());
                } else {
                    let l = self.lpf();
                    self.curves[l].clear();
                    out.push("curve cleared".into());
                }
            }
            Some("vref") => match arg.and_then(|a| a.parse().ok()) {
                Some(v @ 4500..=5500) => { self.vref = v; out.push("vref set".into()); }
                _ => out.push("usage: cal vref <mV> (4500..5500)".into()),
            },
            Some("vsup") => match arg.and_then(|a| a.parse::<f64>().ok()) {
                Some(v) => { self.vsup_div = v / 2830.0; out.push("supply divider set".into()); }
                None => out.push("usage: cal vsup <mV> (measured +13.8V)".into()),
            },
            Some("save") => out.push("calibration saved".into()),
            Some("default") => { self.vref = 5000; self.vsup_div = 4.9; out.push("defaults loaded (cal save to keep)".into()); }
            _ => out.push("unknown cal command".into()),
        }
    }
    fn new() -> Sim {
        Sim {
            rng: Rng(0x5eed_1234_abcd),
            t0: Instant::now(),
            tele_ms: 0,
            last_tele: Instant::now(),
            settings: default_settings(),
            meter: false,
            err: 0,
            state: "RX",
            phase_until: Instant::now() + Duration::from_secs(2),
            band: 2,
            temp: 29.5,
            p: 0.0,
            tx_peak: 0.0,
            vref: 4997,
            vsup_div: 4.89,
            curves: [
                vec![(300, 1.0), (950, 10.0), (1650, 30.0), (2120, 50.0)],
                vec![(300, 1.0), (940, 10.0), (1640, 30.0), (2110, 50.0)],
                vec![(310, 1.0), (960, 10.0), (1660, 30.0)],
                vec![],
            ],
            faults: vec![" OVERPOWER P=61.3W SWR=1.20 f=7074kHz T=41.2".into()],
        }
    }
}

fn default_settings() -> Vec<(String, String)> {
    [("band", "auto"), ("tx_timeout", "5"), ("saver", "5"), ("hang", "300"), ("peak", "off"), ("pwr_limit", "60"),
     ("swr_limit", "2.5"), ("brightness", "3"), ("sound", "all"), ("lang", "en")]
        .iter()
        .map(|(k, v)| (k.to_string(), v.to_string()))
        .collect()
}

pub fn run(ev: Sender<LinkEvent>, cmds: Receiver<String>) {
    let mut sim = Sim::new();
    let _ = ev.send(LinkEvent::Connected("demo (simulated board)".into()));
    let mut out = vec![
        String::new(),
        "Micro PA50 fw demo by enthru. Type help.".into(),
        "[0.002] reset flags 0x01, start band 20m".into(),
        "WARNING: power not calibrated for some LPFs: SWR/power protection inactive there (cal)".into(),
    ];
    loop {
        while let Ok(c) = cmds.try_recv() {
            sim.command(&c, &mut out);
        }
        sim.step(&mut out);
        if sim.tele_ms > 0 && sim.last_tele.elapsed() >= Duration::from_millis(sim.tele_ms) {
            sim.last_tele = Instant::now();
            let t = sim.tele();
            out.push(t);
        }
        for l in out.drain(..) {
            if !l.is_empty() && ev.send(LinkEvent::Line(l)).is_err() {
                return;
            }
        }
        thread::sleep(Duration::from_millis(50));
    }
}
