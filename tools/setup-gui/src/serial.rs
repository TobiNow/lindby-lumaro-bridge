//! USB serial ports: listing, checking the nRF52840, watching the ESP32 join the Wi-Fi.

use crate::job::{strip_ansi, Log};
use std::io::{Read, Write};
use std::path::PathBuf;
use std::time::{Duration, Instant};

#[derive(Clone, PartialEq)]
pub struct Port {
    /// /dev/serial/by-id/… (stable name)
    pub path: String,
    pub name: String,
    pub dev: String,
}

pub fn list() -> Vec<Port> {
    let mut v: Vec<Port> = std::fs::read_dir("/dev/serial/by-id")
        .map(|rd| {
            rd.flatten()
                .map(|e| {
                    let p = e.path();
                    let dev = std::fs::canonicalize(&p).unwrap_or_else(|_| PathBuf::from("?"));
                    Port {
                        path: p.to_string_lossy().into(),
                        name: e.file_name().to_string_lossy().into(),
                        dev: dev.to_string_lossy().into(),
                    }
                })
                .collect()
        })
        .unwrap_or_default();
    v.sort_by(|a, b| a.name.cmp(&b.name));
    v
}

pub fn is_nrf(p: &Port) -> bool {
    p.name.contains("nRF52840") || p.name.contains("nice_nano") || p.name.contains("Adafruit")
}

/// USB-serial chips and the ESP32-S3's own USB.
pub fn looks_like_esp(p: &Port) -> bool {
    ["1a86", "CH34", "USB_Single_Serial", "CP210", "Silicon_Labs", "Espressif", "USB_JTAG", "FTDI"]
        .iter()
        .any(|k| p.name.contains(k))
}

fn open(path: &str) -> Result<Box<dyn serialport::SerialPort>, String> {
    serialport::new(path, 115_200).timeout(Duration::from_millis(200)).open().map_err(|e| {
        if let serialport::ErrorKind::Io(std::io::ErrorKind::PermissionDenied) = e.kind {
            format!("no permission for {path}: see the step \"Computer\" (serial group)")
        } else {
            format!("{path}: {e}")
        }
    })
}

/// Asks the transmitter firmware for `dump` (only prints, sends nothing) and returns the answer.
pub fn nrf_ping(path: &str) -> Result<String, String> {
    let mut p = open(path)?;
    let _ = p.clear(serialport::ClearBuffer::Input);
    p.write_all(b"\ndump\n").map_err(|e| e.to_string())?;
    let mut text = String::new();
    let start = Instant::now();
    let mut buf = [0u8; 512];
    while start.elapsed() < Duration::from_secs(3) {
        match p.read(&mut buf) {
            Ok(n) if n > 0 => text.push_str(&String::from_utf8_lossy(&buf[..n])),
            _ => {}
        }
        if let Some(l) = text.lines().find(|l| l.starts_with("ok dump")) {
            let short: String = l.chars().take(40).collect();
            return Ok(format!("{short}…"));
        }
    }
    Err(format!("no answer from {path}"))
}

/// Resets the ESP32 and reads its log until it reports an IP address.
pub fn esp_watch_wifi(log: &Log, path: &str, secs: u64) -> Result<String, String> {
    let mut p = open(path)?;
    // auto-reset circuit: RTS low pulls EN (reset), DTR stays inactive so it boots normally
    let _ = p.write_data_terminal_ready(false);
    let _ = p.write_request_to_send(true);
    std::thread::sleep(Duration::from_millis(150));
    let _ = p.write_request_to_send(false);
    log.line(format!("Reading the ESP32's log on {path} (up to {secs} s) …"));
    let start = Instant::now();
    let mut cur: Vec<u8> = Vec::new();
    let mut buf = [0u8; 1024];
    let mut connected = false;
    while start.elapsed() < Duration::from_secs(secs) {
        let n = match p.read(&mut buf) {
            Ok(n) => n,
            Err(e) if e.kind() == std::io::ErrorKind::TimedOut => 0,
            Err(e) => return Err(format!("{path}: {e}")),
        };
        for &b in &buf[..n] {
            if b != b'\n' && b != b'\r' {
                cur.push(b);
                continue;
            }
            if cur.is_empty() {
                continue;
            }
            let line = strip_ansi(&String::from_utf8_lossy(&cur));
            cur.clear();
            log.line(line.clone());
            if line.contains("WiFi Connected") {
                connected = true;
            }
            if let Some(ip) = line.split("IP Address:").nth(1) {
                let ip = ip.trim();
                if ip.chars().next().is_some_and(|c| c.is_ascii_digit()) && !ip.starts_with("0.0.0.0") {
                    return Ok(format!("Connected to the Wi-Fi, IP address {ip}"));
                }
            }
        }
    }
    if connected {
        Ok("Connected to the Wi-Fi".into())
    } else {
        Err(format!(
            "No Wi-Fi connection seen in {secs} s. Check the Wi-Fi name and password (the ESP32 only \
             uses 2.4 GHz networks), then build and flash again."
        ))
    }
}
