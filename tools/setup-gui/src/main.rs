//! Lumaro setup: a wizard that takes a new user from a box of parts to a working bridge.
//!
//! Parts → computer check (ESPHome) → Wi-Fi → flash nRF52840 → flash ESP32 → wiring → Home Assistant

mod esphome;
mod job;
mod secrets;
mod serial;
mod sys;
mod uf2;

use eframe::egui::{self, Color32, RichText};
use job::{Job, State};
use secrets::Secrets;
use std::time::{Duration, Instant};

const WIRING: &str = include_str!("../assets/wiring.txt");
const REPO: &str = "https://github.com/TobiNow/lindby-lumaro-bridge";

const STEPS: &[&str] = &["Parts", "Computer", "Wi-Fi", "Flash nRF52840", "Flash ESP32", "Wiring", "Home Assistant"];

struct Part {
    name: &'static str,
    note: &'static str,
    required: bool,
}

const PARTS: &[Part] = &[
    Part { name: "ESP32-S3 board", note: "Wi-Fi + ESPHome, e.g. diymore ESP32-S3 N16R8", required: true },
    Part { name: "Pro Micro nRF52840", note: "the transmitter; nice!nano clone, also sold as \"SuperMini nRF52840\"", required: true },
    Part { name: "nRF24L01+ module", note: "the receiver; the version with an external antenna (PA+LNA) works well", required: true },
    Part { name: "12 jumper wires, female–female", note: "4 for the nRF52840, 8 for the nRF24", required: true },
    Part { name: "USB-C data cable", note: "a charge-only cable can't flash", required: true },
    Part { name: "USB power supply, 5 V 1 A", note: "for the finished box", required: true },
    Part { name: "Tweezers or a short wire", note: "to tap RST to GND on the Pro Micro", required: true },
    Part { name: "A Lindby Lumaro lamp and its remote", note: "the box learns the remote by listening", required: true },
    Part { name: "10–100 µF capacitor", note: "optional, across the nRF24's VCC and GND", required: false },
    Part { name: "Box", note: "optional", required: false },
];

/// (from, to, note)
const WIRES: &[(&str, &str, &str)] = &[
    ("ESP32 GPIO 17", "Pro Micro 008", "commands to the transmitter"),
    ("ESP32 GPIO 18", "Pro Micro 006", "answers from the transmitter"),
    ("ESP32 GND", "Pro Micro GND", ""),
    ("ESP32 3V3", "Pro Micro RAW", "power (battery input)"),
    ("ESP32 3V3", "nRF24 VCC", "3.3 V only, never 5 V"),
    ("ESP32 GND", "nRF24 GND", ""),
    ("ESP32 GPIO 9", "nRF24 CE", ""),
    ("ESP32 GPIO 10", "nRF24 CSN", ""),
    ("ESP32 GPIO 12", "nRF24 SCK", ""),
    ("ESP32 GPIO 11", "nRF24 MOSI", ""),
    ("ESP32 GPIO 13", "nRF24 MISO", ""),
    ("ESP32 GPIO 14", "nRF24 IRQ", "not used yet, connect anyway"),
];

struct App {
    step: usize,
    parts: Vec<bool>,
    checks: Vec<sys::Check>,
    esphome_version: Option<String>,
    install: Option<Job>,
    secrets: Secrets,
    had_key: bool,
    show_pw: bool,
    saved: Option<Secrets>,
    save_error: Option<String>,
    compile: Option<Job>,
    drives: Vec<uf2::Drive>,
    ports: Vec<serial::Port>,
    last_scan: Instant,
    nrf: Option<Job>,
    esp_port: String,
    upload: Option<Job>,
    watch: Option<Job>,
    wires: Vec<bool>,
}

impl App {
    fn new() -> App {
        let mut secrets = Secrets::load(&esphome::secrets_path());
        let had_key = !secrets.api_key.is_empty();
        secrets.fill_keys();
        let mut a = App {
            step: 0,
            parts: vec![false; PARTS.len()],
            checks: Vec::new(),
            esphome_version: None,
            install: None,
            secrets,
            had_key,
            show_pw: false,
            saved: None,
            save_error: None,
            compile: None,
            drives: Vec::new(),
            ports: Vec::new(),
            last_scan: Instant::now() - Duration::from_secs(10),
            nrf: None,
            esp_port: String::new(),
            upload: None,
            watch: None,
            wires: vec![false; WIRES.len()],
        };
        a.recheck();
        a
    }

    fn recheck(&mut self) {
        self.checks = sys::checks();
        self.esphome_version = esphome::installed();
    }

    fn esphome_ready(&self) -> bool {
        self.esphome_version.as_deref() == Some(esphome::VERSION)
    }

    fn poll(&mut self) {
        for j in [&mut self.install, &mut self.compile, &mut self.nrf, &mut self.upload, &mut self.watch]
            .into_iter()
            .flatten()
        {
            j.poll();
        }
        if let Some(j) = &self.install {
            if !j.running() && self.esphome_version.is_none() {
                self.esphome_version = esphome::installed();
            }
        }
        // USB drives and ports, once a second on the flashing pages
        if (self.step == 3 || self.step == 4) && self.last_scan.elapsed() > Duration::from_secs(1) {
            self.last_scan = Instant::now();
            self.drives = uf2::find();
            self.ports = serial::list();
            if self.step == 4 && !self.ports.iter().any(|p| p.path == self.esp_port) {
                self.esp_port = self
                    .ports
                    .iter()
                    .find(|p| serial::looks_like_esp(p))
                    .or_else(|| self.ports.iter().find(|p| !serial::is_nrf(p)))
                    .map(|p| p.path.clone())
                    .unwrap_or_default();
            }
        }
    }

    fn busy(&self) -> bool {
        [&self.install, &self.nrf, &self.upload, &self.watch].iter().any(|j| j.as_ref().is_some_and(|j| j.running()))
    }

    fn can_go_next(&self) -> Result<(), &'static str> {
        match self.step {
            0 if !PARTS.iter().zip(&self.parts).all(|(p, &h)| h || !p.required) => {
                Err("Tick every part that isn't optional.")
            }
            1 if self.checks.iter().any(|c| c.ok == Some(false)) => Err("Fix the red points first."),
            1 if !self.esphome_ready() => Err("Install ESPHome first."),
            2 if self.saved.is_none() => Err("Save the Wi-Fi details first."),
            _ => Ok(()),
        }
    }

    fn step_done(&self, i: usize) -> bool {
        match i {
            0 => self.can_go_next_at(0),
            1 => self.esphome_ready() && !self.checks.iter().any(|c| c.ok == Some(false)),
            2 => self.saved.is_some(),
            3 => self.nrf.as_ref().is_some_and(|j| j.ok()),
            4 => self.upload.as_ref().is_some_and(|j| j.ok()),
            5 => self.wires.iter().all(|&w| w),
            _ => false,
        }
    }

    fn can_go_next_at(&self, step: usize) -> bool {
        step == 0 && PARTS.iter().zip(&self.parts).all(|(p, &h)| h || !p.required)
    }

    // ---- pages --------------------------------------------------------------------------------

    fn page_parts(&mut self, ui: &mut egui::Ui) {
        ui.heading("What you need");
        ui.label("Tick what you have. The flashing steps only need the boards and a USB cable; the wiring comes later.");
        ui.add_space(8.0);
        for (i, p) in PARTS.iter().enumerate() {
            ui.horizontal(|ui| {
                let name = if p.required { RichText::new(p.name).strong() } else { RichText::new(p.name) };
                ui.checkbox(&mut self.parts[i], name);
                ui.label(RichText::new(p.note).weak());
            });
        }
        ui.add_space(8.0);
        ui.label("Not needed: the 5 V adapter board for the nRF24 (it is powered from the ESP32's 3V3).");
    }

    fn page_computer(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        ui.heading("Your computer");
        ui.label("The ESP32 firmware is built here with ESPHome, with your Wi-Fi details and a key of its own.");
        ui.add_space(8.0);
        for c in &self.checks {
            ui.horizontal(|ui| {
                status_icon(ui, c.ok);
                ui.label(RichText::new(c.name).strong());
                ui.label(&c.detail);
            });
            if let Some(fix) = &c.fix {
                ui.indent(c.name, |ui| {
                    ui.label("Run this in a terminal:");
                    command_box(ui, fix);
                });
            }
        }
        if ui.button("Check again").clicked() {
            self.recheck();
        }
        ui.separator();
        ui.horizontal(|ui| {
            status_icon(ui, Some(self.esphome_ready()));
            ui.label(RichText::new("ESPHome").strong());
            match &self.esphome_version {
                Some(v) if v == esphome::VERSION => ui.label(format!("{v} installed")),
                Some(v) => ui.label(format!("{v} installed, this firmware was tested with {}", esphome::VERSION)),
                None => ui.label("not installed yet"),
            };
        });
        ui.label(format!(
            "Installed into {} (about 300 MB, plus about 1 GB of compiler on the first build). \
             Nothing is installed system-wide; delete the folder to remove it.",
            sys::data_dir().display()
        ));
        let blocked = self.checks.iter().any(|c| c.ok == Some(false)) || self.busy();
        let label = if self.esphome_version.is_some() { "Reinstall ESPHome" } else { "Install ESPHome" };
        if (!self.esphome_ready() || self.install.is_some())
            && ui.add_enabled(!blocked, egui::Button::new(label)).clicked()
        {
            self.esphome_version = None;
            self.install = Some(Job::spawn(ctx, esphome::install));
        }
        job_view(ui, "install", &self.install);
    }

    fn page_wifi(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        ui.heading("Wi-Fi");
        ui.label("The box joins this network. The ESP32 only works with 2.4 GHz Wi-Fi.");
        ui.add_space(8.0);
        egui::Grid::new("wifi").num_columns(2).spacing([12.0, 8.0]).show(ui, |ui| {
            ui.label("Wi-Fi name (SSID)");
            ui.horizontal(|ui| {
                ui.add(egui::TextEdit::singleline(&mut self.secrets.ssid).desired_width(260.0));
                if ui.button("Use current").on_hover_text("the Wi-Fi this computer is on (NetworkManager)").clicked() {
                    if let Some(s) = sys::current_ssid() {
                        self.secrets.ssid = s;
                    }
                }
            });
            ui.end_row();
            ui.label("Password");
            ui.horizontal(|ui| {
                ui.add(egui::TextEdit::singleline(&mut self.secrets.password).password(!self.show_pw).desired_width(260.0));
                ui.checkbox(&mut self.show_pw, "show");
            });
            ui.end_row();
        });
        ui.add_space(8.0);
        if self.had_key {
            ui.label("The Home Assistant encryption key from your last setup is kept, so Home Assistant keeps working.");
        } else {
            ui.label("A new Home Assistant encryption key was generated; you'll need it at the end.");
        }
        ui.label(
            RichText::new(format!(
                "Saved in {} (readable only by you), because ESPHome reads it from there.",
                esphome::secrets_path().display()
            ))
            .weak(),
        );
        ui.add_space(8.0);
        let problem = self.secrets.wifi_problem();
        if let Some(p) = problem {
            ui.colored_label(Color32::from_rgb(200, 120, 0), p);
        }
        let changed = self.saved.as_ref().is_some_and(|s| s.ssid != self.secrets.ssid || s.password != self.secrets.password);
        if changed {
            ui.colored_label(Color32::from_rgb(200, 120, 0), "Changed since saving: save again to rebuild.");
        }
        let compiling = self.compile.as_ref().is_some_and(|j| j.running());
        if ui
            .add_enabled(problem.is_none() && !compiling && self.esphome_ready(), egui::Button::new("Save and build the firmware"))
            .clicked()
        {
            self.save_error = None;
            match self.secrets.save(&esphome::secrets_path()) {
                Ok(()) => {
                    self.saved = Some(self.secrets.clone());
                    self.had_key = true;
                    self.upload = None;
                    self.compile = Some(Job::spawn(ctx, esphome::compile));
                }
                Err(e) => self.save_error = Some(format!("Could not save: {e}")),
            }
        }
        if let Some(e) = &self.save_error {
            ui.colored_label(Color32::RED, e);
        }
        if self.compile.is_some() {
            ui.label("The build runs in the background: you can go on and flash the nRF52840 meanwhile.");
        }
        job_view(ui, "compile", &self.compile);
    }

    fn page_nrf(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        ui.heading("Flash the Pro Micro nRF52840 (transmitter)");
        ui.label("Nothing is wired yet: the board is on its own.");
        ui.add_space(4.0);
        numbered(
            ui,
            &[
                "Plug only the Pro Micro into this computer with the USB-C cable.",
                "Tap RST to GND twice quickly (tweezers or a wire across the two pins). Its LED pulses and a USB drive appears, e.g. NICENANO.",
                "If your desktop doesn't open the drive by itself, open it once in the file manager.",
                "Press Flash.",
            ],
        );
        ui.add_space(8.0);
        let busy = self.busy();
        if self.drives.is_empty() {
            ui.horizontal(|ui| {
                ui.spinner();
                ui.label("Waiting for the bootloader drive …");
            });
        }
        for d in self.drives.clone() {
            ui.group(|ui| {
                ui.label(RichText::new(format!("Drive: {}", d.mount.display())).strong());
                let model = d.info.lines().find(|l| l.starts_with("Model")).unwrap_or("");
                let sd = d.info.lines().find(|l| l.starts_with("SoftDevice")).unwrap_or("SoftDevice: ?");
                ui.label(format!("{model}   {sd}"));
                match uf2::check_softdevice(&d.info) {
                    Ok(()) => {
                        if ui.add_enabled(!busy, egui::Button::new("Flash")).clicked() {
                            self.nrf = Some(Job::spawn(ctx, move |log| uf2::flash(log, &d)));
                        }
                    }
                    Err(e) => {
                        ui.colored_label(Color32::RED, e);
                    }
                }
            });
        }
        ui.horizontal(|ui| {
            ui.label(RichText::new("Already flashed?").weak());
            if ui.add_enabled(!busy, egui::Button::new("Check again")).clicked() {
                self.nrf = Some(Job::spawn(ctx, |log| {
                    log.line("Asking the transmitter over USB …");
                    uf2::check_running()
                }));
            }
        });
        job_view(ui, "nrf", &self.nrf);
        if self.nrf.as_ref().is_some_and(|j| j.ok()) {
            ui.label(RichText::new("Done. Unplug the Pro Micro.").strong());
        }
    }

    fn page_esp(&mut self, ui: &mut egui::Ui, ctx: &egui::Context) {
        ui.heading("Flash the ESP32-S3");
        numbered(
            ui,
            &[
                "Unplug the Pro Micro.",
                "Plug the ESP32-S3 into this computer. On boards with two USB-C ports use the one marked COM (USB-serial).",
                "Choose its port and press Flash.",
            ],
        );
        ui.add_space(8.0);
        match &self.compile {
            None => {
                ui.colored_label(Color32::from_rgb(200, 120, 0), "Save the Wi-Fi details first (step Wi-Fi).");
            }
            Some(j) if j.running() => {
                ui.horizontal(|ui| {
                    ui.spinner();
                    ui.label("The firmware is still building …");
                });
            }
            Some(j) if !j.ok() => {
                ui.colored_label(Color32::RED, "The build failed: see the step Wi-Fi.");
            }
            _ => {}
        }
        let built = self.compile.as_ref().is_some_and(|j| j.ok());
        ui.horizontal(|ui| {
            ui.label("Port");
            let sel = self.ports.iter().find(|p| p.path == self.esp_port);
            let text = sel.map(port_label).unwrap_or_else(|| "no port found".into());
            egui::ComboBox::from_id_salt("port").width(460.0).selected_text(text).show_ui(ui, |ui| {
                for p in &self.ports {
                    ui.selectable_value(&mut self.esp_port, p.path.clone(), port_label(p));
                }
            });
        });
        if self.ports.iter().any(|p| p.path == self.esp_port && serial::is_nrf(p)) {
            ui.colored_label(Color32::RED, "That is the Pro Micro, not the ESP32.");
        }
        let busy = self.busy();
        let ok_port = !self.esp_port.is_empty() && !self.ports.iter().any(|p| p.path == self.esp_port && serial::is_nrf(p));
        ui.horizontal(|ui| {
            if ui.add_enabled(built && ok_port && !busy, egui::Button::new("Flash")).clicked() {
                let port = self.esp_port.clone();
                self.watch = None;
                self.upload = Some(Job::spawn(ctx, move |log| esphome::upload(log, &port)));
            }
            let flashed = self.upload.as_ref().is_some_and(|j| j.ok());
            if ui
                .add_enabled(flashed && ok_port && !busy, egui::Button::new("Check Wi-Fi"))
                .on_hover_text("restarts the ESP32 and watches its log until it has an IP address")
                .clicked()
            {
                let port = self.esp_port.clone();
                self.watch = Some(Job::spawn(ctx, move |log| serial::esp_watch_wifi(log, &port, 60)));
            }
        });
        if let Some(j) = &self.upload {
            if matches!(j.state, State::Failed(_))
                && (j.log_contains("Failed to connect") || j.log_contains("No serial data") || j.log_contains("Timed out"))
            {
                ui.group(|ui| {
                    ui.label(RichText::new("The ESP32 didn't answer. Put it into download mode:").strong());
                    numbered(ui, &["Hold the BOOT button.", "Tap RST (or EN).", "Release BOOT.", "Press Flash again."]);
                });
            }
        }
        job_view(ui, "upload", &self.upload);
        job_view(ui, "watch", &self.watch);
        if self.upload.as_ref().is_some_and(|j| j.ok()) {
            ui.label(RichText::new("Flashed. Unplug the ESP32 before wiring.").strong());
        }
    }

    fn page_wiring(&mut self, ui: &mut egui::Ui) {
        ui.heading("Wiring");
        ui.colored_label(Color32::from_rgb(200, 120, 0), "Unplug both boards from USB before you start.");
        ui.label("Pin names on the nRF24 are drawn by name, not in the module's order: go by the labels on your module.");
        ui.add_space(6.0);
        egui::ScrollArea::horizontal().id_salt("diagram").show(ui, |ui| {
            ui.label(RichText::new(WIRING).monospace().size(12.0));
        });
        ui.add_space(6.0);
        ui.label(RichText::new("Tick each wire when it is in place:").strong());
        egui::Grid::new("wires").num_columns(3).spacing([16.0, 4.0]).striped(true).show(ui, |ui| {
            for (i, (a, b, note)) in WIRES.iter().enumerate() {
                ui.checkbox(&mut self.wires[i], *a);
                ui.label(format!("→  {b}"));
                ui.label(RichText::new(*note).weak());
                ui.end_row();
            }
        });
        ui.add_space(8.0);
        ui.group(|ui| {
            ui.label(RichText::new("Important").strong().color(Color32::RED));
            ui.label(RichText::new("• Never plug USB into the Pro Micro while RAW is wired to the ESP32. Its charger would push about 4.2 V into the ESP32's 3.3 V. To reflash it, take the RAW wire off first.").strong().color(Color32::RED));
            ui.label("• Power the nRF24 from 3V3 only.");
            ui.label("• Optional: a 10–100 µF capacitor right at the nRF24's VCC/GND (minus to GND).");
        });
    }

    fn page_ha(&mut self, ui: &mut egui::Ui) {
        ui.heading("Home Assistant");
        numbered(
            ui,
            &[
                "Plug the ESP32 (port COM) into the USB power supply. The box starts and joins your Wi-Fi.",
                "In Home Assistant open Settings → Devices & services. \"lumaro-bridge\" should show up as discovered (ESPHome). Press Add/Configure.",
                "When asked for the encryption key, paste the key below.",
                "Not discovered? Add integration → ESPHome → host lumaro-bridge.local (or its IP address from the step Flash ESP32).",
            ],
        );
        ui.add_space(6.0);
        ui.horizontal(|ui| {
            ui.label("Encryption key:");
            ui.label(RichText::new(&self.secrets.api_key).monospace());
            if ui.button("Copy").clicked() {
                ui.ctx().copy_text(self.secrets.api_key.clone());
            }
        });
        ui.add_space(10.0);
        ui.label(RichText::new("Teach the box your remote").strong());
        numbered(
            ui,
            &[
                "On the device page press \"Lamp 1 learn remote\". The text \"Learn status\" says what to do.",
                "On the lamp's remote tap the lamp's group ON button (e.g. G2 ON) about once a second, always the same button.",
                "Stop when Learn status says \"Lamp 1 learned: …\" (3 steps).",
                "Switch Lamp 1 on and off once. If slider and lamp disagree, press \"Lamp 1 resync\".",
            ],
        );
        ui.label("Learning only listens: nothing is paired and your remote keeps working. Up to 4 lamps (slots 1–4).");
        ui.add_space(10.0);
        ui.horizontal(|ui| {
            ui.label("More:");
            ui.hyperlink_to("README and documentation", REPO);
        });
        ui.label(RichText::new(format!("The fallback hotspot \"Lumaro Bridge Fallback\" (if the Wi-Fi is unreachable) has the password {}.", self.secrets.fallback_password)).weak());
    }
}

impl eframe::App for App {
    fn logic(&mut self, ctx: &egui::Context, _frame: &mut eframe::Frame) {
        self.poll();
        if self.step == 3 || self.step == 4 {
            ctx.request_repaint_after(Duration::from_millis(500));
        }
    }

    fn ui(&mut self, ui: &mut egui::Ui, _frame: &mut eframe::Frame) {
        let ctx = &ui.ctx().clone();

        egui::Panel::left("steps").resizable(false).exact_size(190.0).show(ui, |ui| {
            ui.add_space(10.0);
            ui.label(RichText::new("Lumaro bridge setup").heading());
            ui.label(RichText::new("unofficial, not affiliated with Lindby").weak().small());
            ui.add_space(10.0);
            for (i, name) in STEPS.iter().enumerate() {
                let mark = if self.step_done(i) { "✔" } else { " " };
                let text = RichText::new(format!("{mark}  {}. {name}", i + 1));
                let text = if i == self.step { text.strong().color(ui.visuals().strong_text_color()) } else { text };
                if ui.selectable_label(i == self.step, text).clicked() {
                    self.step = i;
                    self.last_scan = Instant::now() - Duration::from_secs(10);
                }
            }
        });

        egui::Panel::bottom("nav").show(ui, |ui| {
            ui.add_space(6.0);
            ui.horizontal(|ui| {
                if ui.add_enabled(self.step > 0, egui::Button::new("◀ Back")).clicked() {
                    self.step -= 1;
                }
                let last = self.step + 1 == STEPS.len();
                ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                    if !last {
                        let next = self.can_go_next();
                        let label = if (self.step == 3 || self.step == 4) && !self.step_done(self.step) {
                            "Skip ▶"
                        } else {
                            "Next ▶"
                        };
                        let r = ui.add_enabled(next.is_ok(), egui::Button::new(label));
                        if let Err(why) = next {
                            ui.label(RichText::new(why).weak());
                        }
                        if r.clicked() {
                            self.step += 1;
                            self.last_scan = Instant::now() - Duration::from_secs(10);
                        }
                    }
                });
            });
            ui.add_space(6.0);
        });

        egui::CentralPanel::default().show(ui, |ui| {
            egui::ScrollArea::vertical().auto_shrink([false, false]).show(ui, |ui| match self.step {
                0 => self.page_parts(ui),
                1 => self.page_computer(ui, ctx),
                2 => self.page_wifi(ui, ctx),
                3 => self.page_nrf(ui, ctx),
                4 => self.page_esp(ui, ctx),
                5 => self.page_wiring(ui),
                _ => self.page_ha(ui),
            });
        });
    }
}

// ---- widgets ------------------------------------------------------------------------------------

fn status_icon(ui: &mut egui::Ui, ok: Option<bool>) {
    match ok {
        Some(true) => ui.colored_label(Color32::from_rgb(40, 160, 60), "✔"),
        Some(false) => ui.colored_label(Color32::RED, "✖"),
        None => ui.colored_label(Color32::from_rgb(200, 120, 0), "⚠"),
    };
}

fn command_box(ui: &mut egui::Ui, text: &str) {
    ui.horizontal(|ui| {
        egui::Frame::group(ui.style()).show(ui, |ui| {
            ui.label(RichText::new(text).monospace());
        });
        if ui.button("Copy").clicked() {
            ui.ctx().copy_text(text.lines().next().unwrap_or("").to_string());
        }
    });
}

fn numbered(ui: &mut egui::Ui, items: &[&str]) {
    for (i, t) in items.iter().enumerate() {
        ui.horizontal_wrapped(|ui| {
            ui.label(RichText::new(format!("{}.", i + 1)).strong());
            ui.label(*t);
        });
    }
}

fn port_label(p: &serial::Port) -> String {
    format!("{}  ({})", p.name, p.dev)
}

fn job_view(ui: &mut egui::Ui, id: &str, job: &Option<Job>) {
    let Some(j) = job else { return };
    ui.add_space(6.0);
    match &j.state {
        State::Running => {
            ui.horizontal(|ui| {
                ui.spinner();
                ui.label(j.lines.last().map(|l| l.chars().take(110).collect::<String>()).unwrap_or_default());
            });
        }
        State::Ok(s) => {
            ui.colored_label(Color32::from_rgb(40, 160, 60), format!("✔ {s}"));
        }
        State::Failed(e) => {
            ui.colored_label(Color32::RED, format!("✖ {e}"));
        }
    }
    let open = matches!(j.state, State::Failed(_));
    egui::CollapsingHeader::new("Details").id_salt(id).default_open(open).show(ui, |ui| {
        egui::ScrollArea::vertical().id_salt(id).max_height(220.0).stick_to_bottom(true).show(ui, |ui| {
            let start = j.lines.len().saturating_sub(500);
            for l in &j.lines[start..] {
                ui.label(RichText::new(l).monospace().size(11.0));
            }
        });
        if ui.button("Copy log").clicked() {
            ui.ctx().copy_text(j.lines.join("\n"));
        }
    });
}

fn main() -> eframe::Result {
    let opts = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default()
            .with_title("Lumaro bridge setup (unofficial)")
            .with_app_id("lumaro-setup")
            .with_inner_size([1060.0, 760.0])
            .with_min_inner_size([760.0, 520.0]),
        ..Default::default()
    };
    eframe::run_native("Lumaro setup", opts, Box::new(|_cc| Ok(Box::new(App::new()))))
}
