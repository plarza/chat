//! A picture's BlurHash (blurha.sh): a blur of it in some 30 letters, sent with the picture.

const DIGITS: &[u8; 83] = b"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz#$%*+,-.:;=?@[]^_{|}~";

fn digits(mut n: u32, count: u32, out: &mut String) {
    let start = out.len();
    for _ in 0..count {
        out.insert(start, DIGITS[(n % 83) as usize] as char);
        n /= 83;
    }
}

fn linear(v: u8) -> f32 {
    let v = f32::from(v) / 255.0;
    if v <= 0.04045 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) }
}

fn srgb(v: f32) -> u32 {
    let v = v.clamp(0.0, 1.0);
    let v = if v <= 0.0031308 { v * 12.92 } else { 1.055 * v.powf(1.0 / 2.4) - 0.055 };
    (v * 255.0 + 0.5) as u32
}

/// Of a small copy of the picture, 32 pixels across at most: four bytes a pixel, the last unread.
pub fn encode(rgba: &[u8], width: usize, height: usize) -> Option<String> {
    if width == 0 || height == 0 || width.max(height) > 256 || rgba.len() < width * height * 4 {
        return None;
    }
    // More detail along the longer side.
    let (across, down) = if width >= height { (4, 3) } else { (3, 4) };
    let pixels: Vec<[f32; 3]> = rgba.chunks_exact(4).take(width * height).map(|p| [linear(p[0]), linear(p[1]), linear(p[2])]).collect();
    let mut factors = Vec::with_capacity(across * down);
    for j in 0..down {
        for i in 0..across {
            let mut sum = [0f32; 3];
            for (n, p) in pixels.iter().enumerate() {
                let (x, y) = ((n % width) as f32, (n / width) as f32);
                let basis = (std::f32::consts::PI * i as f32 * x / width as f32).cos() * (std::f32::consts::PI * j as f32 * y / height as f32).cos();
                for (s, v) in sum.iter_mut().zip(p) {
                    *s += basis * v;
                }
            }
            let scale = if i + j == 0 { 1.0 } else { 2.0 } / (width * height) as f32;
            factors.push(sum.map(|s| s * scale));
        }
    }
    let mut out = String::with_capacity(28);
    digits((across - 1 + (down - 1) * 9) as u32, 1, &mut out);
    let most = factors[1..].iter().flatten().fold(0f32, |m, v| m.max(v.abs()));
    let step = ((most * 166.0 - 0.5).floor().clamp(0.0, 82.0)) as u32;
    digits(step, 1, &mut out);
    let [r, g, b] = factors[0].map(srgb);
    digits(r << 16 | g << 8 | b, 4, &mut out);
    let most = (step + 1) as f32 / 166.0;
    for f in &factors[1..] {
        let [r, g, b] = f.map(|v| ((v / most).abs().sqrt().copysign(v) * 9.0 + 9.5).floor().clamp(0.0, 18.0) as u32);
        digits(r * 361 + g * 19 + b, 2, &mut out);
    }
    Some(out)
}

#[test]
fn a_plain_picture_and_an_uneven_one() {
    // One colour: nothing but it. #FF0000 is 16711680, "TI:j" in base 83.
    let red: Vec<u8> = [255, 0, 0, 255].repeat(16 * 16);
    let hash = encode(&red, 16, 16).unwrap();
    assert_eq!((hash.len(), &hash[..1], &hash[2..6]), (28, "L", "TI:j"));
    let split: Vec<u8> = (0..32 * 16).flat_map(|n| if n % 32 < 16 { [255, 255, 255, 255] } else { [0, 0, 0, 255] }).collect();
    let hash = encode(&split, 32, 16).unwrap();
    // Light on the left: the first factor across is well above the middle (9, 9, 9: "fQ").
    assert!(hash.len() == 28 && &hash[6..8] != "fQ");
    assert_eq!(encode(&split, 16, 32).unwrap().len(), 28);
    assert_eq!(encode(&[], 0, 0), None);
}
