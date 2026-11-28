//! Application state and key handling (drawing is in ui.rs).

use crate::link::{Link, LinkEvent};
use crate::proto::{self, CalHeader, Fault, Msg, Telemetry};
use ratatui::crossterm::event::{KeyCode, KeyEvent, KeyModifiers, MouseButton, MouseEvent, MouseEventKind};
use ratatui::layout::{Position, Rect};
use std::cell::RefCell;
use std::collections::VecDeque;
use std::time::{Duration, Instant};

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Tab {
    Dashboard,
    Settings,
    Calibration,
    Faults,
    Console,
}

impl Tab {
    pub const ALL: [Tab; 5] = [Tab::Dashboard, Tab::Settings, Tab::Calibration, Tab::Faults, Tab::Console];
    pub fn title(self) -> &'static str {
        match self {
            Tab::Dashboard => "Dashboard",
            Tab::Settings => "Settings",
            Tab::Calibration => "Calibration",
            Tab::Faults => "Fault log",
            Tab::Console => "Console",
        }
    }
    fn index(self) -> usize {
        Tab::ALL.iter().position(|t| *t == self).unwrap()
    }
}

/// One menu setting: `set` key, label, allowed values (README, "Settings").
pub struct SettingDef {
    pub key: &'static str,
    pub label: &'static str,
    pub values: &'static [&'static str],
    pub unit: &'static str,
}

pub const SETTINGS: [SettingDef; 10] = [
    SettingDef { key: "band", label: "Band", values: &["auto", "160", "80m", "60m", "40m", "30m", "20m", "17m", "15m", "12m", "10m"], unit: "" },
    SettingDef { key: "pwr_limit", label: "Power limit", values: &["50", "60"], unit: "W" },
    SettingDef { key: "swr_limit", label: "SWR limit", values: &["1.5", "2.0", "2.5"], unit: "" },
    SettingDef { key: "tx_timeout", label: "TX timeout", values: &["0", "1", "2", "3", "5", "10"], unit: "min (0 = off)" },
    SettingDef { key: "hang", label: "Hang time", values: &["0", "100", "200", "300", "500", "750", "1000", "1500", "2000", "3000"], unit: "ms" },
    SettingDef { key: "peak", label: "Peak hold", values: &["off", "1", "2", "3", "tx"], unit: "s / until TX end" },
    SettingDef { key: "saver", label: "Screensaver", values: &["0", "1", "3", "5", "10"], unit: "min (0 = off)" },
    SettingDef { key: "brightness", label: "Brightness", values: &["1", "2", "3", "4"], unit: "" },
    SettingDef { key: "sound", label: "Sound", values: &["off", "alerts", "all"], unit: "" },
    SettingDef { key: "lang", label: "Display language", values: &["en", "ru"], unit: "" },
];

/// Normalises a value as printed by `get` to the form used in SETTINGS.
fn norm_value(key: &str, v: &str) -> String {
    match key {
        "swr_limit" if !v.contains('.') => format!("{v}.0"),
        "swr_limit" => {
            let f: f64 = v.parse().unwrap_or(0.0);
            format!("{f:.1}")
        }
        _ => v.to_string(),
    }
}

/// A time series: (seconds since start, value).
#[derive(Default)]
pub struct Series {
    pub pts: VecDeque<(f64, f64)>,
}

/// Keep at most this much history, s.
const HISTORY_S: f64 = 3600.0;

impl Series {
    fn push(&mut self, t: f64, v: Option<f64>) {
        if let Some(v) = v {
            self.pts.push_back((t, v));
        }
        while self.pts.front().is_some_and(|p| p.0 < t - HISTORY_S) {
            self.pts.pop_front();
        }
    }
    /// Points within [from, to] shifted so that `to` is 0.
    pub fn window(&self, from: f64, to: f64) -> Vec<(f64, f64)> {
        self.pts.iter().filter(|p| p.0 >= from && p.0 <= to).map(|p| (p.0 - to, p.1)).collect()
    }
    pub fn max_in(&self, from: f64, to: f64) -> Option<f64> {
        self.pts.iter().filter(|p| p.0 >= from && p.0 <= to).map(|p| p.1).reduce(f64::max)
    }
}

#[derive(Default)]
pub struct History {
    pub p: Series,
    pub pr: Series,
    pub swr: Series,
    pub v: Series,
    pub t: Series,
    pub vf: Series,
    pub vr: Series,
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum LogKind {
    Event,
    Alert,
    Reply,
    Sent,
    Link,
}

pub struct LogLine {
    pub at: f64,
    pub kind: LogKind,
    pub text: String,
}

pub enum PromptKind {
    CalPower,
    CalVref,
    CalVsup,
}

pub enum Modal {
    None,
    Prompt { kind: PromptKind, title: String, hint: String, input: String, error: Option<String> },
    Confirm { title: String, text: Vec<String>, cmds: Vec<String> },
    Help,
}

/// Last completed transmission (from the `TX -> ...  Pmax=` event).
pub struct LastTx {
    pub at: f64,
    pub pmax: String,
    pub swr: String,
}

/// Calibration tab actions: hotkey, label. Also a selectable list.
pub const CAL_ACTIONS: [(char, &str); 9] = [
    ('m', "Meter mode on / off"),
    ('a', "Add point: carrier power…"),
    ('c', "Clear curve of this LPF"),
    ('C', "Clear ALL curves"),
    ('v', "Set vref (+5 V)…"),
    ('s', "Set supply voltage…"),
    ('w', "Save to EEPROM"),
    ('D', "Load nominal values"),
    ('g', "Re-read from the board"),
];

/// Screen areas from the last frame, for mouse clicks (filled by ui.rs).
#[derive(Default)]
pub struct Hits {
    /// Tab titles: x range on the tab bar row.
    pub tabs: Vec<(u16, u16)>,
    pub tabs_y: u16,
    /// Settings: y of the first row; value chips as (row, x0, x1, value index).
    pub settings_y: u16,
    pub setting_chips: Vec<(usize, u16, u16, usize)>,
    pub settings_area: Rect,
    /// Calibration actions: y of the first item.
    pub cal_actions: Rect,
    pub faults_area: Rect,
    pub console_area: Rect,
}

/// Settings changed with ←/→ are written this long after the last change.
const SETTING_APPLY_DELAY: Duration = Duration::from_millis(700);

pub const WINDOWS_S: [f64; 6] = [30.0, 60.0, 120.0, 300.0, 600.0, 1800.0];

pub struct App {
    link: Link,
    pub demo: bool,
    pub start: Instant,
    pub quit: bool,
    pub tab: Tab,
    pub modal: Modal,

    pub port: String,
    pub connected: bool,
    pub fw: Option<String>,
    init_due: Option<Instant>,
    pub tele_ms: u32,

    pub tele: Option<Telemetry>,
    pub tele_at: Option<Instant>,
    pub hist: History,
    pub window_idx: usize,
    pub paused_at: Option<f64>,
    pub last_tx: Option<LastTx>,
    pub tx_count: u32,

    pub settings: Vec<(String, String)>,
    pub settings_sel: usize,
    /// Selected value index per SETTINGS entry (may differ from the board until Enter).
    pub pending: [Option<usize>; 10],

    pub cal: Option<CalHeader>,
    pub curves: [Vec<(u32, f64)>; 4],
    pub cal_loaded: bool,

    pub faults: Vec<Fault>,
    faults_building: bool,
    pub faults_loaded: bool,
    pub fault_sel: usize,

    pub log: VecDeque<LogLine>,
    pub console_scroll: usize,
    pub input: String,
    /// Console: keys go to the command line (otherwise hotkeys work).
    pub input_mode: bool,
    pending_at: Option<Instant>,
    pub cal_sel: usize,
    pub hits: RefCell<Hits>,
    history: Vec<String>,
    history_pos: usize,

    pub status: Option<(String, Instant, bool)>,
}

const LOG_MAX: usize = 5000;
/// No telemetry for this long — ask for it again (the board may have been reset).
const TELE_STALE: Duration = Duration::from_secs(3);
/// After connect: wait for the banner, at most this long, before sending init commands.
const INIT_WAIT: Duration = Duration::from_millis(2500);

impl App {
    pub fn new(link: Link, demo: bool, tele_ms: u32) -> App {
        App {
            link,
            demo,
            start: Instant::now(),
            quit: false,
            tab: Tab::Dashboard,
            modal: Modal::None,
            port: "connecting…".into(),
            connected: false,
            fw: None,
            init_due: None,
            tele_ms,
            tele: None,
            tele_at: None,
            hist: History::default(),
            window_idx: 1,
            paused_at: None,
            last_tx: None,
            tx_count: 0,
            settings: Vec::new(),
            settings_sel: 0,
            pending: [None; 10],
            cal: None,
            curves: Default::default(),
            cal_loaded: false,
            faults: Vec::new(),
            faults_building: false,
            faults_loaded: false,
            fault_sel: 0,
            log: VecDeque::new(),
            console_scroll: 0,
            input: String::new(),
            input_mode: false,
            pending_at: None,
            cal_sel: 0,
            hits: RefCell::new(Hits::default()),
            history: Vec::new(),
            history_pos: 0,
            status: None,
        }
    }

    pub fn now_s(&self) -> f64 {
        self.start.elapsed().as_secs_f64()
    }

    /// Right edge of the charts: now, or the moment of pausing.
    pub fn view_end(&self) -> f64 {
        self.paused_at.unwrap_or_else(|| self.now_s())
    }

    pub fn window_s(&self) -> f64 {
        WINDOWS_S[self.window_idx]
    }

    pub fn tele_fresh(&self) -> bool {
        self.tele_at.is_some_and(|t| t.elapsed() < TELE_STALE)
    }

    pub fn in_bias(&self) -> bool {
        self.tele_fresh() && self.tele.as_ref().is_some_and(|t| t.state == "BIAS")
    }

    /// Idle = RX without a TX request: the board accepts EEPROM writes only then.
    pub fn idle(&self) -> bool {
        self.tele.as_ref().is_none_or(|t| t.state == "RX" || t.state == "NO_BAND" || t.state == "INHIBIT")
    }

    pub fn current_lpf(&self) -> Option<usize> {
        self.tele.as_ref().and_then(|t| proto::band_lpf(&t.band))
    }

    fn flash(&mut self, msg: impl Into<String>, bad: bool) {
        self.status = Some((msg.into(), Instant::now(), bad));
    }

    fn add_log(&mut self, kind: LogKind, text: impl Into<String>) {
        let at = self.now_s();
        self.log.push_back(LogLine { at, kind, text: text.into() });
        if self.log.len() > LOG_MAX {
            self.log.pop_front();
        }
        if self.console_scroll > 0 {
            self.console_scroll += 1; // keep the view still while scrolled back
        }
    }

    pub fn send(&mut self, cmd: impl Into<String>) {
        let cmd = cmd.into();
        if cmd != "s" && !cmd.starts_with("tele") {
            self.add_log(LogKind::Sent, format!("> {cmd}"));
        }
        self.link.send(cmd);
    }

    fn init_commands(&mut self) {
        self.init_due = None;
        self.tele_at = Some(Instant::now()); // grace period before the "stale" re-request
        let ms = self.tele_ms;
        self.send(format!("tele {ms}"));
        self.send("ver");
        self.send("get");
        self.send("cal");
        self.send("log");
    }

    /// Called every frame: drain the link, periodic housekeeping.
    pub fn tick(&mut self) {
        while let Ok(ev) = self.link.events.try_recv() {
            match ev {
                LinkEvent::Connected(p) => {
                    self.add_log(LogKind::Link, format!("connected: {p}"));
                    self.port = p;
                    self.connected = true;
                    self.init_due = Some(Instant::now() + INIT_WAIT);
                }
                LinkEvent::Disconnected(why) => {
                    if self.connected || self.port != why {
                        self.add_log(LogKind::Link, format!("disconnected: {why}"));
                    }
                    self.connected = false;
                    self.port = why;
                }
                LinkEvent::Line(l) => self.on_line(&l),
            }
        }
        if self.init_due.is_some_and(|t| Instant::now() >= t) {
            self.init_commands();
        }
        // Telemetry stopped (board reset by a brown-out, someone typed `tele off`...): ask again.
        if self.connected && self.init_due.is_none() && !self.tele_fresh() {
            if self.tele_at.is_none_or(|t| t.elapsed() > TELE_STALE * 2) {
                let ms = self.tele_ms;
                self.send(format!("tele {ms}"));
                self.tele_at = Some(Instant::now() - TELE_STALE);
            }
        }
        if self.pending_at.is_some_and(|t| t.elapsed() >= SETTING_APPLY_DELAY) && self.idle() {
            self.apply_pending();
        }
        if self.status.as_ref().is_some_and(|s| s.1.elapsed() > Duration::from_secs(6)) {
            self.status = None;
        }
    }

    fn on_line(&mut self, line: &str) {
        let msg = proto::classify(line);
        if !matches!(msg, Msg::Fault(_)) {
            self.faults_building = false;
        }
        match msg {
            Msg::Tele(t) => {
                let now = self.now_s();
                let h = &mut self.hist;
                h.p.push(now, t.p);
                h.pr.push(now, t.pr);
                h.swr.push(now, t.swr);
                h.v.push(now, Some(t.v));
                h.t.push(now, t.t);
                h.vf.push(now, Some(t.vf as f64));
                h.vr.push(now, Some(t.vr as f64));
                let new_err = t.err & !self.tele.as_ref().map_or(0, |o| o.err);
                if new_err != 0 {
                    self.flash(format!("PROTECTION: {}", proto::err_names(new_err).join(" ")), true);
                }
                self.tele = Some(t);
                self.tele_at = Some(Instant::now());
            }
            Msg::Settings(s) => {
                self.settings = s;
                self.pending = [None; 10];
            }
            Msg::CalHeader(h) => {
                self.cal = Some(h);
                self.cal_loaded = true;
            }
            Msg::CalCurve(i, pts) => self.curves[i] = pts,
            Msg::Fault(f) => {
                if f.n == 1 || !self.faults_building {
                    self.faults.clear();
                }
                self.faults_building = true;
                self.faults_loaded = true;
                self.faults.push(f);
                self.fault_sel = self.fault_sel.min(self.faults.len() - 1);
            }
            Msg::NoFaults => {
                self.faults.clear();
                self.faults_loaded = true;
                self.fault_sel = 0;
            }
            Msg::Version(v) => {
                self.fw = Some(v);
                self.add_log(LogKind::Event, line.to_string());
                // Banner after a reset: the board forgot `tele`, re-init.
                if line.contains("Type help") {
                    self.init_due = Some(Instant::now() + Duration::from_millis(300));
                }
            }
            Msg::Text(t) => self.on_text(t),
        }
    }

    fn on_text(&mut self, t: String) {
        let lower = t.to_lowercase();
        let alert = lower.contains("protection:") || lower.starts_with("warning") || lower.starts_with("busy")
            || lower.starts_with("rejected") || lower.starts_with("bad value") || lower.starts_with("unknown")
            || lower.starts_with("usage") || lower.contains("refused") || lower.starts_with("cannot");
        let event = t.starts_with('[');
        if let Some(rest) = t.split_once("TX -> ").map(|x| x.1) {
            if let Some(pm) = rest.split_whitespace().find_map(|w| w.strip_prefix("Pmax=")) {
                let swr = rest.split_whitespace().find_map(|w| w.strip_prefix("SWR=")).unwrap_or("--");
                self.last_tx = Some(LastTx { at: self.now_s(), pmax: pm.to_string(), swr: swr.to_string() });
                self.tx_count += 1;
            }
        }
        if lower.contains("protection:") {
            self.send("log");
        }
        if !event {
            // A reply to a command: show it in the status bar too.
            self.flash(t.clone(), alert);
            // Calibration changed on the board — re-read it.
            let l = lower.as_str();
            if l.ends_with("added, cal save to keep") || l == "curve cleared" || l == "all curves cleared"
                || l == "vref set" || l == "supply divider set" || l.starts_with("defaults loaded")
            {
                self.send("cal");
            }
            if l == "log cleared" {
                self.send("log");
            }
        }
        let kind = if alert { LogKind::Alert } else if event { LogKind::Event } else { LogKind::Reply };
        self.add_log(kind, t);
    }

    // ---- Settings helpers ----

    pub fn board_value(&self, key: &str) -> Option<String> {
        self.settings.iter().find(|(k, _)| k == key).map(|(k, v)| norm_value(k, v))
    }

    /// Index of the value shown for SETTINGS[i]: pending, else the board's.
    pub fn shown_idx(&self, i: usize) -> Option<usize> {
        self.pending[i].or_else(|| {
            let d = &SETTINGS[i];
            let v = self.board_value(d.key)?;
            d.values.iter().position(|x| *x == v || x.trim_end_matches('m') == v.trim_end_matches('m'))
        })
    }

    fn cycle_setting(&mut self, dir: i32) {
        let i = self.settings_sel;
        let n = SETTINGS[i].values.len() as i32;
        let cur = self.shown_idx(i).unwrap_or(0) as i32;
        self.pick_setting(i, (cur + dir).rem_euclid(n) as usize);
    }

    /// Chooses a value; it is written after a short pause (or at once with Enter).
    pub fn pick_setting(&mut self, i: usize, idx: usize) {
        self.settings_sel = i;
        let board = self.board_value(SETTINGS[i].key);
        let same = board.is_some_and(|b| {
            let v = SETTINGS[i].values[idx];
            v == b || v.trim_end_matches('m') == b.trim_end_matches('m')
        });
        self.pending[i] = if same { None } else { Some(idx) };
        self.pending_at = self.pending.iter().any(Option::is_some).then(Instant::now);
    }

    /// Writes every changed setting (when the board is idle).
    fn apply_pending(&mut self) {
        self.pending_at = None;
        if !self.idle() {
            self.flash("board is transmitting: settings are written in RX only", true);
            return;
        }
        for i in 0..SETTINGS.len() {
            if let Some(idx) = self.pending[i].take() {
                let d = &SETTINGS[i];
                let v = d.values[idx].trim_end_matches('m');
                self.send(format!("set {} {v}", d.key));
            }
        }
    }

    pub fn pending_waiting(&self) -> bool {
        self.pending_at.is_some()
    }

    // ---- Keys ----

    pub fn on_key(&mut self, k: KeyEvent) {
        let ctrl = k.modifiers.contains(KeyModifiers::CONTROL);
        if ctrl && matches!(k.code, KeyCode::Char('c') | KeyCode::Char('q')) {
            self.quit = true;
            return;
        }
        // In bias mode any input ends it on the board.
        if self.in_bias() {
            self.send("");
            self.flash("bias mode: exit requested", false);
            return;
        }
        match &mut self.modal {
            Modal::None => {}
            Modal::Help => {
                self.modal = Modal::None;
                return;
            }
            Modal::Confirm { cmds, .. } => {
                match k.code {
                    KeyCode::Char('y') | KeyCode::Char('Y') | KeyCode::Enter => {
                        let cmds = std::mem::take(cmds);
                        self.modal = Modal::None;
                        for c in cmds {
                            self.send(c);
                        }
                    }
                    _ => self.modal = Modal::None,
                }
                return;
            }
            Modal::Prompt { input, error, .. } => {
                match k.code {
                    KeyCode::Esc => self.modal = Modal::None,
                    KeyCode::Enter => self.submit_prompt(),
                    KeyCode::Backspace => {
                        input.pop();
                        *error = None;
                    }
                    KeyCode::Char(c) if c.is_ascii_digit() || c == '.' => {
                        if input.len() < 8 {
                            input.push(c);
                        }
                        *error = None;
                    }
                    _ => {}
                }
                return;
            }
        }

        // Console command line: everything is text until Esc / Enter.
        if self.tab == Tab::Console && self.input_mode {
            return self.console_input_key(k);
        }
        match k.code {
            KeyCode::Tab => return self.set_tab((self.tab.index() + 1) % Tab::ALL.len()),
            KeyCode::BackTab => return self.set_tab((self.tab.index() + Tab::ALL.len() - 1) % Tab::ALL.len()),
            KeyCode::F(n @ 1..=5) => return self.set_tab(n as usize - 1),
            KeyCode::Char(c @ '1'..='5') => return self.set_tab(c as usize - '1' as usize),
            KeyCode::Char('q') => {
                self.quit = true;
                return;
            }
            KeyCode::Char(':') => {
                self.tab = Tab::Console;
                self.input_mode = true;
                return;
            }
            KeyCode::Char('?') => {
                self.modal = Modal::Help;
                return;
            }
            KeyCode::Char('R') => {
                self.send("reset");
                return;
            }
            KeyCode::Char('M') => {
                self.toggle_meter();
                return;
            }
            KeyCode::Char('B') => {
                self.ask_bias();
                return;
            }
            KeyCode::Char('+') | KeyCode::Char('=') => {
                self.window_idx = (self.window_idx + 1).min(WINDOWS_S.len() - 1);
                return;
            }
            KeyCode::Char('-') | KeyCode::Char('_') => {
                self.window_idx = self.window_idx.saturating_sub(1);
                return;
            }
            KeyCode::Char(' ') if self.tab == Tab::Dashboard => {
                self.paused_at = match self.paused_at {
                    Some(_) => None,
                    None => Some(self.now_s()),
                };
                return;
            }
            _ => {}
        }
        match self.tab {
            Tab::Settings => self.settings_key(k),
            Tab::Calibration => self.cal_key(k),
            Tab::Faults => self.faults_key(k),
            Tab::Console => self.console_key(k),
            Tab::Dashboard => {}
        }
    }

    fn ask_bias(&mut self) {
        self.modal = Modal::Confirm {
            title: "Bias adjust mode".into(),
            text: vec![
                "TX WITHOUT RF for up to 60 s: the stage is biased, relays in TX.".into(),
                "A DUMMY LOAD must be connected. Read the idle current on the".into(),
                "supply ammeter and turn the bias trimmer.".into(),
                String::new(),
                "Any key in this program ends the mode.".into(),
            ],
            cmds: vec!["bias".into()],
        };
    }

    pub fn on_mouse(&mut self, m: MouseEvent) {
        let pos = Position::new(m.column, m.row);
        match m.kind {
            MouseEventKind::Down(MouseButton::Left) => {}
            MouseEventKind::ScrollUp | MouseEventKind::ScrollDown => {
                let up = m.kind == MouseEventKind::ScrollUp;
                match self.tab {
                    Tab::Console => {
                        self.console_scroll = if up {
                            (self.console_scroll + 3).min(self.log.len().saturating_sub(1))
                        } else {
                            self.console_scroll.saturating_sub(3)
                        }
                    }
                    Tab::Dashboard => {
                        self.window_idx = if up { self.window_idx.saturating_sub(1) } else { (self.window_idx + 1).min(WINDOWS_S.len() - 1) }
                    }
                    Tab::Settings => {
                        self.settings_sel = if up { self.settings_sel.saturating_sub(1) } else { (self.settings_sel + 1).min(SETTINGS.len() - 1) }
                    }
                    _ => {}
                }
                return;
            }
            _ => return,
        }
        if self.in_bias() {
            self.send("");
            return;
        }
        if !matches!(self.modal, Modal::None) {
            if matches!(self.modal, Modal::Help) {
                self.modal = Modal::None;
            }
            return;
        }
        let h = self.hits.borrow();
        if m.row == h.tabs_y {
            if let Some(i) = h.tabs.iter().position(|(a, b)| m.column >= *a && m.column < *b) {
                drop(h);
                return self.set_tab(i);
            }
            return;
        }
        match self.tab {
            Tab::Settings => {
                if let Some(&(row, _, _, idx)) = h.setting_chips.iter().find(|(r, a, b, _)| m.row == h.settings_y + *r as u16 && m.column >= *a && m.column < *b) {
                    drop(h);
                    self.pick_setting(row, idx);
                } else if h.settings_area.contains(pos) && m.row >= h.settings_y && ((m.row - h.settings_y) as usize) < SETTINGS.len() {
                    let r = (m.row - h.settings_y) as usize;
                    drop(h);
                    self.settings_sel = r;
                }
            }
            Tab::Calibration => {
                let a = h.cal_actions;
                if a.contains(pos) && ((m.row - a.y) as usize) < CAL_ACTIONS.len() {
                    let i = (m.row - a.y) as usize;
                    drop(h);
                    self.cal_sel = i;
                    self.cal_action(CAL_ACTIONS[i].0);
                }
            }
            Tab::Faults => {
                let a = h.faults_area;
                if a.contains(pos) && m.row >= a.y + 2 {
                    let i = (m.row - a.y - 2) as usize;
                    drop(h);
                    if i < self.faults.len() {
                        self.fault_sel = i;
                    }
                }
            }
            Tab::Console => {
                let inside = h.console_area.contains(pos);
                drop(h);
                self.input_mode = inside;
            }
            Tab::Dashboard => {}
        }
    }

    fn set_tab(&mut self, i: usize) {
        self.tab = Tab::ALL[i];
    }

    fn toggle_meter(&mut self) {
        let on = self.tele.as_ref().is_some_and(|t| t.mode == "BYP");
        self.send(if on { "meter off" } else { "meter on" });
    }

    fn settings_key(&mut self, k: KeyEvent) {
        match k.code {
            KeyCode::Up | KeyCode::Char('k') => self.settings_sel = self.settings_sel.saturating_sub(1),
            KeyCode::Down | KeyCode::Char('j') => self.settings_sel = (self.settings_sel + 1).min(SETTINGS.len() - 1),
            KeyCode::Left | KeyCode::Char('h') => self.cycle_setting(-1),
            KeyCode::Right | KeyCode::Char('l') => self.cycle_setting(1),
            KeyCode::Enter => self.apply_pending(),
            KeyCode::Backspace | KeyCode::Delete | KeyCode::Esc => {
                self.pending[self.settings_sel] = None;
                if self.pending.iter().all(Option::is_none) {
                    self.pending_at = None;
                }
            }
            KeyCode::Char('g') => self.send("get"),
            KeyCode::Char('D') => {
                self.modal = Modal::Confirm {
                    title: "Factory reset".into(),
                    text: vec!["Reset all settings to defaults?".into(), "Calibration is kept.".into()],
                    cmds: vec!["defaults".into()],
                }
            }
            _ => {}
        }
    }

    fn cal_key(&mut self, k: KeyEvent) {
        match k.code {
            KeyCode::Up | KeyCode::Char('k') => self.cal_sel = self.cal_sel.saturating_sub(1),
            KeyCode::Down | KeyCode::Char('j') => self.cal_sel = (self.cal_sel + 1).min(CAL_ACTIONS.len() - 1),
            KeyCode::Enter => self.cal_action(CAL_ACTIONS[self.cal_sel].0),
            KeyCode::Char(c) => {
                if let Some(i) = CAL_ACTIONS.iter().position(|a| a.0 == c) {
                    self.cal_sel = i;
                    self.cal_action(c);
                }
            }
            _ => {}
        }
    }

    fn cal_action(&mut self, key: char) {
        let lpf = self.current_lpf().map_or("--", |l| proto::LPF_NAMES[l]);
        match key {
            'm' => self.toggle_meter(),
            'a' => {
                self.modal = Modal::Prompt {
                    kind: PromptKind::CalPower,
                    title: format!("Add power point — LPF {lpf}"),
                    hint: "Power on the reference wattmeter, W (e.g. 12.5). Uses the carrier \
                           running now, or the last one (≥ 0.3 s)."
                        .into(),
                    input: String::new(),
                    error: None,
                }
            }
            'v' => {
                self.modal = Modal::Prompt {
                    kind: PromptKind::CalVref,
                    title: "ADC reference (+5 V)".into(),
                    hint: "Measured +5 V (AVCC) with a multimeter, mV, 4500..5500. Do this before vsup.".into(),
                    input: self.cal.as_ref().map_or(String::new(), |c| c.vref_mv.to_string()),
                    error: None,
                }
            }
            's' => {
                let cur = self.tele.as_ref().map_or(String::new(), |t| format!(" Board reads {:.2} V now.", t.v));
                self.modal = Modal::Prompt {
                    kind: PromptKind::CalVsup,
                    title: "Supply voltage divider".into(),
                    hint: format!("Measured +13.8 V supply with a multimeter, mV (e.g. 13820).{cur}"),
                    input: String::new(),
                    error: None,
                }
            }
            'c' => {
                if let Some(l) = self.current_lpf() {
                    self.modal = Modal::Confirm {
                        title: "Clear curve".into(),
                        text: vec![format!("Clear all points of LPF {} (in RAM)?", proto::LPF_NAMES[l])],
                        cmds: vec!["cal clear".into()],
                    }
                } else {
                    self.flash("no LPF selected: transmit on the band first", true);
                }
            }
            'C' => {
                self.modal = Modal::Confirm {
                    title: "Clear all curves".into(),
                    text: vec!["Clear the power curves of ALL four LPFs (in RAM)?".into()],
                    cmds: vec!["cal clear all".into()],
                }
            }
            'w' => {
                if self.idle() {
                    self.send("cal save");
                } else {
                    self.flash("save in RX only", true);
                }
            }
            'D' => {
                self.modal = Modal::Confirm {
                    title: "Calibration defaults".into(),
                    text: vec!["Load nominal calibration (in RAM; w saves to EEPROM)?".into()],
                    cmds: vec!["cal default".into()],
                }
            }
            'g' => self.send("cal"),
            _ => {}
        }
    }

    fn submit_prompt(&mut self) {
        let Modal::Prompt { kind, input, error, .. } = &mut self.modal else { return };
        let v = input.trim().to_string();
        let res: Result<String, &str> = match kind {
            PromptKind::CalPower => match v.parse::<f64>() {
                Ok(w) if w > 0.0 && w <= 100.0 && v.split('.').nth(1).is_none_or(|f| f.len() <= 1) => {
                    Ok(format!("cal pwr {v}"))
                }
                _ => Err("watts, 0.1..100 with at most one decimal"),
            },
            PromptKind::CalVref => match v.parse::<u32>() {
                Ok(mv @ 4500..=5500) => Ok(format!("cal vref {mv}")),
                _ => Err("millivolts, 4500..5500"),
            },
            PromptKind::CalVsup => match v.parse::<u32>() {
                Ok(mv @ 8000..=18000) => Ok(format!("cal vsup {mv}")),
                _ => Err("millivolts, e.g. 13820"),
            },
        };
        match res {
            Ok(cmd) => {
                self.modal = Modal::None;
                self.send(cmd);
            }
            Err(e) => *error = Some(e.into()),
        }
    }

    fn faults_key(&mut self, k: KeyEvent) {
        match k.code {
            KeyCode::Up | KeyCode::Char('k') => self.fault_sel = self.fault_sel.saturating_sub(1),
            KeyCode::Down | KeyCode::Char('j') => {
                self.fault_sel = (self.fault_sel + 1).min(self.faults.len().saturating_sub(1))
            }
            KeyCode::Char('g') => self.send("log"),
            KeyCode::Char('x') => {
                self.modal = Modal::Confirm {
                    title: "Clear fault log".into(),
                    text: vec!["Delete all fault log entries from EEPROM?".into()],
                    cmds: vec!["log clear".into()],
                }
            }
            _ => {}
        }
    }

    /// Console without the command line: scrolling; Enter or : starts typing.
    fn console_key(&mut self, k: KeyEvent) {
        match k.code {
            KeyCode::Enter | KeyCode::Char('i') => self.input_mode = true,
            KeyCode::Up | KeyCode::Char('k') => self.console_scroll = (self.console_scroll + 1).min(self.log.len().saturating_sub(1)),
            KeyCode::Down | KeyCode::Char('j') => self.console_scroll = self.console_scroll.saturating_sub(1),
            KeyCode::PageUp => self.console_scroll = (self.console_scroll + 10).min(self.log.len().saturating_sub(1)),
            KeyCode::PageDown => self.console_scroll = self.console_scroll.saturating_sub(10),
            KeyCode::End | KeyCode::Char('G') => self.console_scroll = 0,
            _ => {}
        }
    }

    fn console_input_key(&mut self, k: KeyEvent) {
        match k.code {
            KeyCode::Esc => {
                self.input.clear();
                self.input_mode = false;
            }
            KeyCode::Tab | KeyCode::BackTab => {
                self.input_mode = false;
                self.on_key(k);
            }
            KeyCode::Enter => {
                let cmd = std::mem::take(&mut self.input);
                if cmd.trim().is_empty() {
                    self.input_mode = false;
                    return;
                }
                self.history.push(cmd.clone());
                self.history_pos = self.history.len();
                self.console_scroll = 0;
                self.send(cmd.trim().to_string());
            }
            KeyCode::Backspace => {
                self.input.pop();
            }
            KeyCode::Up => {
                if self.history_pos > 0 {
                    self.history_pos -= 1;
                    self.input = self.history[self.history_pos].clone();
                }
            }
            KeyCode::Down => {
                if self.history_pos + 1 < self.history.len() {
                    self.history_pos += 1;
                    self.input = self.history[self.history_pos].clone();
                } else {
                    self.history_pos = self.history.len();
                    self.input.clear();
                }
            }
            KeyCode::PageUp => self.console_scroll = (self.console_scroll + 10).min(self.log.len().saturating_sub(1)),
            KeyCode::PageDown => self.console_scroll = self.console_scroll.saturating_sub(10),
            KeyCode::Char(c) => {
                if self.input.len() < 31 {
                    self.input.push(c);
                }
            }
            _ => {}
        }
    }
}
