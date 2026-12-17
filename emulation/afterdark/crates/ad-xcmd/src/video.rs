//! Classic QuickTime video sample decoders used by the movie window.
//!
//! The Pyramids CD uses `cvid` (Apple Compact Video / Cinepak) for its
//! `V001`-`V016` movies and `rle ` (QuickTime Animation) for `Check`.  Both
//! codecs decode into an RGB24 frame buffer that the QuickTime layer maps onto
//! the emulated GWorld palette.

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum VideoCodec {
    Cinepak,
    Animation,
}

#[derive(Debug, Clone)]
struct CinepakStrip {
    v4: Box<[[u8; 12]; 256]>,
    v1: Box<[[u8; 12]; 256]>,
}

impl Default for CinepakStrip {
    fn default() -> Self {
        Self {
            v4: Box::new([[0u8; 12]; 256]),
            v1: Box::new([[0u8; 12]; 256]),
        }
    }
}

#[derive(Debug)]
pub(crate) struct CinepakState {
    strips: Vec<CinepakStrip>,
    frame: Vec<u8>,
}

#[derive(Debug)]
pub(crate) struct AnimationState {
    frame: Vec<u8>,
}

#[derive(Debug)]
pub(crate) enum VideoDecoder {
    Cinepak(CinepakState),
    Animation(AnimationState),
}

impl VideoDecoder {
    pub(crate) fn new(codec: VideoCodec, width: usize, height: usize) -> Self {
        let pixels = width.max(1).saturating_mul(height.max(1));
        match codec {
            VideoCodec::Cinepak => Self::Cinepak(CinepakState {
                strips: (0..32).map(|_| CinepakStrip::default()).collect(),
                frame: vec![0u8; pixels.saturating_mul(3)],
            }),
            VideoCodec::Animation => Self::Animation(AnimationState {
                frame: vec![0u8; pixels.saturating_mul(3)],
            }),
        }
    }

    pub(crate) fn reset(&mut self, width: usize, height: usize) {
        let pixels = width.max(1).saturating_mul(height.max(1));
        match self {
            VideoDecoder::Cinepak(state) => {
                for strip in &mut state.strips {
                    strip.v4.fill([0u8; 12]);
                    strip.v1.fill([0u8; 12]);
                }
                state.frame.resize(pixels.saturating_mul(3), 0);
                state.frame.fill(0);
            }
            VideoDecoder::Animation(state) => {
                state.frame.resize(pixels.saturating_mul(3), 0);
                state.frame.fill(0);
            }
        }
    }

    pub(crate) fn frame(&self) -> &[u8] {
        match self {
            VideoDecoder::Cinepak(state) => &state.frame,
            VideoDecoder::Animation(state) => &state.frame,
        }
    }

    pub(crate) fn decode(
        &mut self,
        sample: &[u8],
        width: usize,
        height: usize,
        depth: u16,
    ) -> bool {
        if width == 0 || height == 0 {
            return false;
        }
        match self {
            VideoDecoder::Cinepak(state) => {
                let needed = width.saturating_mul(height).saturating_mul(3);
                if state.frame.len() != needed {
                    state.frame.resize(needed, 0);
                }
                decode_cinepak(sample, width, height, state)
            }
            VideoDecoder::Animation(state) => {
                let needed = width.saturating_mul(height).saturating_mul(3);
                if state.frame.len() != needed {
                    state.frame.resize(needed, 0);
                }
                decode_qtrle(sample, width, height, depth, &mut state.frame)
            }
        }
    }
}

fn be16(b: &[u8], off: usize) -> Option<u16> {
    b.get(off..off + 2)
        .map(|v| u16::from_be_bytes([v[0], v[1]]))
}
fn be24(b: &[u8], off: usize) -> Option<usize> {
    let v = b.get(off..off + 3)?;
    Some((usize::from(v[0]) << 16) | (usize::from(v[1]) << 8) | usize::from(v[2]))
}
fn be32(b: &[u8], off: usize) -> Option<u32> {
    b.get(off..off + 4)
        .map(|v| u32::from_be_bytes([v[0], v[1], v[2], v[3]]))
}

fn clamp_u8(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

fn decode_cinepak_codebook(codebook: &mut [[u8; 12]; 256], chunk_id: u8, data: &[u8]) {
    let n = if chunk_id & 0x04 != 0 { 4 } else { 6 };
    let mut flag = 0u32;
    let mut mask = 0u32;
    let mut p = 0usize;
    for entry in codebook.iter_mut() {
        if chunk_id & 0x01 != 0 {
            mask >>= 1;
            if mask == 0 {
                if p + 4 > data.len() {
                    break;
                }
                flag = u32::from_be_bytes([data[p], data[p + 1], data[p + 2], data[p + 3]]);
                p += 4;
                mask = 0x8000_0000;
            }
        }
        let update = chunk_id & 0x01 == 0 || (flag & mask) != 0;
        if !update {
            continue;
        }
        if p + n > data.len() {
            break;
        }
        let mut out = [0u8; 12];
        if n == 4 {
            for k in 0..4 {
                let r = data[p];
                p += 1;
                out[k * 3] = r;
                out[k * 3 + 1] = r;
                out[k * 3 + 2] = r;
            }
        } else {
            let mut r = [0u8; 4];
            r.copy_from_slice(&data[p..p + 4]);
            p += 4;
            let u = data[p] as i8;
            let v = data[p + 1] as i8;
            p += 2;
            let ui = i32::from(u);
            let vi = i32::from(v);
            for k in 0..4 {
                let base = i32::from(r[k]);
                out[k * 3] = clamp_u8(base + vi * 2);
                out[k * 3 + 1] = clamp_u8(base - (ui >> 1) - vi);
                out[k * 3 + 2] = clamp_u8(base + ui * 2);
            }
        }
        *entry = out;
    }
}

fn write_codebook_block(
    frame: &mut [u8],
    width: usize,
    height: usize,
    x: usize,
    y: usize,
    block: &[u8; 12],
) {
    // Four two-by-two pixel quadrants: TL, TR, BL, BR.
    for q in 0..4 {
        let qx = x + (q & 1) * 2;
        let qy = y + (q >> 1) * 2;
        let rgb = &block[q * 3..q * 3 + 3];
        for dy in 0..2 {
            let py = qy + dy;
            if py >= height {
                continue;
            }
            for dx in 0..2 {
                let px = qx + dx;
                if px >= width {
                    continue;
                }
                let at = (py * width + px) * 3;
                if at + 3 <= frame.len() {
                    frame[at..at + 3].copy_from_slice(rgb);
                }
            }
        }
    }
}

fn write_v4_block(
    frame: &mut [u8],
    width: usize,
    height: usize,
    x: usize,
    y: usize,
    cbs: [&[u8; 12]; 4],
) {
    // Each V4 codebook is a 2x2 pixel block; cbs = TL, TR, BL, BR.
    let quadrants = [(0usize, 0usize), (2, 0), (0, 2), (2, 2)];
    for (idx, (ox, oy)) in quadrants.iter().enumerate() {
        let cb = cbs[idx];
        let block: [u8; 12] = *cb;
        for dy in 0..2 {
            let py = y + oy + dy;
            if py >= height {
                continue;
            }
            for dx in 0..2 {
                let px = x + ox + dx;
                if px >= width {
                    continue;
                }
                let src = (dy * 2 + dx) * 3;
                let at = (py * width + px) * 3;
                if at + 3 <= frame.len() && src + 3 <= 12 {
                    frame[at..at + 3].copy_from_slice(&block[src..src + 3]);
                }
            }
        }
    }
}

fn decode_cinepak_vectors(
    frame: &mut [u8],
    width: usize,
    height: usize,
    strip: &CinepakStrip,
    chunk_id: u8,
    data: &[u8],
    x1: usize,
    y1: usize,
    x2: usize,
    y2: usize,
) -> bool {
    let mut flag = 0u32;
    let mut mask = 0u32;
    let mut p = 0usize;
    let mut y = y1;
    while y < y2 {
        let mut x = x1;
        while x < x2 {
            if chunk_id & 0x01 != 0 {
                mask >>= 1;
                if mask == 0 {
                    if p + 4 > data.len() {
                        return false;
                    }
                    flag = u32::from_be_bytes([data[p], data[p + 1], data[p + 2], data[p + 3]]);
                    p += 4;
                    mask = 0x8000_0000;
                }
            }
            if chunk_id & 0x01 == 0 || (flag & mask) != 0 {
                if chunk_id & 0x02 == 0 {
                    mask >>= 1;
                    if mask == 0 {
                        if p + 4 > data.len() {
                            return false;
                        }
                        flag = u32::from_be_bytes([
                            data[p],
                            data[p + 1],
                            data[p + 2],
                            data[p + 3],
                        ]);
                        p += 4;
                        mask = 0x8000_0000;
                    }
                }
                if chunk_id & 0x02 != 0 || (flag & mask) == 0 {
                    if p >= data.len() {
                        return false;
                    }
                    let idx = usize::from(data[p]);
                    p += 1;
                    let block = &strip.v1[idx];
                    write_codebook_block(frame, width, height, x, y, block);
                } else if (flag & mask) != 0 {
                    if p + 4 > data.len() {
                        return false;
                    }
                    let i0 = usize::from(data[p]);
                    let i1 = usize::from(data[p + 1]);
                    let i2 = usize::from(data[p + 2]);
                    let i3 = usize::from(data[p + 3]);
                    p += 4;
                    write_v4_block(
                        frame,
                        width,
                        height,
                        x,
                        y,
                        [&strip.v4[i0], &strip.v4[i1], &strip.v4[i2], &strip.v4[i3]],
                    );
                }
            }
            x += 4;
        }
        y += 4;
    }
    true
}

fn decode_cinepak_strip(
    frame: &mut [u8],
    width: usize,
    height: usize,
    strip: &mut CinepakStrip,
    data: &[u8],
    x1: usize,
    y1: usize,
    x2: usize,
    y2: usize,
) -> bool {
    if x2 > width || y2 > height || x1 >= x2 || y1 >= y2 {
        return false;
    }
    let mut p = 0usize;
    while p + 4 <= data.len() {
        let chunk_id = data[p];
        let Some(size) = be24(data, p + 1) else {
            return false;
        };
        if size < 4 {
            return false;
        }
        p += 4;
        let chunk_size = (size - 4).min(data.len() - p);
        let payload = &data[p..p + chunk_size];
        match chunk_id {
            0x20 | 0x21 | 0x24 | 0x25 => {
                decode_cinepak_codebook(&mut strip.v4, chunk_id, payload);
            }
            0x22 | 0x23 | 0x26 | 0x27 => {
                decode_cinepak_codebook(&mut strip.v1, chunk_id, payload);
            }
            0x30 | 0x31 | 0x32 => {
                return decode_cinepak_vectors(
                    frame, width, height, strip, chunk_id, payload, x1, y1, x2, y2,
                );
            }
            _ => {}
        }
        p += chunk_size;
    }
    false
}

fn decode_cinepak(sample: &[u8], width: usize, height: usize, state: &mut CinepakState) -> bool {
    if sample.len() < 10 {
        return false;
    }
    let frame_flags = sample[0];
    let Some(encoded_size) = be24(sample, 1) else {
        return false;
    };
    if encoded_size == 0 || encoded_size > sample.len() {
        return false;
    }
    let Some(num_strips) = be16(sample, 8) else {
        return false;
    };
    let num_strips = usize::from(num_strips).min(32);
    if num_strips == 0 || sample.len() < 10 + num_strips * 12 {
        return false;
    }
    let mut p = 10usize;
    let mut y0 = 0usize;
    for i in 0..num_strips {
        if p + 12 > sample.len() {
            return false;
        }
        let id = sample[p];
        let Some(strip_total) = be24(sample, p + 1) else {
            return false;
        };
        if strip_total < 12 {
            return false;
        }
        let Some(y1_raw) = be16(sample, p + 4) else {
            return false;
        };
        let Some(x1_raw) = be16(sample, p + 6) else {
            return false;
        };
        let Some(y2_raw) = be16(sample, p + 8) else {
            return false;
        };
        let Some(x2_raw) = be16(sample, p + 10) else {
            return false;
        };
        let (y1, y2) = if y1_raw == 0 {
            (y0, y0.saturating_add(usize::from(y2_raw)))
        } else {
            (usize::from(y1_raw), usize::from(y2_raw))
        };
        let x1 = usize::from(x1_raw);
        let x2 = if x2_raw == 0 {
            width
        } else {
            usize::from(x2_raw)
        };
        let strip_size = strip_total - 12;
        p += 12;
        let end = p.saturating_add(strip_size).min(sample.len());
        let strip_data = &sample[p..end];
        p = end;
        let _ = id;
        if i > 0 && frame_flags & 0x01 == 0 {
            let previous = state.strips[i - 1].clone();
            state.strips[i] = previous;
        }
        if !decode_cinepak_strip(
            &mut state.frame,
            width,
            height,
            &mut state.strips[i],
            strip_data,
            x1,
            y1,
            x2,
            y2,
        ) {
            return false;
        }
        y0 = y2;
    }
    true
}

fn qtrle_put_index(frame: &mut [u8], width: usize, height: usize, idx: usize, value: u8) {
    let y = idx / width;
    let x = idx % width;
    if y >= height {
        return;
    }
    let at = (y * width + x) * 3;
    if at + 3 <= frame.len() {
        // 8-bit Animation samples are palette indexes.  The helper has no
        // palette resource in these files; a greyscale mapping keeps the
        // image visible and deterministic.
        frame[at] = value;
        frame[at + 1] = value;
        frame[at + 2] = value;
    }
}

fn decode_qtrle(
    sample: &[u8],
    width: usize,
    height: usize,
    depth: u16,
    frame: &mut [u8],
) -> bool {
    if sample.len() < 8 {
        return false;
    }
    let Some(size_raw) = be32(sample, 0) else {
        return false;
    };
    let _size = (size_raw & 0x3FFF_FFFF) as usize;
    let Some(header) = be16(sample, 4) else {
        return false;
    };
    let (start_line, lines, mut p) = if header & 0x0008 != 0 {
        if sample.len() < 14 {
            return false;
        }
        let Some(start) = be16(sample, 6) else {
            return false;
        };
        let Some(h) = be16(sample, 10) else {
            return false;
        };
        (usize::from(start), usize::from(h), 14usize)
    } else {
        (0usize, height, 6usize)
    };
    if start_line >= height || lines == 0 || start_line + lines > height {
        return false;
    }
    match depth {
        8 | 40 => {
            let mut row = start_line;
            for _ in 0..lines {
                if p >= sample.len() {
                    break;
                }
                let skip = sample[p];
                p += 1;
                let mut col = if skip == 0 {
                    0isize
                } else {
                    (isize::from(skip) - 1) * 4
                };
                while p < sample.len() {
                    let code = sample[p] as i8;
                    p += 1;
                    if code == -1 {
                        break;
                    }
                    if p >= sample.len() {
                        return false;
                    }
                    if code == 0 {
                        let extra = sample[p];
                        p += 1;
                        col += (isize::from(extra) - 1) * 4;
                    } else if code < 0 {
                        let count = usize::from((-code) as u8);
                        if p + 4 > sample.len() {
                            return false;
                        }
                        let values = [sample[p], sample[p + 1], sample[p + 2], sample[p + 3]];
                        p += 4;
                        for _ in 0..count {
                            for value in values {
                                if col >= 0 && (col as usize) < width {
                                    let idx = row * width + col as usize;
                                    qtrle_put_index(frame, width, height, idx, value);
                                }
                                col += 1;
                            }
                        }
                    } else {
                        let count = usize::from(code as u8) * 4;
                        if p + count > sample.len() {
                            return false;
                        }
                        for value in &sample[p..p + count] {
                            if col >= 0 && (col as usize) < width {
                                let idx = row * width + col as usize;
                                qtrle_put_index(frame, width, height, idx, *value);
                            }
                            col += 1;
                        }
                        p += count;
                    }
                }
                row += 1;
            }
            true
        }
        16 => {
            let mut row = start_line;
            for _ in 0..lines {
                if p >= sample.len() {
                    break;
                }
                let skip = sample[p];
                p += 1;
                let mut col = if skip == 0 {
                    0isize
                } else {
                    (isize::from(skip) - 1) * 2
                };
                while p < sample.len() {
                    let code = sample[p] as i8;
                    p += 1;
                    if code == -1 {
                        break;
                    }
                    if p >= sample.len() {
                        return false;
                    }
                    if code == 0 {
                        let extra = sample[p];
                        p += 1;
                        col += (isize::from(extra) - 1) * 2;
                    } else if code < 0 {
                        let count = usize::from((-code) as u8);
                        if p + 2 > sample.len() {
                            return false;
                        }
                        let v = u16::from_be_bytes([sample[p], sample[p + 1]]);
                        p += 2;
                        let r = ((v >> 10) & 0x1f) as u8 * 8;
                        let g = ((v >> 5) & 0x1f) as u8 * 8;
                        let b = (v & 0x1f) as u8 * 8;
                        for _ in 0..count {
                            if col >= 0 && (col as usize) < width {
                                let at = (row * width + col as usize) * 3;
                                if at + 3 <= frame.len() {
                                    frame[at] = r;
                                    frame[at + 1] = g;
                                    frame[at + 2] = b;
                                }
                            }
                            col += 1;
                        }
                    } else {
                        let count = usize::from(code as u8);
                        if p + count * 2 > sample.len() {
                            return false;
                        }
                        for _ in 0..count {
                            let v = u16::from_be_bytes([sample[p], sample[p + 1]]);
                            p += 2;
                            let r = ((v >> 10) & 0x1f) as u8 * 8;
                            let g = ((v >> 5) & 0x1f) as u8 * 8;
                            let b = (v & 0x1f) as u8 * 8;
                            if col >= 0 && (col as usize) < width {
                                let at = (row * width + col as usize) * 3;
                                if at + 3 <= frame.len() {
                                    frame[at] = r;
                                    frame[at + 1] = g;
                                    frame[at + 2] = b;
                                }
                            }
                            col += 1;
                        }
                    }
                }
                row += 1;
            }
            true
        }
        24 => {
            let mut row = start_line;
            for _ in 0..lines {
                if p >= sample.len() {
                    break;
                }
                let skip = sample[p];
                p += 1;
                let mut col = if skip == 0 {
                    0isize
                } else {
                    (isize::from(skip) - 1) * 3
                };
                while p < sample.len() {
                    let code = sample[p] as i8;
                    p += 1;
                    if code == -1 {
                        break;
                    }
                    if p >= sample.len() {
                        return false;
                    }
                    if code == 0 {
                        let extra = sample[p];
                        p += 1;
                        col += (isize::from(extra) - 1) * 3;
                    } else if code < 0 {
                        let count = usize::from((-code) as u8);
                        if p + 3 > sample.len() {
                            return false;
                        }
                        let rgb = [sample[p], sample[p + 1], sample[p + 2]];
                        p += 3;
                        for _ in 0..count {
                            if col >= 0 && (col as usize) < width {
                                let at = (row * width + col as usize) * 3;
                                if at + 3 <= frame.len() {
                                    frame[at..at + 3].copy_from_slice(&rgb);
                                }
                            }
                            col += 1;
                        }
                    } else {
                        let count = usize::from(code as u8);
                        if p + count * 3 > sample.len() {
                            return false;
                        }
                        for _ in 0..count {
                            let rgb = [sample[p], sample[p + 1], sample[p + 2]];
                            p += 3;
                            if col >= 0 && (col as usize) < width {
                                let at = (row * width + col as usize) * 3;
                                if at + 3 <= frame.len() {
                                    frame[at..at + 3].copy_from_slice(&rgb);
                                }
                            }
                            col += 1;
                        }
                    }
                }
                row += 1;
            }
            true
        }
        32 => {
            let mut row = start_line;
            for _ in 0..lines {
                if p >= sample.len() {
                    break;
                }
                let skip = sample[p];
                p += 1;
                let mut col = if skip == 0 {
                    0isize
                } else {
                    (isize::from(skip) - 1) * 4
                };
                while p < sample.len() {
                    let code = sample[p] as i8;
                    p += 1;
                    if code == -1 {
                        break;
                    }
                    if p >= sample.len() {
                        return false;
                    }
                    if code == 0 {
                        let extra = sample[p];
                        p += 1;
                        col += (isize::from(extra) - 1) * 4;
                    } else if code < 0 {
                        let count = usize::from((-code) as u8);
                        if p + 4 > sample.len() {
                            return false;
                        }
                        let rgb = [sample[p + 1], sample[p + 2], sample[p + 3]];
                        p += 4;
                        for _ in 0..count {
                            if col >= 0 && (col as usize) < width {
                                let at = (row * width + col as usize) * 3;
                                if at + 3 <= frame.len() {
                                    frame[at..at + 3].copy_from_slice(&rgb);
                                }
                            }
                            col += 1;
                        }
                    } else {
                        let count = usize::from(code as u8);
                        if p + count * 4 > sample.len() {
                            return false;
                        }
                        for _ in 0..count {
                            let rgb = [sample[p + 1], sample[p + 2], sample[p + 3]];
                            p += 4;
                            if col >= 0 && (col as usize) < width {
                                let at = (row * width + col as usize) * 3;
                                if at + 3 <= frame.len() {
                                    frame[at..at + 3].copy_from_slice(&rgb);
                                }
                            }
                            col += 1;
                        }
                    }
                }
                row += 1;
            }
            true
        }
        _ => false,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn qtrle_8bpp_run_and_raw_decode() {
        // One 8-pixel row: skip=1, rle_code=-2 (repeat 4 indexes twice),
        // indexes [10,20,30,40], end-of-line (-1).
        let sample = [
            0, 0, 0, 13, 0, 8, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0xFE, 10, 20, 30, 40, 0xFF,
        ];
        let mut dec = VideoDecoder::new(VideoCodec::Animation, 8, 1);
        assert!(dec.decode(&sample, 8, 1, 8));
        let f = dec.frame();
        let vals: Vec<u8> = (0..8).map(|x| f[x * 3]).collect();
        assert_eq!(vals, vec![10, 20, 30, 40, 10, 20, 30, 40]);
    }

    #[test]
    fn cinepak_rejects_truncated_samples() {
        let mut dec = VideoDecoder::new(VideoCodec::Cinepak, 16, 16);
        assert!(!dec.decode(&[], 16, 16, 24));
        assert!(!dec.decode(&[0u8; 8], 16, 16, 24));
        assert!(!dec.decode(&[0u8; 32], 16, 16, 24));
    }
}
