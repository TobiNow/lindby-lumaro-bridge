//! ESPHome in its own Python venv, the project files, compiling and uploading.

use crate::job::{run, Log};
use crate::sys::data_dir;
use std::path::PathBuf;
use std::process::Command;

/// The ESPHome version the firmware was tested with.
pub const VERSION: &str = "2026.12.1";

const YAML_NAME: &str = "lumaro-bridge.yaml";
const FILES: &[(&str, &str)] = &[
    (YAML_NAME, include_str!("../../../firmware/esphome/lumaro-bridge.yaml")),
    ("lumaro.h", include_str!("../../../firmware/esphome/lumaro.h")),
    ("lumaro_rx.h", include_str!("../../../firmware/esphome/lumaro_rx.h")),
    ("nrf24_esp.h", include_str!("../../../firmware/esphome/nrf24_esp.h")),
    ("nrf_image.h", include_str!("../../../firmware/esphome/nrf_image.h")),
    ("tx_update.h", include_str!("../../../firmware/esphome/tx_update.h")),
];

/// Overrides of the YAML's substitutions for other people's boxes.
const SUBSTITUTIONS: &[(&str, &str)] = &[
    ("default_remote_id", "0x0000"), // all lamp slots start unlearned
];

pub fn venv() -> PathBuf {
    data_dir().join("venv")
}

pub fn build_dir() -> PathBuf {
    data_dir().join("build")
}

pub fn secrets_path() -> PathBuf {
    build_dir().join("secrets.yaml")
}

fn esphome_bin() -> PathBuf {
    venv().join("bin/esphome")
}

fn esphome() -> Command {
    let mut c = Command::new(esphome_bin());
    c.current_dir(build_dir())
        // keep PlatformIO and its toolchains inside our folder
        .env("PLATFORMIO_CORE_DIR", data_dir().join("platformio"))
        .env("NO_COLOR", "1");
    for (k, v) in SUBSTITUTIONS {
        c.args(["-s", k, v]);
    }
    c
}

/// Installed ESPHome version, if any.
pub fn installed() -> Option<String> {
    let o = Command::new(esphome_bin()).arg("version").output().ok()?;
    let s = String::from_utf8_lossy(&o.stdout).to_string();
    s.lines().find_map(|l| l.trim().strip_prefix("Version:").map(|v| v.trim().to_string()))
}

pub fn install(log: &Log) -> Result<String, String> {
    std::fs::create_dir_all(data_dir()).map_err(|e| e.to_string())?;
    if !venv().join("bin/python").exists() {
        log.line("Creating a Python environment for ESPHome …");
        run(log, Command::new("python3").arg("-m").arg("venv").arg(venv()))?;
    }
    let pip = venv().join("bin/pip");
    run(log, Command::new(&pip).args(["install", "--upgrade", "pip"]))?;
    run(log, Command::new(&pip).args(["install", &format!("esphome=={VERSION}")]))?;
    match installed() {
        Some(v) => Ok(format!("ESPHome {v} installed")),
        None => Err("ESPHome was installed, but `esphome version` does not answer".into()),
    }
}

/// Writes the firmware sources next to secrets.yaml.
pub fn write_project() -> Result<(), String> {
    let d = build_dir();
    std::fs::create_dir_all(&d).map_err(|e| e.to_string())?;
    for (name, text) in FILES {
        std::fs::write(d.join(name), text).map_err(|e| format!("{name}: {e}"))?;
    }
    Ok(())
}

pub fn compile(log: &Log) -> Result<String, String> {
    write_project()?;
    log.line("Building the ESP32 firmware. The first build downloads the compiler (about 1 GB) and takes 5–15 minutes.");
    run(log, esphome().args(["compile", YAML_NAME]))?;
    Ok("ESP32 firmware built".into())
}

pub fn upload(log: &Log, port: &str) -> Result<String, String> {
    write_project()?;
    run(log, esphome().args(["upload", YAML_NAME, "--device", port]))?;
    Ok("ESP32 flashed".into())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn yaml_has_what_we_rely_on() {
        let yaml = FILES[0].1;
        for (k, _) in SUBSTITUTIONS {
            assert!(yaml.contains(&format!("  {k}: ")), "substitution {k} missing");
        }
        assert!(yaml.contains("} else if (${default_remote_id} != 0) {"));
        assert!(!yaml.contains("fallback_password") && !yaml.contains("\n  ap:"), "no fallback hotspot");
        for key in ["wifi_ssid", "wifi_password", "api_encryption_key"] {
            assert!(yaml.contains(&format!("!secret {key}")), "secret {key} missing");
        }
        for (name, _) in &FILES[1..] {
            assert!(yaml.contains(&format!("- {name}")), "include {name} missing");
        }
    }
}
