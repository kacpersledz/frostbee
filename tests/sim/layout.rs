// SPDX-License-Identifier: MIT
use mcuboot_sys::{c, AreaDesc, FlashId};
use simflash::{Flash, SimFlash, SimMultiFlash};

const PRIMARY: usize = 0x11000;
const SECONDARY: usize = 0x81000;
const SIZE: usize = 0x70000;
const MAGIC: [u8; 16] = [
    0x77, 0xc2, 0x95, 0xf3, 0x60, 0xd2, 0xef, 0x7f,
    0x35, 0x52, 0x50, 0x0f, 0x2c, 0xb6, 0x79, 0x80,
];

fn stage(f: &mut SimMultiFlash, image: &[u8]) {
    let dev = f.get_mut(&0).unwrap();
    dev.erase(SECONDARY, SIZE).unwrap();
    dev.write(SECONDARY, image).unwrap();
    dev.write(SECONDARY + SIZE - 16, &MAGIC).unwrap();
}

fn boot(f: &mut SimMultiFlash, areas: &AreaDesc, expected: &[u8]) -> i32 {
    let mut count = 0;
    assert!(c::boot_go(f, areas, Some(&mut count), None, false).success());
    let mut bytes = vec![0; expected.len()];
    f[&0].read(PRIMARY, &mut bytes).unwrap();
    assert_eq!(bytes.iter().zip(expected).position(|(a,b)| a != b), None);
    -count
}

fn sweep(start: &SimMultiFlash, areas: &AreaDesc, expected: &[u8]) {
    let count = boot(&mut start.clone(), areas, expected);
    assert!(count > 0);
    println!("Interrupting at all {count} flash operations");
    for i in 1..=count {
        let mut f = start.clone();
        let mut stop = i;
        assert!(c::boot_go(&mut f, areas, Some(&mut stop), None, false).interrupted());
        boot(&mut f, areas, expected);
    }
}

fn flash_image(path: &str) -> Vec<u8> {
    let mut image = std::fs::read(path).unwrap();
    // ECDSA signatures vary in length. Complete the last flash word with erased bytes.
    image.resize((image.len() + 3) & !3, 0xff);
    image
}

fn main() {
    let mut dev = SimFlash::new(vec![4096; 256], 4, 0xff);
    let mut areas = AreaDesc::new();
    areas.add_flash_sectors(0, &dev);
    areas.add_image(PRIMARY, SIZE, FlashId::Image0, 0);
    areas.add_image(SECONDARY, SIZE, FlashId::Image1, 0);
    let old = flash_image("old.bin");
    let new = flash_image("new.bin");
    dev.write(PRIMARY, &old).unwrap();
    let mut f = SimMultiFlash::new();
    f.insert(0, dev);
    for offset in [512, new.len() - 8] {
        let mut corrupt = new.clone();
        corrupt[offset] ^= 1;
        stage(&mut f, &corrupt);
        boot(&mut f, &areas, &old);
    }
    for cycle in 0..3 {
        stage(&mut f, &new);
        if cycle == 0 { sweep(&f, &areas, &new); }
        boot(&mut f, &areas, &new);
        if cycle == 0 { sweep(&f, &areas, &old); }
        boot(&mut f, &areas, &old);
    }
    stage(&mut f, &new);
    boot(&mut f, &areas, &new);
    f.get_mut(&0).unwrap().write(SECONDARY - 24, &[1,255,255,255]).unwrap();
    for _ in 0..3 { boot(&mut f, &areas, &new); }
}
