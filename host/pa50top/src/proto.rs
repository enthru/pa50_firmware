//! Parsing of the firmware's UART text output (see README, "UART").
//!
//! The board prints several kinds of lines; each parser recognises its own
//! kind and returns `None` otherwise, so `classify` can try them in turn.

/// One `TM ...` telemetry line. Fields the firmware prints as `--` are `None`.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct Telemetry {
    pub ms: u64,
    pub state: String,
    pub mode: String,
    pub band: String,
    pub khz: u32,
    pub p: Option<f64>,
    pub pr: Option<f64>,
    pub swr: Option<f64>,
    pub vf: u32,
    pub vr: u32,
    pub v: f64,
    pub t: Option<f64>,
    pub fan: bool,
    pub err: u8,
}

/// Protection bits of `err` (src/protect.h), in display order.
pub const ERR_BITS: [(u8, &str); 8] = [
    (0x01, "OVERTEMP"),
    (0x02, "TEMP_SENSOR"),
    (0x04, "SUPPLY_LOW"),
    (0x08, "SUPPLY_HIGH"),
    (0x10, "SWR"),
    (0x20, "OVERPOWER"),
    (0x40, "BAND_MISMATCH"),
    (0x80, "TX_TIMEOUT"),
];

pub fn err_names(err: u8) -> Vec<&'static str> {
    ERR_BITS.iter().filter(|(b, _)| err & b != 0).map(|(_, n)| *n).collect()
}

/// Splits `k=v k=v ...` into pairs (tokens without `=` are skipped).
fn pairs(s: &str) -> impl Iterator<Item = (&str, &str)> {
    s.split_whitespace().filter_map(|t| t.split_once('='))
}

fn opt_f64(v: &str) -> Option<f64> {
    if v == "--" { None } else { v.parse().ok() }
}

pub fn parse_telemetry(line: &str) -> Option<Telemetry> {
    let rest = line.strip_prefix("TM ")?;
    let mut t = Telemetry::default();
    let mut seen = 0;
    for (k, v) in pairs(rest) {
        seen += 1;
        match k {
            "ms" => t.ms = v.parse().ok()?,
            "st" => t.state = v.to_string(),
            "mode" => t.mode = v.to_string(),
            "band" => t.band = v.to_string(),
            "khz" => t.khz = v.parse().ok()?,
            "p" => t.p = opt_f64(v),
            "pr" => t.pr = opt_f64(v),
            "swr" => t.swr = opt_f64(v),
            "vf" => t.vf = v.parse().ok()?,
            "vr" => t.vr = v.parse().ok()?,
            "v" => t.v = v.parse().ok()?,
            "t" => t.t = opt_f64(v),
            "fan" => t.fan = v == "1",
            "err" => t.err = u8::from_str_radix(v, 16).ok()?,
            _ => seen -= 1,
        }
    }
    (seen >= 10).then_some(t)
}

/// The `get` line: `band=auto tx_timeout=5 ... lang=en`, kept as ordered pairs.
pub fn parse_settings(line: &str) -> Option<Vec<(String, String)>> {
    if !line.starts_with("band=") || !line.contains("tx_timeout=") {
        return None;
    }
    Some(pairs(line).map(|(k, v)| (k.to_string(), v.to_string())).collect())
}

/// The four LPF curve names as printed by `cal` (index = LPF - 1).
pub const LPF_NAMES: [&str; 4] = ["15-10m", "30-17m", "60-40m", "80m"];

/// LPF curve index used for a band (src/band.c table).
pub fn band_lpf(band: &str) -> Option<usize> {
    match band.trim_end_matches('m') {
        "15" | "12" | "10" => Some(0),
        "30" | "20" | "17" => Some(1),
        "60" | "40" => Some(2),
        "160" | "80" => Some(3),
        _ => None,
    }
}

#[derive(Debug, Clone, Default, PartialEq)]
pub struct CalHeader {
    pub vref_mv: u32,
    pub vsup_div: f64,
}

/// `vref=4997mV vsup_div=4.890`
pub fn parse_cal_header(line: &str) -> Option<CalHeader> {
    let mut h = CalHeader::default();
    let mut n = 0;
    for (k, v) in pairs(line) {
        match k {
            "vref" => { h.vref_mv = v.trim_end_matches("mV").parse().ok()?; n += 1; }
            "vsup_div" => { h.vsup_div = v.parse().ok()?; n += 1; }
            _ => {}
        }
    }
    (n == 2).then_some(h)
}

/// `30-17m: 410mV=5.0W 1290mV=30.0W` or `80m: uncalibrated` -> (index, points mV/W).
pub fn parse_cal_curve(line: &str) -> Option<(usize, Vec<(u32, f64)>)> {
    let (name, rest) = line.split_once(':')?;
    let idx = LPF_NAMES.iter().position(|n| *n == name.trim())?;
    let mut pts = Vec::new();
    for tok in rest.split_whitespace() {
        if tok == "uncalibrated" {
            continue;
        }
        let (mv, w) = tok.split_once("mV=")?;
        pts.push((mv.parse().ok()?, w.strip_suffix('W')?.parse().ok()?));
    }
    Some((idx, pts))
}

#[derive(Debug, Clone, Default, PartialEq)]
pub struct Fault {
    pub n: u32,
    pub causes: Vec<String>,
    pub p: Option<f64>,
    pub swr: Option<f64>,
    pub khz: u32,
    pub t: Option<f64>,
}

/// `1: SWR OVERPOWER P=45.2W SWR=2.60 f=14074kHz T=34.5`
pub fn parse_fault(line: &str) -> Option<Fault> {
    let (n, rest) = line.split_once(':')?;
    let mut f = Fault { n: n.trim().parse().ok()?, ..Default::default() };
    let mut have_p = false;
    for tok in rest.split_whitespace() {
        match tok.split_once('=') {
            Some(("P", v)) => { f.p = opt_f64(v.trim_end_matches('W')); have_p = true; }
            Some(("SWR", v)) => f.swr = opt_f64(v),
            Some(("f", v)) => f.khz = v.trim_end_matches("kHz").parse().ok()?,
            Some(("T", v)) => f.t = opt_f64(v),
            Some(_) => return None,
            None => f.causes.push(tok.to_string()),
        }
    }
    have_p.then_some(f)
}

/// Everything the board can print, as recognised by `classify`.
#[derive(Debug, Clone, PartialEq)]
pub enum Msg {
    Tele(Telemetry),
    Settings(Vec<(String, String)>),
    CalHeader(CalHeader),
    CalCurve(usize, Vec<(u32, f64)>),
    Fault(Fault),
    NoFaults,
    /// `Micro PA50 fw X by enthru...` — banner after reset or `ver` reply.
    Version(String),
    /// Anything else: events, command replies, warnings.
    Text(String),
}

pub fn classify(line: &str) -> Msg {
    if let Some(t) = parse_telemetry(line) {
        return Msg::Tele(t);
    }
    if let Some(s) = parse_settings(line) {
        return Msg::Settings(s);
    }
    if let Some(h) = parse_cal_header(line) {
        return Msg::CalHeader(h);
    }
    if let Some((i, p)) = parse_cal_curve(line) {
        return Msg::CalCurve(i, p);
    }
    if let Some(f) = parse_fault(line) {
        return Msg::Fault(f);
    }
    if line == "no faults" {
        return Msg::NoFaults;
    }
    if let Some(r) = line.strip_prefix("Micro PA50 fw ") {
        let v = r.split_whitespace().next().unwrap_or("").to_string();
        return Msg::Version(v);
    }
    Msg::Text(line.to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn telemetry() {
        let t = parse_telemetry("TM ms=123456 st=TX mode=AMP band=20m khz=14074 p=29.3 pr=0.4 swr=1.12 vf=1612 vr=230 v=13.82 t=34.4 fan=1 err=00").unwrap();
        assert_eq!(t.state, "TX");
        assert_eq!(t.khz, 14074);
        assert_eq!(t.p, Some(29.3));
        assert_eq!(t.swr, Some(1.12));
        assert!(t.fan);
        assert_eq!(t.err, 0);
        let t = parse_telemetry("TM ms=1 st=RX mode=ERR band=-- khz=0 p=-- pr=-- swr=-- vf=0 vr=0 v=13.80 t=-- fan=0 err=A0").unwrap();
        assert_eq!(t.p, None);
        assert_eq!(t.t, None);
        assert_eq!(err_names(t.err), vec!["OVERPOWER", "TX_TIMEOUT"]);
        assert!(parse_telemetry("TM garbage").is_none());
    }

    #[test]
    fn settings() {
        let s = parse_settings("band=auto tx_timeout=5 saver=5 hang=300 peak=off pwr_limit=60 swr_limit=2.5 brightness=3 sound=all lang=en").unwrap();
        assert_eq!(s.len(), 10);
        assert_eq!(s[6], ("swr_limit".into(), "2.5".into()));
    }

    #[test]
    fn calibration() {
        assert_eq!(parse_cal_header("vref=4997mV vsup_div=4.890"), Some(CalHeader { vref_mv: 4997, vsup_div: 4.89 }));
        assert_eq!(parse_cal_curve("80m: uncalibrated"), Some((3, vec![])));
        assert_eq!(parse_cal_curve("30-17m: 410mV=5.0W 1290mV=30.0W"), Some((1, vec![(410, 5.0), (1290, 30.0)])));
        assert_eq!(band_lpf("160"), Some(3));
        assert_eq!(band_lpf("12m"), Some(0));
    }

    #[test]
    fn faults() {
        let f = parse_fault("1: SWR OVERPOWER P=45.2W SWR=-- f=14074kHz T=34.5").unwrap();
        assert_eq!(f.causes, vec!["SWR", "OVERPOWER"]);
        assert_eq!(f.swr, None);
        assert_eq!(f.khz, 14074);
        assert!(matches!(classify("15-10m: uncalibrated"), Msg::CalCurve(0, _)));
        assert!(matches!(classify("[12.345] RX -> TX  f=14074kHz Vf=900mV band=20m"), Msg::Text(_)));
        assert_eq!(classify("Micro PA50 fw 1.2 by enthru. Type help."), Msg::Version("1.2".into()));
    }
}
