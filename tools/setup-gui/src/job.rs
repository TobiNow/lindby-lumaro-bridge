//! Background jobs (installing, building, flashing) with a live log for the GUI.

use std::io::Read;
use std::process::{Command, Stdio};
use std::sync::mpsc::{channel, Receiver, Sender};

enum Msg {
    Line(String),
    Done(Result<String, String>),
}

/// Handed to a job: sends log lines to the window.
#[derive(Clone)]
pub struct Log {
    tx: Sender<Msg>,
    ctx: eframe::egui::Context,
}

impl Log {
    pub fn line(&self, s: impl Into<String>) {
        let _ = self.tx.send(Msg::Line(s.into()));
        self.ctx.request_repaint();
    }
}

pub enum State {
    Running,
    Ok(String),
    Failed(String),
}

pub struct Job {
    rx: Receiver<Msg>,
    pub lines: Vec<String>,
    pub state: State,
}

impl Job {
    pub fn spawn<F>(ctx: &eframe::egui::Context, f: F) -> Job
    where
        F: FnOnce(&Log) -> Result<String, String> + Send + 'static,
    {
        let (tx, rx) = channel();
        let log = Log { tx: tx.clone(), ctx: ctx.clone() };
        let ctx2 = ctx.clone();
        std::thread::spawn(move || {
            let r = f(&log);
            let _ = tx.send(Msg::Done(r));
            ctx2.request_repaint();
        });
        Job { rx, lines: Vec::new(), state: State::Running }
    }

    pub fn poll(&mut self) {
        while let Ok(m) = self.rx.try_recv() {
            match m {
                Msg::Line(l) => {
                    self.lines.push(l);
                    if self.lines.len() > 6000 {
                        self.lines.drain(..1000);
                    }
                }
                Msg::Done(Ok(s)) => self.state = State::Ok(s),
                Msg::Done(Err(e)) => self.state = State::Failed(e),
            }
        }
    }

    pub fn running(&self) -> bool {
        matches!(self.state, State::Running)
    }

    pub fn ok(&self) -> bool {
        matches!(self.state, State::Ok(_))
    }

    pub fn log_contains(&self, pat: &str) -> bool {
        self.lines.iter().any(|l| l.contains(pat))
    }
}

/// Removes terminal colour codes (ESC [ ... letter).
pub fn strip_ansi(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut it = s.chars().peekable();
    while let Some(c) = it.next() {
        if c == '\x1b' {
            if it.peek() == Some(&'[') {
                it.next();
                for d in it.by_ref() {
                    if d.is_ascii_alphabetic() {
                        break;
                    }
                }
            }
        } else {
            out.push(c);
        }
    }
    out
}

/// Splits a byte stream into lines at \n or \r (progress bars use \r).
pub fn pump_lines(mut r: impl Read, mut each: impl FnMut(String)) {
    let mut buf = [0u8; 4096];
    let mut cur: Vec<u8> = Vec::new();
    loop {
        let n = match r.read(&mut buf) {
            Ok(0) | Err(_) => break,
            Ok(n) => n,
        };
        for &b in &buf[..n] {
            if b == b'\n' || b == b'\r' {
                if !cur.is_empty() {
                    each(strip_ansi(&String::from_utf8_lossy(&cur)));
                    cur.clear();
                }
            } else {
                cur.push(b);
            }
        }
    }
    if !cur.is_empty() {
        each(strip_ansi(&String::from_utf8_lossy(&cur)));
    }
}

/// Runs a program, sends its output to the log line by line, fails on a non-zero exit.
pub fn run(log: &Log, cmd: &mut Command) -> Result<(), String> {
    let shown = format!("{:?}", cmd).replace('"', "");
    log.line(format!("$ {shown}"));
    let mut child = cmd
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(|e| format!("could not start {:?}: {e}", cmd.get_program()))?;
    let out = child.stdout.take().unwrap();
    let err = child.stderr.take().unwrap();
    let l2 = log.clone();
    let t = std::thread::spawn(move || pump_lines(err, |l| l2.line(l)));
    pump_lines(out, |l| log.line(l));
    let _ = t.join();
    let st = child.wait().map_err(|e| e.to_string())?;
    if st.success() {
        Ok(())
    } else {
        Err(format!("{:?} failed ({st})", cmd.get_program()))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ansi_and_lines() {
        assert_eq!(strip_ansi("\x1b[32mINFO\x1b[0m ok"), "INFO ok");
        let mut v = Vec::new();
        pump_lines(&b"a\r\nb 10%\rb 20%\nc"[..], |l| v.push(l));
        assert_eq!(v, ["a", "b 10%", "b 20%", "c"]);
    }
}
