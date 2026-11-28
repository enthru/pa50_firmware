//! Drawing. Everything here is a pure function of `App` (plus the click
//! areas it records in `app.hits`).

use crate::app::{App, LogKind, Modal, Tab, CAL_ACTIONS, SETTINGS};
use crate::proto::{self, LPF_NAMES};
use ratatui::prelude::*;
use ratatui::symbols::Marker;
use ratatui::widgets::*;

// ---- Palette (dark, Tokyo Night–like) ---------------------------------------

const SURFACE: Color = Color::Rgb(31, 35, 53);
const SURFACE2: Color = Color::Rgb(41, 46, 66);
const BORDER: Color = Color::Rgb(59, 66, 97);
const MUTED: Color = Color::Rgb(86, 95, 137);
const SUBTEXT: Color = Color::Rgb(160, 168, 205);
const TEXT: Color = Color::Rgb(200, 208, 245);
const DARK: Color = Color::Rgb(22, 24, 36);
const BLUE: Color = Color::Rgb(122, 162, 247);
const CYAN: Color = Color::Rgb(125, 207, 255);
const TEAL: Color = Color::Rgb(115, 218, 202);
const GREEN: Color = Color::Rgb(158, 206, 106);
const YELLOW: Color = Color::Rgb(224, 175, 104);
const ORANGE: Color = Color::Rgb(255, 158, 100);
const RED: Color = Color::Rgb(247, 118, 142);
const MAGENTA: Color = Color::Rgb(187, 154, 247);

const CURVE_COLORS: [Color; 4] = [CYAN, GREEN, YELLOW, MAGENTA];

fn rgb(c: Color) -> (f64, f64, f64) {
    match c {
        Color::Rgb(r, g, b) => (r as f64, g as f64, b as f64),
        _ => (128.0, 128.0, 128.0),
    }
}

fn mix(a: Color, b: Color, t: f64) -> Color {
    let (a, b, t) = (rgb(a), rgb(b), t.clamp(0.0, 1.0));
    let m = |x: f64, y: f64| (x + (y - x) * t).round() as u8;
    Color::Rgb(m(a.0, b.0), m(a.1, b.1), m(a.2, b.2))
}

/// A darker shade for area fills under chart lines.
fn shade(c: Color) -> Color {
    mix(DARK, c, 0.33)
}

/// Colour at `t` (0..1) along gradient stops.
fn gradient(stops: &[(f64, Color)], t: f64) -> Color {
    let t = t.clamp(0.0, 1.0);
    for w in stops.windows(2) {
        if t <= w[1].0 {
            let span = (w[1].0 - w[0].0).max(1e-9);
            return mix(w[0].1, w[1].1, (t - w[0].0) / span);
        }
    }
    stops.last().map_or(TEXT, |s| s.1)
}

fn panel(title: &str) -> Block<'_> {
    Block::bordered()
        .border_type(BorderType::Rounded)
        .border_style(Style::new().fg(BORDER))
        .title(Line::from(vec![Span::styled(format!(" {title} "), Style::new().fg(SUBTEXT).bold())]))
}

fn panel_line(title: Line<'_>) -> Block<'_> {
    Block::bordered().border_type(BorderType::Rounded).border_style(Style::new().fg(BORDER)).title(title)
}

fn keycap(k: &str) -> Span<'static> {
    Span::styled(format!(" {k} "), Style::new().fg(TEXT).bg(BORDER).bold())
}

fn pill(text: String, bg: Color) -> Span<'static> {
    Span::styled(format!(" {text} "), Style::new().fg(DARK).bg(bg).bold())
}

fn fmt_opt(v: Option<f64>, prec: usize) -> String {
    v.map_or("--".into(), |v| format!("{v:.prec$}"))
}

// ---- Big digits (3 rows) -----------------------------------------------------

fn glyph(c: char) -> [&'static str; 3] {
    match c {
        '0' => ["█▀█", "█ █", "█▄█"],
        '1' => ["▀█ ", " █ ", "▄█▄"],
        '2' => ["▀▀█", "█▀▀", "█▄▄"],
        '3' => ["▀▀█", " ▀█", "▄▄█"],
        '4' => ["█ █", "▀▀█", "  █"],
        '5' => ["█▀▀", "▀▀█", "▄▄█"],
        '6' => ["█▀▀", "█▀█", "█▄█"],
        '7' => ["▀▀█", "  █", "  █"],
        '8' => ["█▀█", "█▀█", "█▄█"],
        '9' => ["█▀█", "▀▀█", "▄▄█"],
        '.' => [" ", " ", "▄"],
        '-' => ["   ", "▀▀▀", "   "],
        _ => ["   ", "   ", "   "],
    }
}

fn big_rows(s: &str) -> [String; 3] {
    let mut rows = [String::new(), String::new(), String::new()];
    for (i, c) in s.chars().enumerate() {
        let g = glyph(c);
        for r in 0..3 {
            if i > 0 {
                rows[r].push(' ');
            }
            rows[r].push_str(g[r]);
        }
    }
    rows
}

/// Big number with a small unit on its baseline, centred in a 3-row area.
fn draw_big(f: &mut Frame, area: Rect, value: &str, unit: &str, color: Color) {
    let rows = big_rows(value);
    let w = rows[0].chars().count() + 1 + unit.chars().count();
    if (area.width as usize) < w || area.height < 3 {
        let l = Line::from(vec![Span::styled(value.to_string(), Style::new().fg(color).bold()), Span::styled(format!(" {unit}"), Style::new().fg(SUBTEXT))]);
        f.render_widget(Paragraph::new(l).alignment(Alignment::Center), Rect { y: area.y + area.height / 2, height: 1, ..area });
        return;
    }
    let lines: Vec<Line> = rows
        .iter()
        .enumerate()
        .map(|(i, r)| {
            let u = if i == 2 { unit.to_string() } else { " ".repeat(unit.chars().count()) };
            Line::from(vec![Span::styled(r.clone(), Style::new().fg(color)), Span::raw(" "), Span::styled(u, Style::new().fg(SUBTEXT).bold())])
        })
        .collect();
    f.render_widget(Paragraph::new(lines).alignment(Alignment::Center), area);
}

/// Horizontal bar coloured cell by cell along `stops`.
fn draw_bar(f: &mut Frame, area: Rect, ratio: f64, stops: &[(f64, Color)]) {
    let w = area.width as usize;
    let filled = (ratio.clamp(0.0, 1.0) * w as f64).round() as usize;
    let spans: Vec<Span> = (0..w)
        .map(|i| {
            let c = gradient(stops, (i as f64 + 0.5) / w as f64);
            if i < filled {
                Span::styled("━", Style::new().fg(c))
            } else {
                Span::styled("─", Style::new().fg(SURFACE2))
            }
        })
        .collect();
    f.render_widget(Paragraph::new(Line::from(spans)), area);
}

// ---- 256-colour fallback -----------------------------------------------------

/// Terminals without 24-bit colour (no COLORTERM=truecolor) get the nearest xterm-256 colour.
fn truecolor() -> bool {
    static TC: std::sync::OnceLock<bool> = std::sync::OnceLock::new();
    *TC.get_or_init(|| {
        let ct = std::env::var("COLORTERM").unwrap_or_default().to_lowercase();
        ct.contains("truecolor") || ct.contains("24bit") || cfg!(windows)
    })
}

fn to_256(c: Color) -> Color {
    let Color::Rgb(r, g, b) = c else { return c };
    const LV: [i32; 6] = [0, 95, 135, 175, 215, 255];
    let near = |v: u8| (0..6).min_by_key(|&i| (LV[i] - v as i32).abs()).unwrap();
    let (ri, gi, bi) = (near(r), near(g), near(b));
    let cube = (LV[ri], LV[gi], LV[bi]);
    let gray_i = ((r as i32 + g as i32 + b as i32) / 3 - 8).clamp(0, 230) / 10;
    let gv = 8 + 10 * gray_i;
    let d = |x: (i32, i32, i32)| (x.0 - r as i32).pow(2) + (x.1 - g as i32).pow(2) + (x.2 - b as i32).pow(2);
    if d((gv, gv, gv)) < d(cube) {
        Color::Indexed(232 + gray_i as u8)
    } else {
        Color::Indexed(16 + 36 * ri as u8 + 6 * gi as u8 + bi as u8)
    }
}

fn downgrade_colors(f: &mut Frame) {
    if truecolor() {
        return;
    }
    let area = f.area();
    let buf = f.buffer_mut();
    for y in area.top()..area.bottom() {
        for x in area.left()..area.right() {
            let c = &mut buf[(x, y)];
            c.fg = to_256(c.fg);
            c.bg = to_256(c.bg);
        }
    }
}

// ---- Frame -------------------------------------------------------------------

pub fn draw(f: &mut Frame, app: &App) {
    let alert = app.tele_fresh() && app.tele.as_ref().is_some_and(|t| t.err != 0);
    let [top, alert_area, body, footer] = Layout::vertical([
        Constraint::Length(1),
        Constraint::Length(alert as u16),
        Constraint::Min(0),
        Constraint::Length(1),
    ])
    .areas(f.area());

    draw_top(f, app, top);
    if alert {
        let t = app.tele.as_ref().unwrap();
        let line = Line::from(vec![
            Span::styled("  ⚠  PROTECTION TRIPPED  ", Style::new().fg(DARK).bg(RED).bold()),
            Span::styled(format!("  {}  ", proto::err_names(t.err).join(" · ")), Style::new().fg(RED).bold()),
            Span::styled("press ", Style::new().fg(SUBTEXT)),
            keycap("R"),
            Span::styled(" to reset", Style::new().fg(SUBTEXT)),
        ]);
        f.render_widget(Paragraph::new(line).style(Style::new().bg(mix(DARK, RED, 0.18))), alert_area);
    }
    let body = body.inner(Margin { horizontal: 0, vertical: 0 });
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
            let mut lines: Vec<Line> = text.iter().map(|t| Line::from(Span::styled(t.as_str(), Style::new().fg(TEXT)))).collect();
            lines.push(Line::default());
            lines.push(Line::from(vec![
                Span::styled(" y / Enter ", Style::new().bg(GREEN).fg(DARK).bold()),
                Span::styled("  confirm     ", Style::new().fg(SUBTEXT)),
                Span::styled(" any other key ", Style::new().bg(BORDER).fg(TEXT)),
                Span::styled("  cancel", Style::new().fg(SUBTEXT)),
            ]));
            popup(f, title, lines, 68, YELLOW);
        }
        Modal::Prompt { title, hint, input, error, .. } => {
            let mut lines = vec![Line::from(Span::styled(hint.as_str(), Style::new().fg(SUBTEXT))), Line::default()];
            lines.push(Line::from(vec![
                Span::styled(" ❯ ", Style::new().fg(BLUE).bold()),
                Span::styled(input.as_str(), Style::new().fg(TEXT).bold()),
                Span::styled("▏", Style::new().fg(BLUE)),
            ]));
            if let Some(e) = error {
                lines.push(Line::from(Span::styled(format!("   {e}"), Style::new().fg(RED))));
            }
            lines.push(Line::default());
            lines.push(Line::from(vec![keycap("Enter"), Span::styled(" send   ", Style::new().fg(SUBTEXT)), keycap("Esc"), Span::styled(" cancel", Style::new().fg(SUBTEXT))]));
            popup(f, title, lines, 68, BLUE);
        }
    }
    downgrade_colors(f);
}

fn popup(f: &mut Frame, title: &str, lines: Vec<Line>, width: u16, accent: Color) {
    let area = f.area();
    let w = width.min(area.width.saturating_sub(2));
    let inner_w = w.saturating_sub(4).max(1) as usize;
    let h: u16 = lines.iter().map(|l| (l.width().max(1).div_ceil(inner_w)) as u16).sum::<u16>() + 4;
    let r = Rect::new(area.x + (area.width - w) / 2, area.y + area.height.saturating_sub(h) / 2, w, h.min(area.height));
    f.render_widget(Clear, r);
    let b = Block::bordered()
        .border_type(BorderType::Rounded)
        .border_style(Style::new().fg(accent))
        .title(Span::styled(format!(" {title} "), Style::new().fg(DARK).bg(accent).bold()))
        .padding(Padding::uniform(1))
        .style(Style::new().bg(SURFACE));
    f.render_widget(Paragraph::new(lines).wrap(Wrap { trim: false }).block(b), r);
}

/// One bar: logo, tabs (clickable), connection on the right.
fn draw_top(f: &mut Frame, app: &App, area: Rect) {
    f.render_widget(Block::new().style(Style::new().bg(SURFACE)), area);
    let mut spans = vec![Span::styled(" ◆ PA50 ", Style::new().fg(DARK).bg(BLUE).bold()), Span::raw(" ")];
    if app.demo {
        spans.push(Span::styled(" DEMO ", Style::new().fg(DARK).bg(YELLOW).bold()));
        spans.push(Span::raw(" "));
    }
    let mut x = area.x + spans.iter().map(|s| s.width() as u16).sum::<u16>();
    let mut h = app.hits.borrow_mut();
    h.tabs_y = area.y;
    h.tabs.clear();
    for (i, t) in Tab::ALL.iter().enumerate() {
        let label = format!(" {} {} ", i + 1, t.title());
        let w = label.chars().count() as u16;
        h.tabs.push((x, x + w));
        let st = if *t == app.tab { Style::new().fg(DARK).bg(CYAN).bold() } else { Style::new().fg(SUBTEXT) };
        spans.push(Span::styled(label, st));
        spans.push(Span::raw(" "));
        x += w + 1;
    }
    drop(h);
    let used = x - area.x;
    f.render_widget(Paragraph::new(Line::from(spans)), area);

    let (dot, col) = if !app.connected {
        ("○", RED)
    } else if app.tele_fresh() {
        ("●", GREEN)
    } else {
        ("●", YELLOW)
    };
    let mut r = vec![Span::styled(format!("{dot} "), Style::new().fg(col)), Span::styled(app.port.clone(), Style::new().fg(if app.connected { TEXT } else { RED }))];
    if app.connected && !app.tele_fresh() {
        r.push(Span::styled("  waiting for telemetry…", Style::new().fg(YELLOW)));
    }
    if let Some(v) = &app.fw {
        r.push(Span::styled(format!("  fw {v}"), Style::new().fg(MUTED)));
    }
    if let Some(t) = &app.tele {
        let up = t.ms / 1000;
        r.push(Span::styled(format!("  up {}:{:02}:{:02} ", up / 3600, up / 60 % 60, up % 60), Style::new().fg(MUTED)));
    }
    let right = Rect { x: area.x + used, width: area.width.saturating_sub(used), ..area };
    f.render_widget(Paragraph::new(Line::from(r)).alignment(Alignment::Right), right);
}

fn draw_footer(f: &mut Frame, app: &App, area: Rect) {
    let keys: &[(&str, &str)] = match app.tab {
        Tab::Dashboard => &[("Tab", "next"), ("+/-", "window"), ("Space", "pause"), ("R", "reset"), ("M", "meter"), ("?", "help"), ("q", "quit")],
        Tab::Settings => &[("↑↓", "select"), ("←→", "change · auto-save"), ("Esc", "undo"), ("D", "defaults"), ("?", "help"), ("q", "quit")],
        Tab::Calibration => &[("↑↓", "select"), ("Enter", "run"), ("m a c v s w", "hotkeys"), ("?", "help"), ("q", "quit")],
        Tab::Faults => &[("↑↓", "select"), ("g", "reload"), ("x", "clear log"), ("R", "reset"), ("q", "quit")],
        Tab::Console if app.input_mode => &[("Enter", "send"), ("↑↓", "history"), ("Esc", "leave command line")],
        Tab::Console => &[("Enter", "type a command"), ("↑↓ PgUp PgDn", "scroll"), ("Tab", "next"), ("q", "quit")],
    };
    let mut spans = vec![Span::raw(" ")];
    for (k, d) in keys {
        spans.push(keycap(k));
        spans.push(Span::styled(format!(" {d}  "), Style::new().fg(MUTED)));
    }
    let [left, right] = Layout::horizontal([Constraint::Min(0), Constraint::Percentage(40)]).areas(area);
    f.render_widget(Paragraph::new(Line::from(spans)), left);
    if let Some((msg, _, bad)) = &app.status {
        let (icon, c) = if *bad { ("⚠ ", RED) } else { ("✓ ", GREEN) };
        f.render_widget(
            Paragraph::new(Line::from(vec![Span::styled(icon, Style::new().fg(c)), Span::styled(format!("{msg} "), Style::new().fg(c))])).alignment(Alignment::Right),
            right,
        );
    }
}

// ---- Dashboard ---------------------------------------------------------------

fn setting_f64(app: &App, key: &str, default: f64) -> f64 {
    app.board_value(key).and_then(|v| v.parse().ok()).unwrap_or(default)
}

fn state_color(st: &str) -> Color {
    match st {
        "TX" => RED,
        "HANG" | "MEASURE" | "LPF_SETTLE" => YELLOW,
        "BIAS" => ORANGE,
        "RX" => GREEN,
        _ => MAGENTA,
    }
}

fn draw_dashboard(f: &mut Frame, app: &App, area: Rect) {
    let [tiles, charts1, charts2, bottom] = Layout::vertical([
        Constraint::Length(7),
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
    time_chart(f, c1, app, "Power", "W", &[("fwd", GREEN, &fwd, true), ("refl", MAGENTA, &rev, true)], [0.0, pmax], Some((pwr_limit, "limit")), 1, Some(format!("peak {peak:.1}")));

    let swr = app.hist.swr.window(from, end);
    let smax = swr.iter().map(|p| p.1).fold(swr_limit + 0.5, f64::max).min(10.0);
    time_chart(f, c2, app, "SWR", "", &[("", YELLOW, &swr, false)], [1.0, smax], Some((swr_limit, "limit")), 2, None);

    let [c3, c4, c5] = Layout::horizontal([Constraint::Fill(1); 3]).areas(charts2);
    let t = app.hist.t.window(from, end);
    let (tmin, tmax) = minmax(&t, 20.0, 45.0);
    let tb = [tmin.min(25.0).floor() - 1.0, (tmax + 3.0).max(45.0).min(90.0).ceil()];
    let tlim = if tb[1] >= 70.0 { Some((70.0, "trip")) } else if tb[1] >= 60.0 { Some((60.0, "warn")) } else { None };
    time_chart(f, c3, app, "Heatsink", "°C", &[("", ORANGE, &t, true)], tb, tlim, 1, None);

    let v = app.hist.v.window(from, end);
    let (vmin, vmax) = minmax(&v, 13.0, 14.0);
    let vb = [(vmin - 0.3).min(12.5).max(0.0), (vmax + 0.3).max(14.5)];
    time_chart(f, c4, app, "Supply", "V", &[("", BLUE, &v, false)], vb, None, 2, None);

    let vf = app.hist.vf.window(from, end);
    let vr = app.hist.vr.window(from, end);
    let (_, dmax) = minmax(&vf, 0.0, 500.0);
    time_chart(f, c5, app, "Detectors", "mV", &[("Vf", TEAL, &vf, true), ("Vr", MAGENTA, &vr, false)], [0.0, (dmax * 1.1).max(500.0)], None, 0, None);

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

/// A time chart; series are (name, colour, points, fill under the line).
#[allow(clippy::too_many_arguments)]
fn time_chart(
    f: &mut Frame,
    area: Rect,
    app: &App,
    title: &str,
    unit: &str,
    series: &[(&str, Color, &Vec<(f64, f64)>, bool)],
    ybounds: [f64; 2],
    limit: Option<(f64, &str)>,
    prec: usize,
    extra: Option<String>,
) {
    let w = app.window_s();
    let limit_pts = limit.map(|(v, _)| vec![(-w, v), (0.0, v)]);
    let mut t = vec![Span::styled(format!(" {title} "), Style::new().fg(TEXT).bold())];
    for (name, c, d, _) in series {
        let last = d.last().map_or("--".into(), |p| format!("{:.prec$}", p.1));
        if !name.is_empty() {
            t.push(Span::styled(format!("{name} "), Style::new().fg(MUTED)));
        }
        t.push(Span::styled(format!("{last}{} ", if unit.is_empty() { String::new() } else { format!(" {unit}") }), Style::new().fg(*c).bold()));
    }
    if let Some(e) = extra {
        t.push(Span::styled(format!("· {e} "), Style::new().fg(MUTED)));
    }
    if let Some((v, name)) = limit {
        t.push(Span::styled(format!("┄ {name} {v} "), Style::new().fg(RED)));
    }
    if app.paused_at.is_some() {
        t.push(Span::styled(" ⏸ PAUSED ", Style::new().bg(YELLOW).fg(DARK).bold()));
    }
    let mut ds: Vec<Dataset> = Vec::new();
    // Fills first, then the limit, then the lines on top.
    for (_, c, d, fill) in series {
        if *fill {
            ds.push(Dataset::default().marker(Marker::Braille).graph_type(GraphType::Bar).style(Style::new().fg(shade(*c))).data(d));
        }
    }
    if let Some(pts) = &limit_pts {
        ds.push(Dataset::default().marker(Marker::Braille).graph_type(GraphType::Line).style(Style::new().fg(mix(DARK, RED, 0.7))).data(pts));
    }
    for (_, c, d, _) in series {
        ds.push(Dataset::default().marker(Marker::Braille).graph_type(GraphType::Line).style(Style::new().fg(*c)).data(d));
    }
    let mid = (ybounds[0] + ybounds[1]) / 2.0;
    let yl = |v: f64| Span::styled(format!("{v:.prec$}"), Style::new().fg(MUTED));
    let xl = |s: String| Span::styled(s, Style::new().fg(MUTED));
    let chart = Chart::new(ds)
        .block(panel_line(Line::from(t)))
        .x_axis(Axis::default().style(Style::new().fg(BORDER)).bounds([-w, 0.0]).labels([xl(fmt_span(w)), xl(fmt_span(w / 2.0)), xl("now".into())]))
        .y_axis(Axis::default().style(Style::new().fg(BORDER)).bounds(ybounds).labels([yl(ybounds[0]), yl(mid), yl(ybounds[1])]));
    f.render_widget(chart, area);
}

fn fmt_span(s: f64) -> String {
    if s >= 60.0 { format!("-{}m", (s / 60.0).round()) } else { format!("-{}s", s.round()) }
}

/// A tile: big value, a caption line and a gradient bar.
fn tile(f: &mut Frame, area: Rect, title: &str, value: &str, unit: &str, color: Color, sub: Line, bar: Option<(f64, &[(f64, Color)])>) {
    let b = panel(title);
    let inner = b.inner(area).inner(Margin { horizontal: 1, vertical: 0 });
    f.render_widget(b, area);
    let [big, s, g] = Layout::vertical([Constraint::Length(3), Constraint::Length(1), Constraint::Length(1)]).areas(inner);
    draw_big(f, big, value, unit, color);
    f.render_widget(Paragraph::new(sub).alignment(Alignment::Center), s);
    if let Some((r, stops)) = bar {
        draw_bar(f, g, r, stops);
    }
}

fn draw_tiles(f: &mut Frame, app: &App, area: Rect) {
    let cols = Layout::horizontal([Constraint::Fill(1); 5]).split(area);
    let names = ["Band", "Forward power", "SWR", "Supply", "Heatsink"];
    let Some(t) = app.tele.as_ref() else {
        for (i, name) in names.iter().enumerate() {
            tile(f, cols[i], name, "--", "", MUTED, Line::from(Span::styled("no data", Style::new().fg(MUTED))), None);
        }
        return;
    };
    let stale = !app.tele_fresh();
    let dim = |c: Color| if stale { MUTED } else { c };
    let muted = |s: String| Span::styled(s, Style::new().fg(MUTED));

    // Band and state
    let num = t.band.trim_end_matches('m');
    let num = if num.chars().all(|c| c.is_ascii_digit()) && !num.is_empty() { num } else { "--" };
    let mode = match t.mode.as_str() {
        "BYP" => pill("METER".into(), YELLOW),
        "ERR" => pill("ERR".into(), RED),
        m => Span::styled(m.to_string(), Style::new().fg(GREEN).bold()),
    };
    let freq = if t.khz > 0 { format!(" {:.3} MHz", t.khz as f64 / 1000.0) } else { " no RF".into() };
    let sub = Line::from(vec![pill(t.state.clone(), dim(state_color(&t.state))), Span::raw(" "), mode, muted(freq)]);
    tile(f, cols[0], names[0], num, if num == "--" { "" } else { "m" }, dim(TEXT), sub, None);

    // Forward power: green → yellow at 90 % → red at the limit.
    let lim = setting_f64(app, "pwr_limit", 60.0);
    let r = t.p.unwrap_or(0.0) / lim;
    let pstops = [(0.0, TEAL), (0.6, GREEN), (0.9, YELLOW), (1.0, RED)];
    tile(f, cols[1], names[1], &fmt_opt(t.p, 1), "W", dim(gradient(&pstops, r.max(0.35))), Line::from(muted(format!("refl {} W · limit {lim:.0} W", fmt_opt(t.pr, 1)))), Some((r, &pstops)));

    // SWR: bar from 1.0 to the limit.
    let sl = setting_f64(app, "swr_limit", 2.5);
    let sr = t.swr.map_or(0.0, |s| (s - 1.0) / (sl - 1.0));
    let sstops = [(0.0, GREEN), (0.5, GREEN), (0.75, YELLOW), (1.0, RED)];
    let scol = if t.swr.is_some() { gradient(&sstops, sr) } else { MUTED };
    tile(f, cols[2], names[2], &fmt_opt(t.swr, 2), "", dim(scol), Line::from(muted(format!("Vf {} · Vr {} mV", t.vf, t.vr))), Some((sr, &sstops)));

    // Supply: 10..16 V scale, protection window 11.0..15.5 V.
    let vr = (t.v - 10.0) / 6.0;
    let vstops = [(0.0, RED), (0.17, RED), (0.3, YELLOW), (0.4, GREEN), (0.75, GREEN), (0.85, YELLOW), (0.92, RED), (1.0, RED)];
    tile(f, cols[3], names[3], &format!("{:.2}", t.v), "V", dim(gradient(&vstops, vr)), Line::from(muted("window 11.0 – 15.5 V".into())), Some((vr, &vstops)));

    // Heatsink: 20..80 °C, warn 60, trip 70.
    let tr = (t.t.unwrap_or(20.0) - 20.0) / 60.0;
    let tstops = [(0.0, CYAN), (0.33, GREEN), (0.55, YELLOW), (0.67, ORANGE), (0.83, RED), (1.0, RED)];
    let fan = if t.fan { Span::styled("✻ fan on", Style::new().fg(CYAN).bold()) } else { muted("fan off".into()) };
    let tcol = if t.t.is_some() { gradient(&tstops, tr) } else { RED };
    tile(f, cols[4], names[4], &fmt_opt(t.t, 1), "°C", dim(tcol), Line::from(vec![fan, muted(" · trip 70 °C".into())]), Some((tr, &tstops)));
}

fn hms(s: f64) -> String {
    let s = s as u64;
    format!("{:02}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60)
}

/// A log line with icons and coloured state names.
fn log_line(l: &crate::app::LogLine) -> Line<'_> {
    let mut v = vec![Span::styled(format!(" {} ", hms(l.at)), Style::new().fg(MUTED))];
    match l.kind {
        LogKind::Sent => v.push(Span::styled(format!("› {}", l.text.trim_start_matches("> ")), Style::new().fg(BLUE))),
        LogKind::Link => v.push(Span::styled(format!("⇄ {}", l.text), Style::new().fg(YELLOW))),
        LogKind::Alert => v.push(Span::styled(format!("⚠ {}", l.text), Style::new().fg(RED))),
        LogKind::Reply => v.push(Span::styled(format!("  {}", l.text), Style::new().fg(TEXT))),
        LogKind::Event => {
            // "[12.345] RX -> TX  f=..." → "RX → TX  f=..."
            let text = l.text.split_once("] ").map_or(l.text.as_str(), |x| x.1);
            if let Some((a, rest)) = text.split_once(" -> ") {
                let (b, tail) = rest.split_once(' ').unwrap_or((rest, ""));
                let icon = if b == "TX" { "▲ " } else if a == "TX" { "▼ " } else { "· " };
                v.push(Span::styled(icon, Style::new().fg(state_color(b))));
                v.push(Span::styled(a.to_string(), Style::new().fg(state_color(a))));
                v.push(Span::styled(" → ", Style::new().fg(MUTED)));
                v.push(Span::styled(b.to_string(), Style::new().fg(state_color(b)).bold()));
                v.push(Span::styled(format!(" {}", tail.trim()), Style::new().fg(SUBTEXT)));
            } else {
                v.push(Span::styled(format!("· {text}"), Style::new().fg(SUBTEXT)));
            }
        }
    }
    Line::from(v)
}

fn log_lines(app: &App, n: usize, skip_back: usize, events_only: bool) -> Vec<Line<'_>> {
    let mut v: Vec<Line> = app
        .log
        .iter()
        .rev()
        .filter(|l| !events_only || l.kind != LogKind::Sent)
        .skip(skip_back)
        .take(n)
        .map(log_line)
        .collect();
    v.reverse();
    v
}

fn draw_events(f: &mut Frame, app: &App, area: Rect) {
    let n = area.height.saturating_sub(2) as usize;
    f.render_widget(Paragraph::new(log_lines(app, n, 0, true)).block(panel("Events")), area);
}

fn kv_line(k: &str, v: String, c: Color, w: usize) -> Line<'static> {
    Line::from(vec![Span::styled(format!(" {k:<w$}"), Style::new().fg(MUTED)), Span::styled(v, Style::new().fg(c).bold())])
}

fn draw_info(f: &mut Frame, app: &App, area: Rect) {
    let mut lines = Vec::new();
    match &app.last_tx {
        Some(tx) => {
            lines.push(kv_line("Last TX", format!("{} W", tx.pmax.trim_end_matches('W')), GREEN, 11));
            lines.push(kv_line("  SWR", tx.swr.clone(), YELLOW, 11));
            lines.push(kv_line("  ago", hms(app.now_s() - tx.at), TEXT, 11));
        }
        None => lines.push(kv_line("Last TX", "—".into(), MUTED, 11)),
    }
    lines.push(kv_line("TX count", app.tx_count.to_string(), TEXT, 11));
    let lpf = app.current_lpf().map_or("--".to_string(), |l| LPF_NAMES[l].to_string());
    lines.push(kv_line("LPF", lpf, TEXT, 11));
    lines.push(kv_line("Window", fmt_span(app.window_s()).trim_start_matches('-').to_string(), TEXT, 11));
    f.render_widget(Paragraph::new(lines).block(panel("Session")), area);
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
    let fx = |k: &str, v: &str| Line::from(vec![Span::styled(format!(" {k:<19}"), Style::new().fg(MUTED)), Span::styled(v.to_string(), Style::new().fg(SUBTEXT))]);
    f.render_widget(
        Paragraph::new(vec![
            fx("Supply window", "11.0 – 15.5 V, 200 ms debounce"),
            fx("Heatsink", "warn 60 °C · trip 70 °C · reset below 55 °C"),
            fx("Fan", "on ≥ 40 °C · off ≤ 35 °C · 30 s after each TX"),
            fx("SWR protection", "from 5 W forward, 30 ms debounce"),
            fx("Power protection", "100 ms debounce, warning from 90 %"),
            fx("LPF check", "2 frequency windows, 150 ms after TX start"),
        ])
        .block(panel("Fixed in firmware")),
        fixed,
    );
    {
        let mut h = app.hits.borrow_mut();
        h.settings_area = table_area;
        h.settings_y = table_area.y + 2;
        h.setting_chips.clear();
        // Border, 2-column selection mark, then 17 + 7 + 8 wide columns with 1-column gaps.
        let x0 = table_area.x + 1 + 2 + 17 + 1 + 7 + 1 + 8 + 1;
        for (i, d) in SETTINGS.iter().enumerate() {
            let mut x = x0;
            for (j, v) in d.values.iter().enumerate() {
                let w = v.chars().count() as u16 + 2;
                h.setting_chips.push((i, x, x + w, j));
                x += w;
            }
        }
    }
    let rows = SETTINGS.iter().enumerate().map(|(i, d)| {
        let board = app.board_value(d.key).unwrap_or_else(|| "?".into());
        let shown = app.shown_idx(i).map(|x| d.values[x]).unwrap_or("?");
        let changed = app.pending[i].is_some();
        let chips: Vec<Span> = d
            .values
            .iter()
            .enumerate()
            .map(|(j, v)| {
                let st = if app.shown_idx(i) == Some(j) {
                    Style::new().fg(DARK).bg(if changed { YELLOW } else { CYAN }).bold()
                } else {
                    Style::new().fg(MUTED)
                };
                Span::styled(format!(" {v} "), st)
            })
            .collect();
        Row::new(vec![
            Cell::from(Span::styled(d.label, Style::new().fg(TEXT))),
            Cell::from(Span::styled(board, Style::new().fg(CYAN).bold())),
            Cell::from(Span::styled(if changed { format!("→ {shown}") } else { String::new() }, Style::new().fg(YELLOW).bold())),
            Cell::from(Line::from(chips)),
        ])
        .style(if i == app.settings_sel { Style::new().bg(SURFACE2) } else { Style::new() })
    });
    let mut state = TableState::default().with_selected(Some(app.settings_sel));
    let title = if app.settings.is_empty() { "Settings · not read yet (g)" } else { "Settings · stored in the amplifier" };
    f.render_stateful_widget(
        Table::new(rows, [Constraint::Length(17), Constraint::Length(7), Constraint::Length(8), Constraint::Min(10)])
            .header(Row::new(["Setting", "Now", "New", "Values"]).style(Style::new().fg(MUTED)))
            .highlight_symbol(Span::styled("▌ ", Style::new().fg(CYAN)))
            .block(panel(title)),
        table_area,
        &mut state,
    );

    let d = &SETTINGS[app.settings_sel];
    let mut lines = vec![
        Line::from(Span::styled(d.label, Style::new().fg(TEXT).bold())),
        Line::from(vec![Span::styled(format!("set {} ", d.key), Style::new().fg(BLUE)), Span::styled(format!("<value>  {}", d.unit), Style::new().fg(MUTED))]),
        Line::default(),
        Line::from(Span::styled(setting_help(d.key), Style::new().fg(SUBTEXT))),
        Line::default(),
    ];
    if !app.idle() {
        lines.push(Line::from(Span::styled("⚠ Transmitting: changes are written in RX only.", Style::new().fg(YELLOW))));
    }
    if app.pending_waiting() {
        lines.push(Line::from(Span::styled("… writing the new value to the amplifier", Style::new().fg(YELLOW))));
    }
    lines.push(Line::from(Span::styled("←/→ or a click on a value changes it; it is written a moment later. Esc undoes a change not yet written.", Style::new().fg(MUTED))));
    f.render_widget(Paragraph::new(lines).wrap(Wrap { trim: true }).block(panel("About").padding(Padding::horizontal(1))), side);
}

// ---- Calibration -------------------------------------------------------------

fn draw_calibration(f: &mut Frame, app: &App, area: Rect) {
    let [left, right] = Layout::horizontal([Constraint::Length(46), Constraint::Min(0)]).areas(area);
    let [live, refs, actions, steps] = Layout::vertical([
        Constraint::Length(9),
        Constraint::Length(4),
        Constraint::Length(CAL_ACTIONS.len() as u16 + 2),
        Constraint::Min(0),
    ])
    .areas(left);

    let mut l = Vec::new();
    if let Some(t) = &app.tele {
        let meter = t.mode == "BYP";
        l.push(Line::from(vec![
            Span::styled(format!(" {:<15}", "Mode"), Style::new().fg(MUTED)),
            if meter { pill("POWER METER".into(), YELLOW) } else { Span::styled(format!("{} (amplifier)", t.mode), Style::new().fg(TEXT).bold()) },
        ]));
        l.push(Line::from(vec![Span::styled(format!(" {:<15}", "State"), Style::new().fg(MUTED)), pill(t.state.clone(), state_color(&t.state))]));
        let lpf = app.current_lpf().map_or("--".into(), |i| LPF_NAMES[i].to_string());
        l.push(kv_line("Band / LPF", format!("{} / {lpf}", t.band), TEXT, 15));
        l.push(kv_line("Frequency", if t.khz > 0 { format!("{} kHz", t.khz) } else { "no RF".into() }, TEXT, 15));
        l.push(kv_line("Vf / Vr", format!("{} / {} mV", t.vf, t.vr), TEAL, 15));
        l.push(kv_line("Power (curve)", format!("{} W", fmt_opt(t.p, 1)), GREEN, 15));
        l.push(kv_line("Supply", format!("{:.2} V", t.v), BLUE, 15));
    } else {
        l.push(Line::from(Span::styled(" no telemetry", Style::new().fg(MUTED))));
    }
    f.render_widget(Paragraph::new(l).block(panel("Live")), live);

    let r = match &app.cal {
        Some(c) => vec![kv_line("vref (+5 V)", format!("{} mV", c.vref_mv), TEXT, 15), kv_line("Supply divider", format!("{:.3}", c.vsup_div), TEXT, 15)],
        None => vec![Line::from(Span::styled(" not read yet (g)", Style::new().fg(MUTED)))],
    };
    f.render_widget(Paragraph::new(r).block(panel("References")), refs);
    draw_cal_actions(f, app, actions);

    let st = |k: &str, t: &str| Line::from(vec![Span::styled(format!("{k} "), Style::new().fg(CYAN).bold()), Span::styled(t.to_string(), Style::new().fg(SUBTEXT))]);
    let steps_l = vec![
        st("1", "Meter mode: the transceiver sets the power, protections off."),
        st("2", "Steady carrier on a band of the wanted LPF; read a reference wattmeter."),
        st("3", "Add point with that power. 3–5 points per LPF (5, 15, 30, 50 W)."),
        st("4", "Other LPFs, then Save and leave meter mode."),
        Line::from(Span::styled("Set vref before the supply voltage.", Style::new().fg(MUTED))),
    ];
    f.render_widget(Paragraph::new(steps_l).wrap(Wrap { trim: false }).block(panel("How to").padding(Padding::horizontal(1))), steps);

    let [tbl, chart] = Layout::vertical([Constraint::Length(8), Constraint::Min(0)]).areas(right);
    let cur = app.current_lpf();
    let rows = (0..4).map(|i| {
        let pts = &app.curves[i];
        let txt = if pts.is_empty() {
            Line::from(Span::styled("uncalibrated · SWR/power protection inactive", Style::new().fg(RED)))
        } else {
            Line::from(
                pts.iter()
                    .flat_map(|(mv, w)| [Span::styled(format!("{mv}"), Style::new().fg(SUBTEXT)), Span::styled("mV ", Style::new().fg(MUTED)), Span::styled(format!("{w:.1}"), Style::new().fg(TEXT).bold()), Span::styled("W   ", Style::new().fg(MUTED))])
                    .collect::<Vec<_>>(),
            )
        };
        let bar: String = (0..8).map(|k| if k < pts.len() { '●' } else { '·' }).collect();
        let mark = if cur == Some(i) { pill("now".into(), YELLOW) } else { Span::raw("") };
        Row::new(vec![
            Cell::from(Span::styled(format!("■ {}", LPF_NAMES[i]), Style::new().fg(CURVE_COLORS[i]).bold())),
            Cell::from(Span::styled(bar, Style::new().fg(if pts.is_empty() { RED } else { CURVE_COLORS[i] }))),
            Cell::from(mark),
            Cell::from(txt),
        ])
    });
    f.render_widget(
        Table::new(rows, [Constraint::Length(9), Constraint::Length(9), Constraint::Length(6), Constraint::Min(0)])
            .header(Row::new(["LPF", "points", "", "detector voltage → power"]).style(Style::new().fg(MUTED)))
            .block(panel(if app.cal_loaded { "Power curves" } else { "Power curves · not read yet (g)" })),
        tbl,
    );

    // Power vs detector voltage, with the live operating point.
    let data: Vec<Vec<(f64, f64)>> = app.curves.iter().map(|c| c.iter().map(|(mv, w)| (*mv as f64, *w)).collect()).collect();
    let live_pt: Vec<(f64, f64)> = app.tele.iter().filter_map(|t| t.p.map(|p| (t.vf as f64, p))).filter(|p| p.0 > 0.0).collect();
    let xmax = data.iter().flatten().map(|p| p.0).chain(live_pt.iter().map(|p| p.0)).fold(1000.0, f64::max) * 1.1;
    let ymax = data.iter().flatten().map(|p| p.1).chain(live_pt.iter().map(|p| p.1)).fold(10.0, f64::max) * 1.1;
    let mut ds: Vec<Dataset> = Vec::new();
    for (i, d) in data.iter().enumerate().filter(|(_, d)| !d.is_empty()) {
        ds.push(Dataset::default().marker(Marker::Braille).graph_type(GraphType::Line).style(Style::new().fg(CURVE_COLORS[i])).data(d));
        ds.push(Dataset::default().marker(Marker::Dot).graph_type(GraphType::Scatter).style(Style::new().fg(CURVE_COLORS[i])).data(d));
    }
    if !live_pt.is_empty() {
        ds.push(Dataset::default().marker(Marker::Block).graph_type(GraphType::Scatter).style(Style::new().fg(TEXT)).data(&live_pt));
    }
    let lab = |v: f64| Span::styled(format!("{v:.0}"), Style::new().fg(MUTED));
    let mut title = vec![Span::styled(" Power vs forward detector ", Style::new().fg(TEXT).bold())];
    for (i, n) in LPF_NAMES.iter().enumerate() {
        title.push(Span::styled(format!("━ {n} "), Style::new().fg(CURVE_COLORS[i])));
    }
    if !live_pt.is_empty() {
        title.push(Span::styled("█ live ", Style::new().fg(TEXT)));
    }
    f.render_widget(
        Chart::new(ds)
            .block(panel_line(Line::from(title)))
            .x_axis(Axis::default().title(Span::styled("mV", Style::new().fg(MUTED))).style(Style::new().fg(BORDER)).bounds([0.0, xmax]).labels([lab(0.0), lab(xmax / 2.0), lab(xmax)]))
            .y_axis(Axis::default().title(Span::styled("W", Style::new().fg(MUTED))).style(Style::new().fg(BORDER)).bounds([0.0, ymax]).labels([lab(0.0), lab(ymax / 2.0), lab(ymax)])),
        chart,
    );
}

fn draw_cal_actions(f: &mut Frame, app: &App, area: Rect) {
    let meter = app.tele.as_ref().is_some_and(|t| t.mode == "BYP");
    let items: Vec<ListItem> = CAL_ACTIONS
        .iter()
        .map(|(k, label)| {
            let danger = matches!(k, 'C' | 'D');
            let mut l = vec![keycap(&k.to_string()).fg(if danger { ORANGE } else { CYAN }), Span::styled(format!("  {label}"), Style::new().fg(TEXT))];
            if *k == 'm' {
                l.push(Span::raw("  "));
                l.push(if meter { pill("ON".into(), YELLOW) } else { Span::styled("off", Style::new().fg(MUTED)) });
            }
            ListItem::new(Line::from(l))
        })
        .collect();
    let b = panel("Actions");
    app.hits.borrow_mut().cal_actions = b.inner(area);
    let mut st = ListState::default().with_selected(Some(app.cal_sel));
    f.render_stateful_widget(List::new(items).block(b).highlight_style(Style::new().bg(SURFACE2)), area, &mut st);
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
    app.hits.borrow_mut().faults_area = tbl;
    let rows = app.faults.iter().enumerate().map(|(i, x)| {
        Row::new(vec![
            Cell::from(Span::styled(x.n.to_string(), Style::new().fg(MUTED))),
            Cell::from(Line::from(x.causes.iter().flat_map(|c| [pill(c.clone(), RED), Span::raw(" ")]).collect::<Vec<_>>())),
            Cell::from(Span::styled(format!("{} W", fmt_opt(x.p, 1)), Style::new().fg(GREEN))),
            Cell::from(Span::styled(fmt_opt(x.swr, 2), Style::new().fg(YELLOW))),
            Cell::from(Span::styled(format!("{} kHz", x.khz), Style::new().fg(TEXT))),
            Cell::from(Span::styled(format!("{} °C", fmt_opt(x.t, 1)), Style::new().fg(ORANGE))),
        ])
        .style(if i == app.fault_sel { Style::new().bg(SURFACE2) } else { Style::new() })
    });
    let title = if !app.faults_loaded {
        "Fault log · not read yet (g)".to_string()
    } else if app.faults.is_empty() {
        "Fault log · no faults ✓".to_string()
    } else {
        format!("Fault log · {} entries, newest first", app.faults.len())
    };
    let mut state = TableState::default().with_selected((!app.faults.is_empty()).then_some(app.fault_sel));
    f.render_stateful_widget(
        Table::new(rows, [Constraint::Length(3), Constraint::Min(20), Constraint::Length(10), Constraint::Length(6), Constraint::Length(11), Constraint::Length(9)])
            .header(Row::new(["#", "Cause", "Fwd power", "SWR", "Frequency", "Heatsink"]).style(Style::new().fg(MUTED)))
            .highlight_symbol(Span::styled("▌ ", Style::new().fg(RED)))
            .block(panel(&title)),
        tbl,
        &mut state,
    );
    let mut lines: Vec<Line> = proto::ERR_BITS
        .iter()
        .map(|(bit, name)| {
            let sel = app.faults.get(app.fault_sel).is_some_and(|x| x.causes.iter().any(|c| c == name));
            Line::from(vec![
                Span::styled(format!(" {bit:02X} "), Style::new().fg(MUTED)),
                if sel { pill(format!("{name:<13}"), RED) } else { Span::styled(format!(" {name:<13} "), Style::new().fg(SUBTEXT)) },
                Span::styled(format!("  {}", cause_help(name)), Style::new().fg(if sel { TEXT } else { MUTED })),
            ])
        })
        .collect();
    lines.push(Line::default());
    lines.push(Line::from(Span::styled(" Values are a snapshot at the moment of the trip. R clears a tripped protection.", Style::new().fg(MUTED))));
    f.render_widget(Paragraph::new(lines).block(panel("Causes")), help);
}

// ---- Console -----------------------------------------------------------------

fn draw_console(f: &mut Frame, app: &App, area: Rect) {
    let [log, input] = Layout::vertical([Constraint::Min(0), Constraint::Length(3)]).areas(area);
    let n = log.height.saturating_sub(2) as usize;
    let title = if app.console_scroll > 0 { format!("UART log · scrolled back {} (End)", app.console_scroll) } else { "UART log · telemetry hidden".into() };
    f.render_widget(Paragraph::new(log_lines(app, n, app.console_scroll, false)).block(panel(&title)), log);
    app.hits.borrow_mut().console_area = input;
    let (line, b) = if app.input_mode {
        (
            Line::from(vec![
                Span::styled(" ❯ ", Style::new().fg(BLUE).bold()),
                Span::styled(app.input.as_str(), Style::new().fg(TEXT)),
                Span::styled("▏", Style::new().fg(BLUE)),
            ]),
            panel("Command · Enter sends · Esc leaves").border_style(Style::new().fg(BLUE)),
        )
    } else {
        (
            Line::from(vec![Span::styled(" press ", Style::new().fg(MUTED)), keycap("Enter"), Span::styled(" to type a command  (help lists them)", Style::new().fg(MUTED))]),
            panel("Command"),
        )
    };
    f.render_widget(Paragraph::new(line).block(b), input);
}

// ---- Overlays ----------------------------------------------------------------

fn draw_bias(f: &mut Frame) {
    let lines = vec![
        Line::default(),
        Line::from(Span::styled("TX without RF — DUMMY LOAD!", Style::new().fg(ORANGE).bold())),
        Line::from(Span::styled("Read the idle current on the supply ammeter", Style::new().fg(TEXT))),
        Line::from(Span::styled("and turn the bias trimmer. Max 60 s.", Style::new().fg(TEXT))),
        Line::default(),
        Line::from(Span::styled("press any key to exit", Style::new().fg(YELLOW))),
    ];
    let area = f.area();
    let r = Rect::new(area.x + area.width.saturating_sub(52) / 2, area.y + area.height.saturating_sub(9) / 2, 52.min(area.width), 9.min(area.height));
    f.render_widget(Clear, r);
    f.render_widget(
        Paragraph::new(lines).alignment(Alignment::Center).block(
            Block::bordered()
                .border_type(BorderType::Thick)
                .border_style(Style::new().fg(ORANGE))
                .title(Span::styled(" ⚠ BIAS MODE ", Style::new().fg(DARK).bg(ORANGE).bold()))
                .style(Style::new().bg(SURFACE)),
        ),
        r,
    );
}

fn draw_help(f: &mut Frame) {
    let k = |k: &str, d: &str| Line::from(vec![Span::styled(format!("{k:<18}"), Style::new().fg(CYAN).bold()), Span::styled(d.to_string(), Style::new().fg(TEXT))]);
    let n = |t: &str| Line::from(Span::styled(t.to_string(), Style::new().fg(MUTED)));
    let lines = vec![
        k("Tab · 1–5 · click", "switch tab"),
        k(":", "command line (Console)"),
        k("+ / - · wheel", "chart time window"),
        k("Space", "pause charts"),
        k("R", "reset a tripped protection"),
        k("M", "power meter mode on/off"),
        k("B", "bias adjust mode (dummy load!)"),
        k("q · Ctrl-C", "quit"),
        Line::default(),
        n("Settings: ←/→ or click a value — saved automatically."),
        n("Calibration: ↑↓ Enter, a hotkey, or click an action."),
        n("Console: Enter to type, Esc to leave the command line."),
        n("The board accepts EEPROM writes in RX only."),
    ];
    popup(f, "Keys", lines, 62, CYAN);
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
        key(&mut app, KeyCode::Left); // 60 -> 50, written by itself after a pause
        run_for(&mut app, 400);
        assert_eq!(app.board_value("pwr_limit").as_deref(), Some("60"));
        let t0 = std::time::Instant::now();
        while app.board_value("pwr_limit").as_deref() != Some("50") && t0.elapsed().as_secs() < 10 {
            run_for(&mut app, 50);
        }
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

        // Console: typing does not trap the hotkeys once Esc is pressed.
        key(&mut app, KeyCode::Char('5'));
        assert!(app.tab == Tab::Console && !app.input_mode);
        key(&mut app, KeyCode::Enter);
        for c in "ver".chars() { key(&mut app, KeyCode::Char(c)); }
        key(&mut app, KeyCode::Char('q')); // typed, not quit
        assert!(!app.quit);
        key(&mut app, KeyCode::Backspace);
        key(&mut app, KeyCode::Enter);
        key(&mut app, KeyCode::Esc);
        key(&mut app, KeyCode::Char('1'));
        assert!(app.tab == Tab::Dashboard);

        // Mouse: click on the "Settings" tab title and on the "1.5" SWR limit chip.
        let _ = dump(&app, 150, 42);
        let click = |app: &mut App, x: u16, y: u16| {
            app.on_mouse(ratatui::crossterm::event::MouseEvent {
                kind: ratatui::crossterm::event::MouseEventKind::Down(ratatui::crossterm::event::MouseButton::Left),
                column: x, row: y, modifiers: KeyModifiers::NONE,
            })
        };
        let (x, _) = app.hits.borrow().tabs[1];
        let ty = app.hits.borrow().tabs_y;
        click(&mut app, x + 2, ty);
        assert!(app.tab == Tab::Settings);
        let _ = dump(&app, 150, 42);
        let chip = *app.hits.borrow().setting_chips.iter().find(|c| c.0 == 2 && c.3 == 0).unwrap();
        let y = app.hits.borrow().settings_y + 2;
        click(&mut app, chip.1 + 1, y);
        assert_eq!(app.settings_sel, 2);
        let t0 = std::time::Instant::now();
        while app.board_value("swr_limit").as_deref() != Some("1.5") && t0.elapsed().as_secs() < 10 {
            run_for(&mut app, 50);
        }
        assert_eq!(app.board_value("swr_limit").as_deref(), Some("1.5"));
        let mut t = Terminal::new(TestBackend::new(150, 42)).unwrap();
        t.draw(|f| draw(f, &app)).unwrap();
        let row: String = (0..150).map(|x| t.backend().buffer()[(x, y)].symbol().to_string()).collect();
        assert!(row.contains("SWR limit") && row.contains("1.5"), "{row}");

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

    #[test]
    fn colors_256() {
        assert_eq!(to_256(Color::Rgb(255, 0, 0)), Color::Indexed(196));
        assert_eq!(to_256(Color::Rgb(128, 128, 128)), Color::Indexed(244));
        assert_eq!(to_256(Color::Red), Color::Red);
    }

    /// Buffer as JSON lines (symbol, fg, bg) for tools/tui_png.py.
    fn dump_json(app: &App, w: u16, h: u16, path: &str) {
        let mut t = Terminal::new(TestBackend::new(w, h)).unwrap();
        t.draw(|f| draw(f, app)).unwrap();
        let buf = t.backend().buffer().clone();
        let col = |c: Color| match c {
            Color::Rgb(r, g, b) => format!("\"#{r:02x}{g:02x}{b:02x}\""),
            Color::Reset => "null".into(),
            other => format!("\"{other:?}\""),
        };
        let mut out = String::new();
        for y in 0..h {
            let cells: Vec<String> = (0..w)
                .map(|x| {
                    let c = &buf[(x, y)];
                    let bold = c.modifier.contains(Modifier::BOLD);
                    format!("[{:?},{},{},{}]", c.symbol(), col(c.fg), col(c.bg), bold)
                })
                .collect();
            out.push_str(&format!("[{}]\n", cells.join(",")));
        }
        std::fs::write(path, out).unwrap();
    }

    /// Renders every tab to build/tui_<n>.jsonl: `cargo test pngs -- --ignored`.
    #[test]
    #[ignore]
    fn pngs() {
        let mut app = App::new(Link::demo(), true, 200);
        run_for(&mut app, 14000);
        for i in 0..5 {
            dump_json(&app, 150, 44, &format!("../../build/tui_{}.jsonl", i + 1));
            key(&mut app, KeyCode::Tab);
            run_for(&mut app, 100);
        }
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
