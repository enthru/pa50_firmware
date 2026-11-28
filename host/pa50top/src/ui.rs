//! Drawing. Everything here is a pure function of `App`.

use crate::app::{App, LogKind, Modal, Tab, SETTINGS};
use crate::proto::{self, LPF_NAMES};
use ratatui::prelude::*;
use ratatui::symbols::Marker;
use ratatui::widgets::*;

const ACCENT: Color = Color::Cyan;
const FWD: Color = Color::LightGreen;
const REV: Color = Color::LightMagenta;
const DIM: Color = Color::DarkGray;
const CURVE_COLORS: [Color; 4] = [Color::LightCyan, Color::LightGreen, Color::LightYellow, Color::LightMagenta];

fn block(title: &str) -> Block<'_> {
    Block::bordered()
        .border_type(BorderType::Rounded)
        .border_style(Style::new().fg(DIM))
        .title(Span::styled(format!(" {title} "), Style::new().fg(ACCENT).bold()))
}

fn fmt_opt(v: Option<f64>, prec: usize) -> String {
    v.map_or("--".into(), |v| format!("{v:.prec$}"))
}

pub fn draw(f: &mut Frame, app: &App) {
    let alert = app.tele_fresh() && app.tele.as_ref().is_some_and(|t| t.err != 0);
    let [header, tabs, alert_area, body, footer] = Layout::vertical([
        Constraint::Length(1),
        Constraint::Length(1),
        Constraint::Length(alert as u16),
        Constraint::Min(0),
        Constraint::Length(1),
    ])
    .areas(f.area());

    draw_header(f, app, header);
    draw_tabs(f, app, tabs);
    if alert {
        let t = app.tele.as_ref().unwrap();
        let text = format!(" PROTECTION TRIPPED: {}   — R to reset ", proto::err_names(t.err).join(", "));
        f.render_widget(Paragraph::new(text).style(Style::new().bg(Color::Red).fg(Color::White).bold()), alert_area);
    }
    match app.tab {
        Tab::Dashboard => draw_dashboard(f, app, body),
        Tab::Settings => draw_settings(f, app, body),
        Tab::Calibration => draw_calibration(f, app, body),
        Tab::Faults => draw_faults(f, app, body),
        Tab::Console => draw_console(f, app, body),
    }
    draw_footer(f, app, footer);

    if app.in_bias() {
        draw_bias(f);
    }
    match &app.modal {
        Modal::None => {}
        Modal::Help => draw_help(f),
        Modal::Confirm { title, text, .. } => {
            let mut lines: Vec<Line> = text.iter().map(|t| Line::from(t.as_str())).collect();
            lines.push(Line::default());
            lines.push(Line::from(vec![
                Span::styled(" y / Enter ", Style::new().bg(Color::Green).fg(Color::Black)),
                Span::raw(" confirm    "),
                Span::styled(" any other key ", Style::new().bg(DIM).fg(Color::White)),
                Span::raw(" cancel"),
            ]));
            popup(f, title, lines, 66);
        }
        Modal::Prompt { title, hint, input, error, .. } => {
            let mut lines = vec![Line::from(hint.as_str()).fg(Color::Gray), Line::default()];
            lines.push(Line::from(vec![
                Span::raw(" > "),
                Span::styled(input.as_str(), Style::new().fg(Color::White).bold()),
                Span::styled("█", Style::new().fg(ACCENT)),
            ]));
            if let Some(e) = error {
                lines.push(Line::from(format!(" {e}")).fg(Color::Red));
            }
            lines.push(Line::default());
            lines.push(Line::from(" Enter — send    Esc — cancel").fg(DIM));
            popup(f, title, lines, 66);
        }
    }
}

fn popup(f: &mut Frame, title: &str, lines: Vec<Line>, width: u16) {
    let area = f.area();
    let w = width.min(area.width.saturating_sub(2));
    let inner_w = w.saturating_sub(4).max(1) as usize;
    let h: u16 = lines.iter().map(|l| (l.width().max(1).div_ceil(inner_w)) as u16).sum::<u16>() + 2;
    let r = Rect::new(area.x + (area.width - w) / 2, area.y + area.height.saturating_sub(h) / 2, w, h.min(area.height));
    f.render_widget(Clear, r);
    f.render_widget(
        Paragraph::new(lines).wrap(Wrap { trim: false }).block(block(title).border_style(Style::new().fg(ACCENT)).padding(Padding::horizontal(1))),
        r,
    );
}

fn draw_header(f: &mut Frame, app: &App, area: Rect) {
    let (dot, col) = if !app.connected {
        ("○", Color::Red)
    } else if app.tele_fresh() {
        ("●", Color::Green)
    } else {
        ("●", Color::Yellow)
    };
    let mut spans = vec![
        Span::styled(" pa50top ", Style::new().bg(ACCENT).fg(Color::Black).bold()),
        Span::styled(if app.demo { " DEMO " } else { "" }, Style::new().bg(Color::Yellow).fg(Color::Black).bold()),
        Span::raw(" "),
        Span::styled(dot, Style::new().fg(col)),
        Span::raw(" "),
        Span::styled(app.port.as_str(), Style::new().fg(if app.connected { Color::White } else { Color::Red })),
    ];
    if let Some(v) = &app.fw {
        spans.push(Span::styled(format!("  fw {v}"), Style::new().fg(DIM)));
    }
    if app.connected && !app.tele_fresh() {
        spans.push(Span::styled("  waiting for telemetry…", Style::new().fg(Color::Yellow)));
    }
    if let Some(t) = &app.tele {
        let up = t.ms / 1000;
        spans.push(Span::styled(
            format!("  board up {}:{:02}:{:02}", up / 3600, up / 60 % 60, up % 60),
            Style::new().fg(DIM),
        ));
    }
    f.render_widget(Paragraph::new(Line::from(spans)), area);
}

fn draw_tabs(f: &mut Frame, app: &App, area: Rect) {
    let titles = Tab::ALL.iter().enumerate().map(|(i, t)| format!("{} {}", i + 1, t.title()));
    let idx = Tab::ALL.iter().position(|t| *t == app.tab).unwrap();
    f.render_widget(
        Tabs::new(titles)
            .select(idx)
            .style(Style::new().fg(Color::Gray))
            .highlight_style(Style::new().fg(Color::Black).bg(ACCENT).bold())
            .divider(Span::styled("│", Style::new().fg(DIM))),
        area,
    );
}

fn draw_footer(f: &mut Frame, app: &App, area: Rect) {
    let keys: &[(&str, &str)] = match app.tab {
        Tab::Dashboard => &[("Tab", "tabs"), ("+/-", "window"), ("Space", "pause"), ("R", "reset"), ("M", "meter"), ("B", "bias"), ("?", "help"), ("q", "quit")],
        Tab::Settings => &[("↑↓", "select"), ("←→", "change"), ("Enter", "apply"), ("Bksp", "undo"), ("D", "defaults"), ("g", "reload"), ("q", "quit")],
        Tab::Calibration => &[("m", "meter"), ("a", "add point"), ("c/C", "clear"), ("v", "vref"), ("s", "vsup"), ("w", "save"), ("D", "defaults"), ("g", "reload")],
        Tab::Faults => &[("↑↓", "select"), ("g", "reload"), ("x", "clear log"), ("R", "reset"), ("q", "quit")],
        Tab::Console => &[("Enter", "send"), ("↑↓", "history"), ("PgUp/PgDn", "scroll"), ("Esc", "clear"), ("Tab", "tabs"), ("^C", "quit")],
    };
    let mut spans = Vec::new();
    for (k, d) in keys {
        spans.push(Span::styled(format!(" {k} "), Style::new().fg(Color::Black).bg(Color::Gray)));
        spans.push(Span::styled(format!(" {d} "), Style::new().fg(Color::Gray)));
    }
    let [left, right] = Layout::horizontal([Constraint::Min(0), Constraint::Percentage(40)]).areas(area);
    f.render_widget(Paragraph::new(Line::from(spans)), left);
    if let Some((msg, _, bad)) = &app.status {
        let st = if *bad { Style::new().fg(Color::Red).bold() } else { Style::new().fg(Color::Green) };
        f.render_widget(Paragraph::new(Span::styled(msg.as_str(), st)).alignment(Alignment::Right), right);
    }
}

// ---- Dashboard ---------------------------------------------------------------

fn setting_f64(app: &App, key: &str, default: f64) -> f64 {
    app.board_value(key).and_then(|v| v.parse().ok()).unwrap_or(default)
}

fn state_color(st: &str) -> Color {
    match st {
        "TX" => Color::Red,
        "HANG" | "MEASURE" | "LPF_SETTLE" => Color::Yellow,
        "BIAS" => Color::LightRed,
        "RX" => Color::Green,
        _ => Color::Magenta,
    }
}

fn draw_dashboard(f: &mut Frame, app: &App, area: Rect) {
    let [tiles, charts1, charts2, bottom] = Layout::vertical([
        Constraint::Length(5),
        Constraint::Fill(3),
        Constraint::Fill(2),
        Constraint::Length(8),
    ])
    .areas(area);
    draw_tiles(f, app, tiles);

    let end = app.view_end();
    let from = end - app.window_s();
    let pwr_limit = setting_f64(app, "pwr_limit", 60.0);
    let swr_limit = setting_f64(app, "swr_limit", 2.5);

    let [c1, c2] = Layout::horizontal([Constraint::Fill(3), Constraint::Fill(2)]).areas(charts1);
    let fwd = app.hist.p.window(from, end);
    let rev = app.hist.pr.window(from, end);
    let peak = app.hist.p.max_in(from, end).unwrap_or(0.0);
    let pmax = (pwr_limit * 1.1).max(peak * 1.1).max(10.0);
    let title = format!("Power, W · peak {peak:.1}");
    time_chart(f, c1, app, &title, &[("fwd", FWD, &fwd), ("refl", REV, &rev)], [0.0, pmax], Some((pwr_limit, "limit")), 1);

    let swr = app.hist.swr.window(from, end);
    let smax = swr.iter().map(|p| p.1).fold(swr_limit + 0.5, f64::max).min(10.0);
    time_chart(f, c2, app, "SWR", &[("", Color::LightYellow, &swr)], [1.0, smax], Some((swr_limit, "limit")), 2);

    let [c3, c4, c5] = Layout::horizontal([Constraint::Fill(1), Constraint::Fill(1), Constraint::Fill(1)]).areas(charts2);
    let t = app.hist.t.window(from, end);
    let (tmin, tmax) = minmax(&t, 20.0, 45.0);
    let tb = [tmin.min(25.0).floor() - 1.0, (tmax + 3.0).max(45.0).min(90.0).ceil()];
    let tlim = if tb[1] >= 70.0 { Some((70.0, "trip")) } else if tb[1] >= 60.0 { Some((60.0, "warn")) } else { None };
    time_chart(f, c3, app, "Heatsink, °C", &[("", Color::LightRed, &t)], tb, tlim, 1);

    let v = app.hist.v.window(from, end);
    let (vmin, vmax) = minmax(&v, 13.0, 14.0);
    let vb = [(vmin - 0.3).min(12.5).max(0.0), (vmax + 0.3).max(14.5)];
    time_chart(f, c4, app, "Supply, V", &[("", Color::LightBlue, &v)], vb, None, 2);

    let vf = app.hist.vf.window(from, end);
    let vr = app.hist.vr.window(from, end);
    let (_, dmax) = minmax(&vf, 0.0, 500.0);
    time_chart(f, c5, app, "Detectors, mV", &[("Vf", FWD, &vf), ("Vr", REV, &vr)], [0.0, (dmax * 1.1).max(500.0)], None, 0);

    let [ev, info] = Layout::horizontal([Constraint::Fill(3), Constraint::Length(34)]).areas(bottom);
    draw_events(f, app, ev);
    draw_info(f, app, info);
}

fn minmax(pts: &[(f64, f64)], dmin: f64, dmax: f64) -> (f64, f64) {
    if pts.is_empty() {
        return (dmin, dmax);
    }
    pts.iter().fold((f64::MAX, f64::MIN), |(a, b), p| (a.min(p.1), b.max(p.1)))
}

#[allow(clippy::too_many_arguments)]
fn time_chart(
    f: &mut Frame,
    area: Rect,
    app: &App,
    title: &str,
    series: &[(&str, Color, &Vec<(f64, f64)>)],
    ybounds: [f64; 2],
    limit: Option<(f64, &str)>,
    prec: usize,
) {
    let w = app.window_s();
    let limit_pts = limit.map(|(v, _)| vec![(-w, v), (0.0, v)]);
    // Title: name, then the latest value of each series in its colour.
    let mut t = vec![Span::styled(format!(" {title} "), Style::new().fg(ACCENT).bold())];
    for (name, c, d) in series {
        let last = d.last().map_or("--".into(), |p| format!("{:.prec$}", p.1));
        let name = if name.is_empty() { String::new() } else { format!("{name} ") };
        t.push(Span::styled(format!("━ {name}{last} "), Style::new().fg(*c)));
    }
    if let Some((v, name)) = limit {
        t.push(Span::styled(format!("┄ {name} {v} "), Style::new().fg(Color::Red)));
    }
    if app.paused_at.is_some() {
        t.push(Span::styled(" PAUSED ", Style::new().bg(Color::Yellow).fg(Color::Black)));
    }
    let mut ds: Vec<Dataset> = Vec::new();
    if let Some(pts) = &limit_pts {
        ds.push(Dataset::default().marker(Marker::Braille).graph_type(GraphType::Line).style(Style::new().fg(Color::Red)).data(pts));
    }
    for (_, c, d) in series {
        ds.push(Dataset::default().marker(Marker::Braille).graph_type(GraphType::Line).style(Style::new().fg(*c)).data(d));
    }
    let mid = (ybounds[0] + ybounds[1]) / 2.0;
    let yl = |v: f64| Span::styled(format!("{v:.prec$}"), Style::new().fg(DIM));
    let xl = |s: String| Span::styled(s, Style::new().fg(DIM));
    let b = Block::bordered().border_type(BorderType::Rounded).border_style(Style::new().fg(DIM)).title(Line::from(t));
    let chart = Chart::new(ds)
        .block(b)
        .x_axis(
            Axis::default()
                .bounds([-w, 0.0])
                .labels([xl(fmt_span(w)), xl(fmt_span(w / 2.0)), xl("now".into())]),
        )
        .y_axis(Axis::default().bounds(ybounds).labels([yl(ybounds[0]), yl(mid), yl(ybounds[1])]));
    f.render_widget(chart, area);
}

fn fmt_span(s: f64) -> String {
    if s >= 60.0 { format!("-{}m", (s / 60.0).round()) } else { format!("-{}s", s.round()) }
}

fn tile(f: &mut Frame, area: Rect, title: &str, value: Line, sub: Line, ratio: Option<(f64, Color)>) {
    let b = block(title);
    let inner = b.inner(area);
    f.render_widget(b, area);
    let [v, s, g] = Layout::vertical([Constraint::Length(1), Constraint::Length(1), Constraint::Length(1)]).areas(inner);
    f.render_widget(Paragraph::new(value).alignment(Alignment::Center), v);
    f.render_widget(Paragraph::new(sub).alignment(Alignment::Center), s);
    if let Some((r, c)) = ratio {
        f.render_widget(
            LineGauge::default()
                .ratio(r.clamp(0.0, 1.0))
                .filled_style(Style::new().fg(c))
                .unfilled_style(Style::new().fg(Color::Rgb(50, 50, 50)))
                .label("")
                .filled_symbol(symbols::line::THICK_HORIZONTAL)
                .unfilled_symbol(symbols::line::THICK_HORIZONTAL),
            g,
        );
    }
}

fn draw_tiles(f: &mut Frame, app: &App, area: Rect) {
    let cols = Layout::horizontal([Constraint::Fill(1); 5]).split(area);
    let Some(t) = app.tele.as_ref() else {
        for (i, name) in ["State", "Forward power", "SWR", "Supply", "Heatsink"].iter().enumerate() {
            tile(f, cols[i], name, Line::from("--").fg(DIM), Line::from(""), None);
        }
        return;
    };
    let big = |s: String, c: Color| Line::from(Span::styled(s, Style::new().fg(c).bold()));
    let stale = !app.tele_fresh();

    // State
    let mode_col = match t.mode.as_str() { "ERR" => Color::Red, "BYP" => Color::Yellow, _ => Color::Green };
    let freq = if t.khz > 0 { format!("{:.3} MHz", t.khz as f64 / 1000.0) } else { "no RF".into() };
    tile(
        f,
        cols[0],
        "State",
        Line::from(vec![
            Span::styled(format!(" {} ", t.state), Style::new().bg(if stale { DIM } else { state_color(&t.state) }).fg(Color::Black).bold()),
            Span::raw(" "),
            Span::styled(if t.mode == "BYP" { "METER" } else { t.mode.as_str() }, Style::new().fg(mode_col).bold()),
        ]),
        Line::from(vec![Span::styled(format!("{} ", t.band), Style::new().fg(Color::White).bold()), Span::styled(freq, Style::new().fg(Color::Gray))]),
        None,
    );

    // Forward power
    let lim = setting_f64(app, "pwr_limit", 60.0);
    let pc = match t.p { Some(p) if p >= lim => Color::Red, Some(p) if p >= 0.9 * lim => Color::Yellow, _ => FWD };
    tile(
        f,
        cols[1],
        "Forward power",
        big(format!("{} W", fmt_opt(t.p, 1)), pc),
        Line::from(format!("refl {} W · limit {lim:.0} W", fmt_opt(t.pr, 1))).fg(Color::Gray),
        Some((t.p.unwrap_or(0.0) / lim, pc)),
    );

    // SWR
    let sl = setting_f64(app, "swr_limit", 2.5);
    let sc = match t.swr { Some(s) if s >= sl => Color::Red, Some(s) if s >= 1.0 + 0.7 * (sl - 1.0) => Color::Yellow, _ => Color::LightYellow };
    tile(
        f,
        cols[2],
        "SWR",
        big(fmt_opt(t.swr, 2), sc),
        Line::from(format!("Vf {} · Vr {} mV", t.vf, t.vr)).fg(Color::Gray),
        Some((t.swr.map_or(0.0, |s| (s - 1.0) / (sl - 1.0)), sc)),
    );

    // Supply: protection window 11.0..15.5 V
    let vc = if !(11.0..=15.5).contains(&t.v) { Color::Red } else if !(12.0..=15.0).contains(&t.v) { Color::Yellow } else { Color::LightBlue };
    tile(
        f,
        cols[3],
        "Supply",
        big(format!("{:.2} V", t.v), vc),
        Line::from("window 11.0 – 15.5 V").fg(Color::Gray),
        Some(((t.v - 11.0) / 4.5, vc)),
    );

    // Temperature: warn 60 °C, fan 40/35
    let tc = match t.t { None => Color::Red, Some(x) if x >= 60.0 => Color::Red, Some(x) if x >= 50.0 => Color::Yellow, _ => Color::LightRed };
    let fan = if t.fan { Span::styled("fan ON", Style::new().fg(ACCENT).bold()) } else { Span::styled("fan off", Style::new().fg(DIM)) };
    tile(
        f,
        cols[4],
        "Heatsink",
        big(format!("{} °C", fmt_opt(t.t, 1)), tc),
        Line::from(vec![fan, Span::styled(" · warn 60 · trip 70", Style::new().fg(Color::Gray))]),
        Some((t.t.unwrap_or(0.0) / 80.0, tc)),
    );
}

fn log_style(k: LogKind) -> Style {
    match k {
        LogKind::Alert => Style::new().fg(Color::LightRed),
        LogKind::Event => Style::new().fg(Color::Gray),
        LogKind::Reply => Style::new().fg(Color::White),
        LogKind::Sent => Style::new().fg(ACCENT),
        LogKind::Link => Style::new().fg(Color::Yellow),
    }
}

fn hms(s: f64) -> String {
    let s = s as u64;
    format!("{:02}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60)
}

fn log_lines(app: &App, n: usize, skip_back: usize, events_only: bool) -> Vec<Line<'_>> {
    let mut v: Vec<Line> = app
        .log
        .iter()
        .rev()
        .filter(|l| !events_only || l.kind != LogKind::Sent)
        .skip(skip_back)
        .take(n)
        .map(|l| {
            Line::from(vec![
                Span::styled(format!("{} ", hms(l.at)), Style::new().fg(DIM)),
                Span::styled(l.text.as_str(), log_style(l.kind)),
            ])
        })
        .collect();
    v.reverse();
    v
}

fn draw_events(f: &mut Frame, app: &App, area: Rect) {
    let n = area.height.saturating_sub(2) as usize;
    f.render_widget(Paragraph::new(log_lines(app, n, 0, true)).block(block("Events")), area);
}

fn draw_info(f: &mut Frame, app: &App, area: Rect) {
    let mut lines = Vec::new();
    let kv = |k: &str, v: String, c: Color| {
        Line::from(vec![Span::styled(format!("{k:<11}"), Style::new().fg(Color::Gray)), Span::styled(v, Style::new().fg(c))])
    };
    match &app.last_tx {
        Some(tx) => {
            lines.push(kv("Last TX", format!("{} W", tx.pmax.trim_end_matches('W')), FWD));
            lines.push(kv("  SWR", tx.swr.clone(), Color::LightYellow));
            lines.push(kv("  ago", hms(app.now_s() - tx.at), Color::White));
        }
        None => lines.push(kv("Last TX", "—".into(), DIM)),
    }
    lines.push(kv("TX count", app.tx_count.to_string(), Color::White));
    let lpf = app.current_lpf().map_or("--".to_string(), |l| LPF_NAMES[l].to_string());
    lines.push(kv("LPF", lpf, Color::White));
    lines.push(kv("Window", fmt_span(app.window_s()).trim_start_matches('-').to_string(), Color::White));
    f.render_widget(Paragraph::new(lines).block(block("Session")), area);
}

// ---- Settings ----------------------------------------------------------------

fn setting_help(key: &str) -> &'static str {
    match key {
        "band" => "AUTO selects the LPF from the input frequency. A fixed band uses its LPF always; TX on a frequency outside that band trips BAND_MISMATCH. On the amplifier a double click switches bands.",
        "pwr_limit" => "Forward power protection threshold. A warning sounds from 90 % of the limit.",
        "swr_limit" => "SWR protection threshold. Active only on LPFs with a calibrated power curve.",
        "tx_timeout" => "Maximum continuous transmission. On expiry the amplifier goes to bypass and trips TX_TIMEOUT.",
        "hang" => "How long the amplifier stays in TX after the carrier/PTT disappears (avoids relay chatter in CW/SSB).",
        "peak" => "Peak hold of the power reading on the display: off, 1..3 s, or until the end of the transmission.",
        "saver" => "Snow screensaver after this many idle minutes. Any TX or fault ends it.",
        "brightness" => "OLED contrast, 1..4.",
        "sound" => "Buzzer: off, alerts only, or all (key clicks, melody at power-up).",
        "lang" => "Language of the amplifier's own display menu.",
        _ => "",
    }
}

fn draw_settings(f: &mut Frame, app: &App, area: Rect) {
    let [left, side] = Layout::horizontal([Constraint::Fill(3), Constraint::Fill(2)]).areas(area);
    let [table_area, fixed] = Layout::vertical([Constraint::Length(SETTINGS.len() as u16 + 3), Constraint::Min(0)]).areas(left);
    let fx = |k: &str, v: &str| Line::from(vec![Span::styled(format!("{k:<22}"), Style::new().fg(Color::Gray)), Span::raw(v.to_string())]);
    f.render_widget(
        Paragraph::new(vec![
            fx("Supply window", "11.0 – 15.5 V (200 ms debounce)"),
            fx("Heatsink", "warn 60 °C, trip 70 °C, reset below 55 °C"),
            fx("Fan", "on ≥ 40 °C, off ≤ 35 °C, and 30 s after each TX"),
            fx("SWR protection", "evaluated from 5 W forward, 30 ms debounce"),
            fx("Power protection", "100 ms debounce, warning from 90 % of the limit"),
            fx("LPF check", "2 frequency windows, 150 ms after TX start"),
        ])
        .block(block("Fixed thresholds (firmware)")),
        fixed,
    );
    let rows = SETTINGS.iter().enumerate().map(|(i, d)| {
        let board = app.board_value(d.key).unwrap_or_else(|| "?".into());
        let shown = app.shown_idx(i).map(|x| d.values[x]).unwrap_or("?");
        let changed = app.pending[i].is_some();
        let opts: Vec<Span> = d
            .values
            .iter()
            .enumerate()
            .flat_map(|(j, v)| {
                let sel = app.shown_idx(i) == Some(j);
                let st = if sel { Style::new().fg(Color::Black).bg(if changed { Color::Yellow } else { ACCENT }) } else { Style::new().fg(DIM) };
                [Span::styled(format!(" {v} "), st), Span::raw("")]
            })
            .collect();
        Row::new(vec![
            Cell::from(d.label),
            Cell::from(Span::styled(board, Style::new().fg(Color::White))),
            Cell::from(Span::styled(
                if changed { format!("→ {shown}") } else { String::new() },
                Style::new().fg(Color::Yellow).bold(),
            )),
            Cell::from(Line::from(opts)),
        ])
    });
    let mut state = TableState::default().with_selected(Some(app.settings_sel));
    let title = if app.settings.is_empty() { "Settings (not read yet — g)" } else { "Settings (stored in the amplifier's EEPROM)" };
    f.render_stateful_widget(
        Table::new(rows, [Constraint::Length(17), Constraint::Length(7), Constraint::Length(8), Constraint::Min(10)])
            .header(Row::new(["Setting", "Now", "New", "Values"]).style(Style::new().fg(ACCENT).bold()))
            .row_highlight_style(Style::new().bg(Color::Rgb(40, 40, 60)))
            .highlight_symbol("▶ ")
            .block(block(title)),
        table_area,
        &mut state,
    );
    let d = &SETTINGS[app.settings_sel];
    let mut lines = vec![
        Line::from(Span::styled(d.label, Style::new().fg(Color::White).bold())),
        Line::from(Span::styled(format!("set {} <value>   {}", d.key, d.unit), Style::new().fg(DIM))),
        Line::default(),
        Line::from(setting_help(d.key)),
        Line::default(),
    ];
    if !app.idle() {
        lines.push(Line::from("The board is transmitting: changes are accepted in RX only.").fg(Color::Yellow));
    }
    lines.push(Line::from("←/→ pick a value, Enter writes it to the amplifier.").fg(Color::Gray));
    f.render_widget(Paragraph::new(lines).wrap(Wrap { trim: true }).block(block("About")), side);
}

// ---- Calibration -------------------------------------------------------------

fn draw_calibration(f: &mut Frame, app: &App, area: Rect) {
    let [left, right] = Layout::horizontal([Constraint::Length(46), Constraint::Min(0)]).areas(area);
    let [live, refs, steps] = Layout::vertical([Constraint::Length(9), Constraint::Length(5), Constraint::Min(0)]).areas(left);

    let kv = |k: &str, v: String, c: Color| {
        Line::from(vec![Span::styled(format!("{k:<15}"), Style::new().fg(Color::Gray)), Span::styled(v, Style::new().fg(c).bold())])
    };
    let mut l = Vec::new();
    if let Some(t) = &app.tele {
        let meter = t.mode == "BYP";
        l.push(kv("Mode", if meter { "POWER METER (bypass)".into() } else { format!("{} — m for meter", t.mode) }, if meter { Color::Yellow } else { Color::White }));
        l.push(kv("State", t.state.clone(), state_color(&t.state)));
        let lpf = app.current_lpf().map_or("--".into(), |i| LPF_NAMES[i].to_string());
        l.push(kv("Band / LPF", format!("{} / {lpf}", t.band), Color::White));
        l.push(kv("Frequency", if t.khz > 0 { format!("{} kHz", t.khz) } else { "no RF".into() }, Color::White));
        l.push(kv("Vf / Vr", format!("{} / {} mV", t.vf, t.vr), FWD));
        l.push(kv("Power (curve)", format!("{} W", fmt_opt(t.p, 1)), FWD));
        l.push(kv("Supply", format!("{:.2} V", t.v), Color::LightBlue));
    } else {
        l.push(Line::from("no telemetry").fg(DIM));
    }
    f.render_widget(Paragraph::new(l).block(block("Live")), live);

    let r = match &app.cal {
        Some(c) => vec![kv("vref (+5 V)", format!("{} mV", c.vref_mv), Color::White), kv("Supply divider", format!("{:.3}", c.vsup_div), Color::White), Line::from("v / s to set from a multimeter").fg(DIM)],
        None => vec![Line::from("not read yet — g").fg(DIM)],
    };
    f.render_widget(Paragraph::new(r).block(block("References")), refs);

    let st = |k: &str, t: &str| Line::from(vec![Span::styled(format!("{k:>3} "), Style::new().fg(ACCENT).bold()), Span::raw(t.to_string())]);
    let steps_l = vec![
        st("1.", "m — meter mode (bypass): the trans-"),
        st("", "ceiver sets the power, protections off."),
        st("2.", "On a band of the wanted LPF send a"),
        st("", "steady carrier, read a reference meter."),
        st("3.", "a — enter that power. 3–5 points per"),
        st("", "LPF, e.g. 5, 15, 30, 50 W."),
        st("4.", "Repeat for the other LPFs."),
        st("5.", "w — save to EEPROM, m — back to amp."),
        Line::default(),
        Line::from("vref first (changes every voltage), then vsup.").fg(DIM),
    ];
    f.render_widget(Paragraph::new(steps_l).wrap(Wrap { trim: false }).block(block("Power calibration")), steps);

    let [tbl, chart] = Layout::vertical([Constraint::Length(8), Constraint::Min(0)]).areas(right);
    let cur = app.current_lpf();
    let rows = (0..4).map(|i| {
        let pts = &app.curves[i];
        let txt = if pts.is_empty() {
            Span::styled("uncalibrated — SWR/power protection inactive", Style::new().fg(Color::Red))
        } else {
            Span::raw(pts.iter().map(|(mv, w)| format!("{mv}mV={w:.1}W")).collect::<Vec<_>>().join("  "))
        };
        let mark = if cur == Some(i) { "◀ now" } else { "" };
        Row::new(vec![
            Cell::from(Span::styled(LPF_NAMES[i], Style::new().fg(CURVE_COLORS[i]).bold())),
            Cell::from(format!("{}/8", pts.len())),
            Cell::from(Span::styled(mark, Style::new().fg(Color::Yellow).bold())),
            Cell::from(txt),
        ])
    });
    f.render_widget(
        Table::new(rows, [Constraint::Length(7), Constraint::Length(4), Constraint::Length(6), Constraint::Min(0)])
            .header(Row::new(["LPF", "pts", "", "points (detector mV = W)"]).style(Style::new().fg(ACCENT).bold()))
            .block(block(if app.cal_loaded { "Curves" } else { "Curves (not read yet — g)" })),
        tbl,
    );

    // Curves: power vs detector voltage, plus the live operating point.
    let data: Vec<Vec<(f64, f64)>> = app.curves.iter().map(|c| c.iter().map(|(mv, w)| (*mv as f64, *w)).collect()).collect();
    let live_pt: Vec<(f64, f64)> = app.tele.iter().filter_map(|t| t.p.map(|p| (t.vf as f64, p))).filter(|p| p.0 > 0.0).collect();
    let xmax = data.iter().flatten().map(|p| p.0).chain(live_pt.iter().map(|p| p.0)).fold(1000.0, f64::max) * 1.1;
    let ymax = data.iter().flatten().map(|p| p.1).chain(live_pt.iter().map(|p| p.1)).fold(10.0, f64::max) * 1.1;
    let mut ds: Vec<Dataset> = data
        .iter()
        .enumerate()
        .filter(|(_, d)| !d.is_empty())
        .map(|(i, d)| Dataset::default().name(LPF_NAMES[i]).marker(Marker::Braille).graph_type(GraphType::Line).style(Style::new().fg(CURVE_COLORS[i])).data(d))
        .collect();
    if !live_pt.is_empty() {
        ds.push(Dataset::default().name("live").marker(Marker::Block).graph_type(GraphType::Scatter).style(Style::new().fg(Color::White)).data(&live_pt));
    }
    let lab = |v: f64| Span::styled(format!("{v:.0}"), Style::new().fg(DIM));
    f.render_widget(
        Chart::new(ds)
            .block(block("Power vs forward detector voltage"))
            .x_axis(Axis::default().title("mV").bounds([0.0, xmax]).labels([lab(0.0), lab(xmax / 2.0), lab(xmax)]))
            .y_axis(Axis::default().title("W").bounds([0.0, ymax]).labels([lab(0.0), lab(ymax / 2.0), lab(ymax)]))
            .legend_position(Some(LegendPosition::TopLeft))
            .hidden_legend_constraints((Constraint::Ratio(1, 1), Constraint::Ratio(1, 1))),
        chart,
    );
}

// ---- Faults ------------------------------------------------------------------

fn cause_help(c: &str) -> &'static str {
    match c {
        "OVERTEMP" => "heatsink ≥ 70 °C; can be reset below 55 °C",
        "TEMP_SENSOR" => "DS18B20 not answering (3 reads in a row)",
        "SUPPLY_LOW" => "supply below 11.0 V",
        "SUPPLY_HIGH" => "supply above 15.5 V",
        "SWR" => "SWR above the menu limit (from 5 W forward)",
        "OVERPOWER" => "forward power above the menu limit",
        "BAND_MISMATCH" => "input frequency does not match the selected LPF",
        "TX_TIMEOUT" => "continuous TX longer than the menu TX timeout",
        _ => "",
    }
}

fn draw_faults(f: &mut Frame, app: &App, area: Rect) {
    let h = (app.faults.len().max(1) as u16 + 3).min(area.height);
    let [tbl, help] = Layout::vertical([Constraint::Length(h), Constraint::Min(0)]).areas(area);
    let rows = app.faults.iter().map(|x| {
        Row::new(vec![
            Cell::from(x.n.to_string()),
            Cell::from(Span::styled(x.causes.join(" "), Style::new().fg(Color::LightRed).bold())),
            Cell::from(format!("{} W", fmt_opt(x.p, 1))),
            Cell::from(fmt_opt(x.swr, 2)),
            Cell::from(format!("{} kHz", x.khz)),
            Cell::from(format!("{} °C", fmt_opt(x.t, 1))),
        ])
    });
    let title = if !app.faults_loaded {
        "Fault log (not read yet — g)".to_string()
    } else if app.faults.is_empty() {
        "Fault log — no faults".to_string()
    } else {
        format!("Fault log — {} entries, newest first (EEPROM, max 8)", app.faults.len())
    };
    let mut state = TableState::default().with_selected((!app.faults.is_empty()).then_some(app.fault_sel));
    f.render_stateful_widget(
        Table::new(rows, [Constraint::Length(3), Constraint::Min(20), Constraint::Length(10), Constraint::Length(6), Constraint::Length(11), Constraint::Length(9)])
            .header(Row::new(["#", "Cause", "Fwd power", "SWR", "Frequency", "Heatsink"]).style(Style::new().fg(ACCENT).bold()))
            .row_highlight_style(Style::new().bg(Color::Rgb(40, 40, 60)))
            .highlight_symbol("▶ ")
            .block(block(&title)),
        tbl,
        &mut state,
    );
    let mut lines: Vec<Line> = proto::ERR_BITS
        .iter()
        .map(|(bit, name)| {
            let sel = app.faults.get(app.fault_sel).is_some_and(|x| x.causes.iter().any(|c| c == name));
            let st = if sel { Style::new().fg(Color::LightRed).bold() } else { Style::new().fg(Color::Gray) };
            Line::from(vec![
                Span::styled(format!("{bit:02X} {name:<14}"), st),
                Span::styled(cause_help(name), Style::new().fg(if sel { Color::White } else { DIM })),
            ])
        })
        .collect();
    lines.push(Line::default());
    lines.push(Line::from("Values are a snapshot at the moment of the trip. R clears a tripped protection.").fg(DIM));
    f.render_widget(Paragraph::new(lines).block(block("Causes")), help);
}

// ---- Console -----------------------------------------------------------------

fn draw_console(f: &mut Frame, app: &App, area: Rect) {
    let [log, input] = Layout::vertical([Constraint::Min(0), Constraint::Length(3)]).areas(area);
    let n = log.height.saturating_sub(2) as usize;
    let title = if app.console_scroll > 0 { format!("UART log (scrolled back {} — End)", app.console_scroll) } else { "UART log (telemetry hidden)".into() };
    f.render_widget(Paragraph::new(log_lines(app, n, app.console_scroll, false)).block(block(&title)), log);
    f.render_widget(
        Paragraph::new(Line::from(vec![
            Span::styled("> ", Style::new().fg(ACCENT).bold()),
            Span::raw(app.input.as_str()),
            Span::styled("█", Style::new().fg(ACCENT)),
        ]))
        .block(block("Command (help for the list)")),
        input,
    );
}

// ---- Overlays ----------------------------------------------------------------

fn draw_bias(f: &mut Frame) {
    let lines = vec![
        Line::from("TX without RF — DUMMY LOAD!").bold(),
        Line::from("Read the idle current on the supply ammeter"),
        Line::from("and turn the bias trimmer. Max 60 s."),
        Line::default(),
        Line::from("Press any key to exit bias mode.").fg(Color::Yellow),
    ];
    let area = f.area();
    let r = Rect::new(area.x + area.width.saturating_sub(52) / 2, area.y + area.height.saturating_sub(7) / 2, 52.min(area.width), 7.min(area.height));
    f.render_widget(Clear, r);
    f.render_widget(
        Paragraph::new(lines).alignment(Alignment::Center).block(
            Block::bordered().border_type(BorderType::Thick).border_style(Style::new().fg(Color::LightRed)).title(" BIAS MODE ".bold()),
        ),
        r,
    );
}

fn draw_help(f: &mut Frame) {
    let k = |k: &str, d: &str| Line::from(vec![Span::styled(format!("{k:<14}"), Style::new().fg(ACCENT).bold()), Span::raw(d.to_string())]);
    let lines = vec![
        k("Tab / 1–5 / F1–F5", "switch tab"),
        k("+ / -", "chart time window"),
        k("Space", "pause charts (dashboard)"),
        k("R", "reset tripped protection"),
        k("M", "power meter mode on/off"),
        k("B", "bias adjust mode (dummy load!)"),
        k("q / Esc / ^C", "quit"),
        Line::default(),
        Line::from("Settings and calibration are written only in RX.").fg(DIM),
        Line::from("Opening the port resets the board (DTR) — expected.").fg(DIM),
        Line::default(),
        Line::from("any key closes").fg(DIM),
    ];
    popup(f, "Keys", lines, 60);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::App;
    use crate::link::Link;
    use ratatui::backend::TestBackend;
    use ratatui::crossterm::event::{KeyCode, KeyEvent, KeyModifiers};

    fn dump(app: &App, w: u16, h: u16) -> String {
        let mut t = Terminal::new(TestBackend::new(w, h)).unwrap();
        t.draw(|f| draw(f, app)).unwrap();
        let buf = t.backend().buffer().clone();
        let mut s = String::new();
        for y in 0..h {
            for x in 0..w {
                s.push_str(buf[(x, y)].symbol());
            }
            s.push('\n');
        }
        s
    }

    fn key(app: &mut App, c: KeyCode) {
        app.on_key(KeyEvent::new(c, KeyModifiers::NONE));
    }

    fn run_for(app: &mut App, ms: u64) {
        let t0 = std::time::Instant::now();
        while t0.elapsed().as_millis() < ms as u128 {
            app.tick();
            std::thread::sleep(std::time::Duration::from_millis(20));
        }
    }

    /// Settings, calibration and fault log round trips through the simulator.
    #[test]
    fn demo_roundtrip() {
        let mut app = App::new(Link::demo(), true, 200);
        run_for(&mut app, 1500);
        assert!(app.tele_fresh(), "telemetry requested on connect");
        assert_eq!(app.board_value("pwr_limit").as_deref(), Some("60"));
        assert_eq!(app.curves[3].len(), 0);
        assert_eq!(app.faults.len(), 1);

        key(&mut app, KeyCode::Char('2'));
        key(&mut app, KeyCode::Down); // Power limit
        key(&mut app, KeyCode::Left); // 60 -> 50
        while !app.idle() { run_for(&mut app, 50); }
        key(&mut app, KeyCode::Enter);
        run_for(&mut app, 600);
        assert_eq!(app.board_value("pwr_limit").as_deref(), Some("50"));
        assert!(app.pending.iter().all(Option::is_none));

        key(&mut app, KeyCode::Char('3'));
        let total = |a: &App| a.curves.iter().map(Vec::len).sum::<usize>();
        let n = total(&app);
        key(&mut app, KeyCode::Char('a'));
        for c in "abc".chars() { key(&mut app, KeyCode::Char(c)); } // ignored
        for c in "25.5".chars() { key(&mut app, KeyCode::Char(c)); }
        key(&mut app, KeyCode::Enter);
        run_for(&mut app, 800);
        assert_eq!(total(&app), n + 1);

        app.send("trip");
        run_for(&mut app, 800);
        assert_eq!(app.faults.len(), 2);
        assert_eq!(app.faults[0].causes, vec!["SWR"]);
        key(&mut app, KeyCode::Char('R'));
        run_for(&mut app, 600);
        assert_eq!(app.tele.as_ref().unwrap().err, 0);
    }

    /// Real board on the default port: `cargo test hw_probe -- --ignored --nocapture`.
    #[test]
    #[ignore]
    fn hw_probe() {
        let mut app = App::new(Link::serial(None), false, 250);
        run_for(&mut app, 7000);
        for l in app.log.iter() {
            println!("LOG {}", l.text);
        }
        println!("{}", dump(&app, 150, 42));
        key(&mut app, KeyCode::Char('3'));
        println!("{}", dump(&app, 150, 30));
        assert!(app.tele_fresh());
        assert!(!app.settings.is_empty());
        assert!(app.cal_loaded && app.faults_loaded);
    }

    /// Runs the UI against the simulator and prints every tab:
    /// `cargo test screens -- --ignored --nocapture`.
    #[test]
    #[ignore]
    fn screens() {
        let mut app = App::new(Link::demo(), true, 200);
        let t0 = std::time::Instant::now();
        while t0.elapsed().as_secs() < 12 {
            app.tick();
            std::thread::sleep(std::time::Duration::from_millis(50));
        }
        let (w, h) = (150, 42);
        for i in 0..5 {
            println!("{}", dump(&app, w, h));
            app.on_key(KeyEvent::new(KeyCode::Tab, KeyModifiers::NONE));
            std::thread::sleep(std::time::Duration::from_millis(300));
            app.tick();
            let _ = i;
        }
        app.on_key(KeyEvent::new(KeyCode::Char('3'), KeyModifiers::NONE));
        app.on_key(KeyEvent::new(KeyCode::Char('a'), KeyModifiers::NONE));
        println!("{}", dump(&app, 100, 30));
    }
}
