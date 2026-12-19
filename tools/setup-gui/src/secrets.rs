//! secrets.yaml for the ESPHome build: Wi-Fi from the user, keys generated once and kept.

use std::io::Write;
use std::os::unix::fs::OpenOptionsExt;
use std::path::Path;

#[derive(Clone, Default)]
pub struct Secrets {
    pub ssid: String,
    pub password: String,
    pub fallback_password: String,
    pub api_key: String,
}

pub fn base64(data: &[u8]) -> String {
    const T: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut s = String::new();
    for c in data.chunks(3) {
        let n = (c[0] as u32) << 16 | (*c.get(1).unwrap_or(&0) as u32) << 8 | *c.get(2).unwrap_or(&0) as u32;
        for i in 0..4 {
            if i <= c.len() {
                s.push(T[(n >> (18 - 6 * i) & 63) as usize] as char);
            } else {
                s.push('=');
            }
        }
    }
    s
}

/// YAML double-quoted string.
pub fn quote(s: &str) -> String {
    let mut o = String::from("\"");
    for c in s.chars() {
        match c {
            '"' => o.push_str("\\\""),
            '\\' => o.push_str("\\\\"),
            c if (c as u32) < 0x20 || c == '\u{7f}' => o.push_str(&format!("\\x{:02x}", c as u32)),
            c => o.push(c),
        }
    }
    o.push('"');
    o
}

/// Reverse of `quote` (only what `quote` writes).
pub fn unquote(s: &str) -> Option<String> {
    let s = s.trim().strip_prefix('"')?.strip_suffix('"')?;
    let mut o = String::new();
    let mut it = s.chars();
    while let Some(c) = it.next() {
        if c != '\\' {
            o.push(c);
            continue;
        }
        match it.next()? {
            'x' => {
                let h: String = it.by_ref().take(2).collect();
                o.push(char::from_u32(u32::from_str_radix(&h, 16).ok()?)?);
            }
            c => o.push(c),
        }
    }
    Some(o)
}

impl Secrets {
    /// Keys that don't exist yet are generated.
    pub fn fill_keys(&mut self) {
        if self.api_key.is_empty() {
            self.api_key = base64(&crate::sys::random_bytes(32));
        }
        if self.fallback_password.len() < 8 {
            const A: &[u8] = b"abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
            self.fallback_password =
                crate::sys::random_bytes(16).iter().map(|b| A[*b as usize % A.len()] as char).collect();
        }
    }

    pub fn to_yaml(&self) -> String {
        format!(
            "# Written by lumaro-setup. Keep this file private.\n\
             wifi_ssid: {}\nwifi_password: {}\nfallback_password: {}\napi_encryption_key: {}\n",
            quote(&self.ssid),
            quote(&self.password),
            quote(&self.fallback_password),
            quote(&self.api_key)
        )
    }

    pub fn from_yaml(text: &str) -> Secrets {
        let mut s = Secrets::default();
        for l in text.lines() {
            let Some((k, v)) = l.split_once(':') else { continue };
            let Some(v) = unquote(v) else { continue };
            match k.trim() {
                "wifi_ssid" => s.ssid = v,
                "wifi_password" => s.password = v,
                "fallback_password" => s.fallback_password = v,
                "api_encryption_key" => s.api_key = v,
                _ => {}
            }
        }
        s
    }

    pub fn load(path: &Path) -> Secrets {
        std::fs::read_to_string(path).map(|t| Secrets::from_yaml(&t)).unwrap_or_default()
    }

    /// Written readable by the owner only.
    pub fn save(&self, path: &Path) -> std::io::Result<()> {
        if let Some(d) = path.parent() {
            std::fs::create_dir_all(d)?;
        }
        let _ = std::fs::remove_file(path);
        let mut f = std::fs::OpenOptions::new().write(true).create_new(true).mode(0o600).open(path)?;
        f.write_all(self.to_yaml().as_bytes())?;
        f.sync_all()
    }

    /// Empty string if fine, else what is wrong.
    pub fn wifi_problem(&self) -> Option<&'static str> {
        if self.ssid.is_empty() {
            Some("Enter the name of your Wi-Fi.")
        } else if self.ssid.len() > 32 {
            Some("A Wi-Fi name has at most 32 bytes.")
        } else if !self.password.is_empty() && self.password.len() < 8 {
            Some("A WPA password has at least 8 characters (leave it empty for an open network).")
        } else if self.password.len() > 63 {
            Some("A WPA password has at most 63 characters.")
        } else {
            None
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn base64_known() {
        assert_eq!(base64(b""), "");
        assert_eq!(base64(b"f"), "Zg==");
        assert_eq!(base64(b"fo"), "Zm8=");
        assert_eq!(base64(b"foo"), "Zm9v");
        assert_eq!(base64(&[0xFF; 32]).len(), 44);
    }

    #[test]
    fn round_trip() {
        let mut s = Secrets {
            ssid: "My \"Wi-Fi\" \\ #1: ü".into(),
            password: "pa:ss'word\twith tab".into(),
            ..Default::default()
        };
        s.fill_keys();
        assert_eq!(s.api_key.len(), 44);
        assert!(s.fallback_password.len() >= 8);
        let t = Secrets::from_yaml(&s.to_yaml());
        assert_eq!(t.ssid, s.ssid);
        assert_eq!(t.password, s.password);
        assert_eq!(t.api_key, s.api_key);
        assert_eq!(t.fallback_password, s.fallback_password);
    }
}
