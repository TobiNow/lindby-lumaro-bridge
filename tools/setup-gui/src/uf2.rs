//! Flashing the Pro Micro nRF52840 through its UF2 bootloader drive.

use crate::job::Log;
use crate::serial;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

pub const FIRMWARE: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/transmitter.uf2"));

#[derive(Clone, PartialEq)]
pub struct Drive {
    pub mount: PathBuf,
    pub info: String,
}

/// /proc/mounts escapes spaces etc. as \040.
fn unescape_mount(s: &str) -> String {
    let b = s.as_bytes();
    let mut out = Vec::new();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'\\' && i + 3 < b.len() && b[i + 1..i + 4].iter().all(|c| (b'0'..=b'7').contains(c)) {
            out.push(u8::from_str_radix(&s[i + 1..i + 4], 8).unwrap_or(b'?'));
            i += 4;
        } else {
            out.push(b[i]);
            i += 1;
        }
    }
    String::from_utf8_lossy(&out).into()
}

/// Mounted UF2 bootloader drives (they contain INFO_UF2.TXT).
pub fn find() -> Vec<Drive> {
    let mounts = std::fs::read_to_string("/proc/mounts").unwrap_or_default();
    mounts
        .lines()
        .filter_map(|l| l.split_whitespace().nth(1))
        .map(|m| PathBuf::from(unescape_mount(m)))
        .filter_map(|m| {
            let info = std::fs::read_to_string(m.join("INFO_UF2.TXT")).ok()?;
            Some(Drive { mount: m, info })
        })
        .collect()
}

/// The firmware is linked for SoftDevice S140 6.1.1 (application at 0x26000).
pub fn check_softdevice(info: &str) -> Result<(), String> {
    let sd = info.lines().find(|l| l.trim_start().starts_with("SoftDevice")).map(str::trim);
    match sd {
        Some(l) if l.contains("6.1.1") => Ok(()),
        Some(l) => Err(format!(
            "This bootloader has \"{l}\". The firmware needs SoftDevice S140 6.1.1 (the nice!nano \
             bootloader); with another one it would not start. Not flashed."
        )),
        None => Err("INFO_UF2.TXT names no SoftDevice. The firmware needs S140 6.1.1 (the nice!nano \
                     bootloader). Not flashed."
            .into()),
    }
}

pub fn flash(log: &Log, drive: &Drive) -> Result<String, String> {
    check_softdevice(&drive.info)?;
    let target = drive.mount.join("firmware.uf2");
    log.line(format!("Copying the transmitter firmware ({} KB) to {} …", FIRMWARE.len() / 1024, target.display()));
    let res = std::fs::File::create(&target).and_then(|mut f| {
        f.write_all(FIRMWARE)?;
        f.sync_all()
    });
    match res {
        Ok(()) => log.line("Copied. The board restarts by itself."),
        // the bootloader may restart before the last write returns
        Err(e) => log.line(format!("The copy reported \"{e}\" (normal if the board restarted already); checking …")),
    }
    verify(log, &drive.mount)
}

/// Waits for the drive to go and the firmware's serial port to answer.
fn verify(log: &Log, mount: &Path) -> Result<String, String> {
    let start = Instant::now();
    let mut said_gone = false;
    while start.elapsed() < Duration::from_secs(25) {
        std::thread::sleep(Duration::from_millis(700));
        if mount.join("INFO_UF2.TXT").exists() {
            continue;
        }
        if !said_gone {
            log.line("The drive is gone, waiting for the transmitter to answer …");
            said_gone = true;
        }
        for p in serial::list().iter().filter(|p| serial::is_nrf(p)) {
            match serial::nrf_ping(&p.path) {
                Ok(ans) => {
                    log.line(format!("{}: {ans}", p.name));
                    return Ok(format!("Transmitter firmware running ({})", p.name));
                }
                Err(e) if e.contains("permission") => return Err(e),
                Err(_) => {}
            }
        }
    }
    if said_gone {
        Err("The board restarted, but the transmitter does not answer on USB. Unplug it, plug it in \
             again and press \"Check again\"."
            .into())
    } else {
        Err("The drive is still there: the board did not take the file. Try once more.".into())
    }
}

/// For "Check again": any nRF port that answers.
pub fn check_running() -> Result<String, String> {
    let ports: Vec<_> = serial::list().into_iter().filter(serial::is_nrf).collect();
    if ports.is_empty() {
        return Err("No Pro Micro serial port found. Is it plugged in (and not in bootloader mode)?".into());
    }
    let mut last = String::new();
    for p in &ports {
        match serial::nrf_ping(&p.path) {
            Ok(_) => return Ok(format!("Transmitter firmware running ({})", p.name)),
            Err(e) => last = e,
        }
    }
    Err(last)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn firmware_is_uf2() {
        assert_eq!(&FIRMWARE[0..4], b"UF2\n");
        assert_eq!(FIRMWARE.len() % 512, 0);
    }

    #[test]
    fn softdevice() {
        let ours = "UF2 Bootloader 0.6.0\nModel: nice!nano\nBoard-ID: nRF52840-nicenano\nSoftDevice: S140 version 6.1.1\n";
        assert!(check_softdevice(ours).is_ok());
        assert!(check_softdevice("SoftDevice: S140 version 7.3.0\n").is_err());
        assert!(check_softdevice("SoftDevice: not found\n").is_err());
        assert!(check_softdevice("Model: x\n").is_err());
    }

    #[test]
    fn mounts() {
        assert_eq!(unescape_mount("/run/media/u/NICE\\040NANO"), "/run/media/u/NICE NANO");
        assert_eq!(unescape_mount("/media/a"), "/media/a");
    }
}
