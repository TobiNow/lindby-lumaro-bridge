//! Paths and checks of the computer (Python, serial permissions, disk space).

use std::path::PathBuf;
use std::process::Command;

/// Everything the tool installs or writes lives here (delete the folder to remove it all).
pub fn data_dir() -> PathBuf {
    let base = std::env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .filter(|p| p.is_absolute())
        .unwrap_or_else(|| home().join(".local/share"));
    base.join("lumaro-setup")
}

pub fn home() -> PathBuf {
    std::env::var_os("HOME").map(PathBuf::from).unwrap_or_else(|| PathBuf::from("/tmp"))
}

pub struct Check {
    pub name: &'static str,
    /// Some(true) ok, Some(false) blocks the setup, None warning only
    pub ok: Option<bool>,
    pub detail: String,
    /// command or hint for the user to fix it
    pub fix: Option<String>,
}

pub const MIN_PYTHON: (u32, u32) = (3, 11);

pub fn checks() -> Vec<Check> {
    vec![check_python(), check_serial_group(), check_disk()]
}

fn distro_hint() -> &'static str {
    "Arch: sudo pacman -S python\nDebian/Ubuntu: sudo apt install python3 python3-venv\nFedora: sudo dnf install python3"
}

fn check_python() -> Check {
    let out = Command::new("python3")
        .args(["-c", "import sys, venv, ensurepip; print('%d.%d' % sys.version_info[:2])"])
        .output();
    let name = "Python 3 with venv";
    match out {
        Err(_) => Check { name, ok: Some(false), detail: "python3 not found".into(), fix: Some(distro_hint().into()) },
        Ok(o) if !o.status.success() => Check {
            name,
            ok: Some(false),
            detail: "python3 found, but the venv/ensurepip module is missing".into(),
            fix: Some(distro_hint().into()),
        },
        Ok(o) => {
            let v = String::from_utf8_lossy(&o.stdout).trim().to_string();
            let mut it = v.split('.').map(|x| x.parse::<u32>().unwrap_or(0));
            let ver = (it.next().unwrap_or(0), it.next().unwrap_or(0));
            if ver >= MIN_PYTHON {
                Check { name, ok: Some(true), detail: format!("Python {v}"), fix: None }
            } else {
                Check {
                    name,
                    ok: Some(false),
                    detail: format!("Python {v} is too old, ESPHome needs {}.{} or newer", MIN_PYTHON.0, MIN_PYTHON.1),
                    fix: Some(distro_hint().into()),
                }
            }
        }
    }
}

fn group_names() -> Vec<(String, u32)> {
    std::fs::read_to_string("/etc/group")
        .unwrap_or_default()
        .lines()
        .filter_map(|l| {
            let f: Vec<&str> = l.split(':').collect();
            Some((f.first()?.to_string(), f.get(2)?.parse().ok()?))
        })
        .collect()
}

/// The group that owns serial ports: from a plugged-in port, else uucp (Arch) or dialout.
pub fn serial_group() -> String {
    use std::os::unix::fs::MetadataExt;
    let groups = group_names();
    if let Ok(rd) = std::fs::read_dir("/dev") {
        for e in rd.flatten() {
            let n = e.file_name().to_string_lossy().to_string();
            if n.starts_with("ttyACM") || n.starts_with("ttyUSB") {
                if let Ok(m) = e.metadata() {
                    if let Some((g, _)) = groups.iter().find(|(_, id)| *id == m.gid()) {
                        if g != "root" {
                            return g.clone();
                        }
                    }
                }
            }
        }
    }
    let has = |n: &str| groups.iter().any(|(g, _)| g == n);
    if has("dialout") || !has("uucp") { "dialout".into() } else { "uucp".into() }
}

fn check_serial_group() -> Check {
    let g = serial_group();
    // groups of this login session (a new membership needs a new login)
    let mine = Command::new("id")
        .arg("-nG")
        .output()
        .map(|o| String::from_utf8_lossy(&o.stdout).to_string())
        .unwrap_or_default();
    let name = "Access to USB serial ports";
    if mine.split_whitespace().any(|x| x == g) {
        Check { name, ok: Some(true), detail: format!("you are in the group \"{g}\""), fix: None }
    } else {
        Check {
            name,
            ok: Some(false),
            detail: format!("you are not in the group \"{g}\", so the boards can't be flashed"),
            fix: Some(format!("sudo usermod -aG {g} $USER\nthen log out and back in (or reboot) and start this tool again")),
        }
    }
}

fn check_disk() -> Check {
    let dir = data_dir();
    let _ = std::fs::create_dir_all(&dir);
    let name = "Free disk space";
    let free_kb = Command::new("df")
        .args(["-Pk"])
        .arg(&dir)
        .output()
        .ok()
        .and_then(|o| {
            let s = String::from_utf8_lossy(&o.stdout).to_string();
            s.lines().nth(1)?.split_whitespace().nth(3)?.parse::<u64>().ok()
        });
    match free_kb {
        Some(kb) if kb >= 3 * 1024 * 1024 => Check {
            name,
            ok: Some(true),
            detail: format!("{:.1} GB free in {}", kb as f64 / 1048576.0, dir.display()),
            fix: None,
        },
        Some(kb) => Check {
            name,
            ok: None,
            detail: format!(
                "only {:.1} GB free in {}; ESPHome and its compiler need about 3 GB",
                kb as f64 / 1048576.0,
                dir.display()
            ),
            fix: None,
        },
        None => Check { name, ok: None, detail: "could not check".into(), fix: None },
    }
}

/// SSID of the Wi-Fi this computer is connected to (NetworkManager only).
pub fn current_ssid() -> Option<String> {
    let o = Command::new("nmcli").args(["-t", "-f", "active,ssid", "dev", "wifi"]).output().ok()?;
    String::from_utf8_lossy(&o.stdout)
        .lines()
        .find_map(|l| l.strip_prefix("yes:").map(|s| s.replace("\\:", ":")))
        .filter(|s| !s.is_empty())
}

/// Random bytes from the kernel.
pub fn random_bytes(n: usize) -> Vec<u8> {
    use std::io::Read;
    let mut v = vec![0u8; n];
    std::fs::File::open("/dev/urandom").and_then(|mut f| f.read_exact(&mut v)).expect("/dev/urandom");
    v
}
