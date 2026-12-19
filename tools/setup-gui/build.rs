// Puts the nRF52840 transmitter firmware (UF2) into the binary. Taken from, in this order:
//   1. LUMARO_UF2=/path/to/firmware.uf2
//   2. a PlatformIO build (`pio run` in firmware/nrf52840-transmitter)
//   3. assets/transmitter.uf2 (committed copy, so a fresh clone builds without PlatformIO)
use std::path::PathBuf;

fn main() {
    let pio = PathBuf::from("../../firmware/nrf52840-transmitter/.pio/build/promicro_nrf52840/firmware.uf2");
    let bundled = PathBuf::from("assets/transmitter.uf2");
    println!("cargo:rerun-if-env-changed=LUMARO_UF2");
    println!("cargo:rerun-if-changed={}", pio.display());
    println!("cargo:rerun-if-changed={}", bundled.display());
    let src = match std::env::var_os("LUMARO_UF2") {
        Some(p) => PathBuf::from(p),
        None if pio.exists() => pio,
        None => bundled,
    };
    let data = std::fs::read(&src).unwrap_or_else(|e| {
        panic!(
            "\n\nThe nRF52840 firmware is missing: {} ({e}).\n\
             Build it:  cd firmware/nrf52840-transmitter && pio run\n\
             or point LUMARO_UF2 at a firmware.uf2.\n\n",
            src.display()
        )
    });
    if data.len() < 512 || !data.len().is_multiple_of(512) || &data[0..4] != b"UF2\n" {
        panic!("{} is not a UF2 file", src.display());
    }
    let out = PathBuf::from(std::env::var("OUT_DIR").unwrap()).join("transmitter.uf2");
    std::fs::write(out, data).unwrap();
}
