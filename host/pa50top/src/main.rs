//! pa50top — terminal dashboard for the Micro PA50 alternative firmware.
//!
//! Talks to the board over its UART (J1, 38400 8N1) with the text commands
//! of the firmware (README, "UART"): telemetry with charts, settings,
//! power calibration, fault log and a raw console.

mod app;
mod link;
mod proto;
mod sim;
mod ui;

use anyhow::Result;
use ratatui::crossterm::event::{self, DisableMouseCapture, EnableMouseCapture, Event, KeyEventKind};
use ratatui::crossterm::execute;
use std::time::Duration;

const USAGE: &str = "\
pa50top — terminal dashboard for the Micro PA50 amplifier

usage: pa50top [PORT] [--tele MS] [--demo] [--list]

  PORT        serial port (default: first USB-UART found, e.g. /dev/cu.wchusbserial*, COM3)
  --tele MS   telemetry period, 100..10000 ms (default 250)
  --demo      run against a built-in simulator, no hardware needed
  --list      list serial ports and exit
";

fn main() -> Result<()> {
    let mut port = None;
    let mut demo = false;
    let mut tele_ms = 250u32;
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        match a.as_str() {
            "-h" | "--help" => {
                print!("{USAGE}");
                return Ok(());
            }
            "--demo" => demo = true,
            "--list" => {
                for p in serialport::available_ports()? {
                    println!("{}", p.port_name);
                }
                if let Some(g) = link::guess_port() {
                    println!("default: {g}");
                }
                return Ok(());
            }
            "--tele" => {
                tele_ms = args
                    .next()
                    .and_then(|v| v.parse().ok())
                    .filter(|v| (100..=10000).contains(v))
                    .ok_or_else(|| anyhow::anyhow!("--tele needs 100..10000"))?;
            }
            s if s.starts_with('-') => anyhow::bail!("unknown option {s}\n\n{USAGE}"),
            s => port = Some(s.to_string()),
        }
    }

    let link = if demo { link::Link::demo() } else { link::Link::serial(port) };
    let mut app = app::App::new(link, demo, tele_ms);

    let mut terminal = ratatui::init();
    let _ = execute!(std::io::stdout(), EnableMouseCapture);
    let res = (|| -> Result<()> {
        while !app.quit {
            app.tick();
            terminal.draw(|f| ui::draw(f, &app))?;
            if event::poll(Duration::from_millis(100))? {
                match event::read()? {
                    Event::Key(k) if k.kind != KeyEventKind::Release => app.on_key(k),
                    Event::Mouse(m) => app.on_mouse(m),
                    _ => {}
                }
            }
        }
        Ok(())
    })();
    let _ = execute!(std::io::stdout(), DisableMouseCapture);
    ratatui::restore();
    res
}
