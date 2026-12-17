//! QuickTime Movie Toolbox support for the XCMD host.
//!
//! Classic HyperCard externals call QuickTime through the register-based
//! `_QuickTimeDispatch` trap (`$AAAA`), with the selector in D0.W and Pascal
//! style arguments on the stack.  This module keeps a small movie database in
//! host memory, parses the classic `moov`/`mvhd`/`trak`/`tkhd` atoms from the
//! movie's data fork or a resource-fork `moov` resource, and implements the
//! subset of the Movie Toolbox used by HyperCard's movie commands and the
//! QuickTime Tools externals.

use crate::XcmdState;
use crate::video::{VideoCodec, VideoDecoder};
use ad_m68k::Registers;
use ad_toolbox::{Toolbox, port};
use ad_toolbox::quickdraw::Rect;
use std::collections::{BTreeMap, HashMap};
use std::path::{Path, PathBuf};

/// Selector numbers for `_QuickTimeDispatch` (`$AAAA`).  The numbers match
/// the dispatch table values in classic QuickTime (TrapInfo names them).
#[allow(dead_code)]
pub mod sel {
    pub const ENTER_MOVIES: u16 = 1;
    pub const EXIT_MOVIES: u16 = 2;
    pub const GET_MOVIES_ERROR: u16 = 3;
    pub const GET_MOVIES_STICKY_ERROR: u16 = 4;
    pub const GET_MOVIE_ACTIVE: u16 = 0x0A;
    pub const GET_MOVIE_GWORLD: u16 = 0x15;
    pub const SET_MOVIE_GWORLD: u16 = 0x16;
    pub const DISPOSE_MOVIE: u16 = 0x23;
    pub const GET_MOVIE_CREATION_TIME: u16 = 0x26;
    pub const GET_MOVIE_MODIFICATION_TIME: u16 = 0x27;
    pub const GET_MOVIE_TIME_SCALE: u16 = 0x29;
    pub const SET_MOVIE_TIME_SCALE: u16 = 0x2A;
    pub const GET_MOVIE_DURATION: u16 = 0x2B;
    pub const GET_MOVIE_RATE: u16 = 0x2C;
    pub const SET_MOVIE_RATE: u16 = 0x2D;
    pub const GET_MOVIE_VOLUME: u16 = 0x2E;
    pub const SET_MOVIE_VOLUME: u16 = 0x2F;
    pub const GET_MOVIE_MATRIX: u16 = 0x31;
    pub const SET_MOVIE_MATRIX: u16 = 0x32;
    pub const GET_MOVIE_PREVIEW_TIME: u16 = 0x33;
    pub const SET_MOVIE_PREVIEW_TIME: u16 = 0x34;
    pub const GET_MOVIE_POSTER_TIME: u16 = 0x35;
    pub const SET_MOVIE_POSTER_TIME: u16 = 0x36;
    pub const SET_MOVIE_PREFERRED_RATE: u16 = 0xF4;
    pub const SET_MOVIE_PREFERRED_VOLUME: u16 = 0xF6;
    pub const GET_MOVIE_SELECTION: u16 = 0x37;
    pub const SET_MOVIE_SELECTION: u16 = 0x38;
    pub const GET_MOVIE_TIME: u16 = 0x39;
    pub const SET_MOVIE_TIME: u16 = 0x3C;
    pub const SET_MOVIE_TIME_VALUE: u16 = 0x3D;
    pub const GET_MOVIE_TRACK_COUNT: u16 = 0x3F;
    pub const GET_MOVIE_TRACK: u16 = 0x40;
    pub const GET_TRACK_ENABLED: u16 = 0x45;
    pub const SET_TRACK_ENABLED: u16 = 0x46;
    pub const GET_TRACK_DURATION: u16 = 0x4B;
    pub const GET_TRACK_OFFSET: u16 = 0x4C;
    pub const GET_TRACK_DIMENSIONS: u16 = 0x5D;
    pub const GET_MEDIA_TIME_SCALE: u16 = 0x68;
    pub const GET_MEDIA_DURATION: u16 = 0x6A;
    pub const SET_MOVIE_BOX: u16 = 0xFA;
    pub const START_MOVIE: u16 = 0x0B;
    pub const STOP_MOVIE: u16 = 0x0C;
    pub const GO_TO_BEGINNING: u16 = 0x0D;
    pub const GO_TO_END: u16 = 0x0E;
    pub const SET_MOVIE_ACTIVE: u16 = 0x09;
    pub const PREROLL_MOVIE: u16 = 0x06;
    pub const GET_MOVIE_PREVIEW_MODE: u16 = 0x0F;
    pub const SET_MOVIE_PREVIEW_MODE: u16 = 0x10;
    pub const SHOW_MOVIE_POSTER: u16 = 0x11;
    pub const GET_MOVIE_TIME_BASE: u16 = 0x12;
    pub const GET_MOVIE_PICT: u16 = 0x1D;
    pub const UPDATE_MOVIE: u16 = 0x1F;
    pub const CALL_ME_WHEN: u16 = 0xB8;
    pub const NEW_CALLBACK: u16 = 0xEB;
    pub const DISPOSE_CALLBACK: u16 = 0xEC;
    pub const CONVERT_TIME_SCALE: u16 = 0xB7;
    pub const CLOSE_MOVIE_FILE: u16 = 0xD5;
    pub const NEW_MOVIE_FROM_FILE: u16 = 0xF0;
    pub const NEW_MOVIE_FROM_HANDLE: u16 = 0xF1;
    pub const GET_MOVIE_PREFERRED_RATE: u16 = 0xF3;
    pub const GET_MOVIE_PREFERRED_VOLUME: u16 = 0xF5;
    pub const GET_MOVIE_POSTER_PICT: u16 = 0xF7;
    pub const GET_MOVIE_BOX: u16 = 0xF9;
    pub const NEW_MOVIE: u16 = 0x187;
    pub const NEW_MOVIE_TRACK: u16 = 0x188;
    pub const NEW_MOVIE_CONTROLLER: u16 = 0x18A;
    pub const DISPOSE_MOVIE_CONTROLLER: u16 = 0x18B;
    pub const OPEN_MOVIE_FILE: u16 = 0x192;
    pub const NEW_MOVIE_FROM_DATA_FORK: u16 = 0x1B3;
}

#[derive(Debug, Default)]
pub(crate) struct QuickTimeState {
    pub initialized: bool,
    pub error: i16,
    pub movies: BTreeMap<u32, Movie>,
    pub files: BTreeMap<i16, MovieFile>,
    pub controllers: BTreeMap<u32, Controller>,
    pub callbacks: BTreeMap<u32, u32>,
    pub call_when: BTreeMap<u32, CallWhen>,
    pub videos: BTreeMap<u32, MovieVideo>,
    pub audios: BTreeMap<u32, MovieAudio>,
    /// PCM ready for ZacCard's audio device: S16LE stereo, 44100 Hz.
    pub audio_pcm: Vec<u8>,
    /// Ask ZacCard to drop queued audio (seek, pause, movie close).
    pub audio_clear: bool,
    pub next_file_ref: i16,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub(crate) enum AudioCodec {
    /// Unsigned 8-bit PCM (`raw `).
    RawU8,
    /// Signed 16-bit big-endian PCM (`twos`).
    TwosBe16,
    /// Signed 16-bit little-endian PCM (`sowt`).
    SowtLe16,
}

#[derive(Debug, Clone)]
struct AudioChunkSpec {
    offset: u64,
    size: u32,
}

#[derive(Debug, Clone)]
struct ParsedAudio {
    codec: AudioCodec,
    channels: u16,
    sample_rate: u32,
    chunks: Vec<AudioChunkSpec>,
}

#[derive(Debug)]
pub(crate) struct MovieAudio {
    pub sample_rate: u32,
    pub channels: u16,
    /// Deinterleaved source samples are stored interleaved: frames × channels.
    pub pcm: Vec<i16>,
}

impl MovieAudio {
    fn frames(&self) -> usize {
        let channels = usize::from(self.channels.max(1));
        self.pcm.len() / channels
    }

    fn sample(&self, frame: usize, channel: usize) -> i16 {
        let channels = usize::from(self.channels.max(1));
        let ch = channel.min(channels - 1);
        self.pcm
            .get(frame.saturating_mul(channels).saturating_add(ch))
            .copied()
            .unwrap_or(0)
    }
}

#[derive(Debug, Clone)]
pub(crate) struct CallWhen {
    pub cb: u32,
    pub proc: u32,
    pub refcon: u32,
    pub param1: u32,
    pub param2: u32,
    pub param3: u32,
    pub timebase: u32,
    pub owner_code: Vec<u8>,
    pub fired: bool,
}

#[derive(Debug, Clone)]
pub(crate) struct PendingCallback {
    pub cb: u32,
    pub proc: u32,
    pub refcon: u32,
    pub owner_code: Vec<u8>,
}

#[derive(Debug)]
pub(crate) struct MovieVideo {
    pub codec: VideoCodec,
    pub width: usize,
    pub height: usize,
    pub depth: u16,
    pub timescale: u32,
    pub sample_starts: Vec<u32>,
    pub sample_sizes: Vec<u32>,
    pub sample_offsets: Vec<u64>,
    pub sync_samples: Vec<usize>,
    pub data: Vec<u8>,
    pub decoder: VideoDecoder,
    pub current_sample: Option<usize>,
    pub frame_valid: bool,
}

impl MovieVideo {
    fn sample_for_time(&self, movie_time: u32, movie_timescale: u32) -> Option<usize> {
        if self.sample_sizes.is_empty() {
            return None;
        }
        let movie_scale = u64::from(movie_timescale.max(1));
        let media_scale = u64::from(self.timescale.max(1));
        let media_time = (u64::from(movie_time) * media_scale / movie_scale).min(u64::from(u32::MAX)) as u32;
        let index = self.sample_starts.partition_point(|&start| start <= media_time);
        let index = index.saturating_sub(1).min(self.sample_sizes.len() - 1);
        Some(index)
    }

    fn decode_to(&mut self, target: usize) -> bool {
        if target >= self.sample_sizes.len() {
            return false;
        }
        if self.frame_valid && self.current_sample == Some(target) {
            return true;
        }
        let mut next = None;
        if let Some(current) = self.current_sample {
            if self.frame_valid && current < target {
                next = Some(current + 1);
            }
        }
        if next.is_none() {
            let start = if self.sync_samples.is_empty() {
                target
            } else {
                self.sync_samples
                    .iter()
                    .rfind(|&&sample| sample <= target)
                    .copied()
                    .unwrap_or(0)
            };
            self.decoder.reset(self.width, self.height);
            self.current_sample = None;
            self.frame_valid = false;
            next = Some(start);
        }
        let mut index = next.unwrap_or(target);
        while index <= target {
            let Some(&offset) = self.sample_offsets.get(index) else {
                self.frame_valid = false;
                return false;
            };
            let Some(&size) = self.sample_sizes.get(index) else {
                self.frame_valid = false;
                return false;
            };
            let offset = offset as usize;
            let size = size as usize;
            let Some(end) = offset.checked_add(size) else {
                self.frame_valid = false;
                return false;
            };
            if end > self.data.len() {
                self.frame_valid = false;
                return false;
            }
            let width = self.width;
            let height = self.height;
            let depth = self.depth;
            let ok = {
                let sample = &self.data[offset..end];
                self.decoder.decode(sample, width, height, depth)
            };
            if !ok {
                self.frame_valid = false;
                return false;
            }
            self.current_sample = Some(index);
            self.frame_valid = true;
            if index == usize::MAX {
                break;
            }
            index += 1;
        }
        true
    }
}

#[derive(Debug, Clone)]
pub(crate) struct Controller {
    pub movie: u32,
    pub bounds: Rect,
}

#[derive(Debug, Clone)]
pub(crate) struct MovieFile {
    pub path: PathBuf,
}

#[derive(Debug, Clone)]
pub(crate) struct MovieTrack {
    pub ptr: u32,
    pub track_id: u32,
    pub enabled: bool,
    pub width: u32,
    pub height: u32,
    pub duration: u32,
    pub timescale: u32,
    pub media_timescale: u32,
    pub media_duration: u32,
    pub is_audio: bool,
}

#[derive(Debug, Clone)]
pub(crate) struct Movie {
    pub ptr: u32,
    pub box_rect: Rect,
    pub timescale: u32,
    pub duration: u32,
    pub rate: i32,
    pub preferred_rate: i32,
    pub volume: i16,
    pub preferred_volume: i16,
    pub preview_time: u32,
    pub preview_duration: u32,
    pub poster_time: u32,
    pub selection_time: u32,
    pub selection_duration: u32,
    pub current_time: u32,
    pub creation_time: u32,
    pub modification_time: u32,
    pub active: bool,
    pub matrix: [i32; 9],
    pub tracks: Vec<MovieTrack>,
    pub gworld_port: u32,
    pub gworld_gdh: u32,
}

impl Default for MovieTrack {
    fn default() -> Self {
        Self {
            ptr: 0,
            track_id: 0,
            enabled: true,
            width: 0,
            height: 0,
            duration: 0,
            timescale: 0,
            media_timescale: 0,
            media_duration: 0,
            is_audio: false,
        }
    }
}

#[derive(Debug, Clone)]
struct ParsedVideo {
    codec: VideoCodec,
    width: u32,
    height: u32,
    depth: u16,
    timescale: u32,
    sample_starts: Vec<u32>,
    sample_sizes: Vec<u32>,
    sample_offsets: Vec<u64>,
    sync_samples: Vec<usize>,
}

#[derive(Debug, Default, Clone)]
struct ParsedMovie {
    video: Option<ParsedVideo>,
    audio: Option<ParsedAudio>,
    box_rect: Rect,
    timescale: u32,
    duration: u32,
    rate: i32,
    volume: i16,
    preview_time: u32,
    preview_duration: u32,
    poster_time: u32,
    selection_time: u32,
    selection_duration: u32,
    current_time: u32,
    creation_time: u32,
    modification_time: u32,
    tracks: Vec<MovieTrack>,
    matrix: [i32; 9],
}

fn be_u16(b: &[u8], off: usize) -> Option<u16> {
    b.get(off..off + 2)
        .map(|v| u16::from_be_bytes([v[0], v[1]]))
}
fn be_u32(b: &[u8], off: usize) -> Option<u32> {
    b.get(off..off + 4)
        .map(|v| u32::from_be_bytes([v[0], v[1], v[2], v[3]]))
}
fn be_i32(b: &[u8], off: usize) -> Option<i32> {
    be_u32(b, off).map(|v| v as i32)
}
fn be_u64(b: &[u8], off: usize) -> Option<u64> {
    let hi = be_u32(b, off)? as u64;
    let lo = be_u32(b, off + 4)? as u64;
    Some((hi << 32) | lo)
}

struct Atom<'a> {
    typ: [u8; 4],
    body: &'a [u8],
}

fn atoms(data: &[u8]) -> Vec<Atom<'_>> {
    let mut out = Vec::new();
    let mut pos = 0usize;
    while pos + 8 <= data.len() {
        let size32 = u32::from_be_bytes([data[pos], data[pos + 1], data[pos + 2], data[pos + 3]]);
        let typ = [data[pos + 4], data[pos + 5], data[pos + 6], data[pos + 7]];
        let (size, hdr) = match size32 {
            0 => (data.len() - pos, 8usize),
            1 => {
                if pos + 16 > data.len() {
                    break;
                }
                let sz = u64::from_be_bytes([
                    data[pos + 8],
                    data[pos + 9],
                    data[pos + 10],
                    data[pos + 11],
                    data[pos + 12],
                    data[pos + 13],
                    data[pos + 14],
                    data[pos + 15],
                ]);
                if sz < 16 || sz > usize::MAX as u64 {
                    break;
                }
                (sz as usize, 16usize)
            }
            n => (n as usize, 8usize),
        };
        if size < hdr || pos.saturating_add(size) > data.len() {
            break;
        }
        out.push(Atom {
            typ,
            body: &data[pos + hdr..pos + size],
        });
        pos = pos.saturating_add(size);
        if out.len() > 4096 {
            break;
        }
    }
    out
}

fn fixed16(v: i32) -> i32 {
    // Round to nearest pixel, matching Movie Toolbox's integer track/box
    // API for the common integral values while remaining safe for fractional
    // tracks.
    let frac = v as i64;
    ((frac + 0x8000) >> 16) as i32
}

fn parse_tkhd(body: &[u8], track: &mut MovieTrack) -> Option<(i32, i32)> {
    let version = *body.first()?;
    let mut off = 4usize;
    if version == 1 {
        if body.len() < 4 + 16 + 4 + 4 + 8 + 8 + 8 + 36 + 8 {
            return None;
        }
        off += 16;
        track.track_id = be_u32(body, off)?;
        off += 4;
        off += 4;
        track.duration = be_u64(body, off)?.min(u32::MAX as u64) as u32;
        off += 8;
    } else {
        if body.len() < 84 {
            return None;
        }
        off += 8;
        track.track_id = be_u32(body, off)?;
        off += 4;
        off += 4;
        track.duration = be_u32(body, off)?;
        off += 4;
    }
    off += 8; // reserved
    if off + 8 + 36 + 8 > body.len() {
        return None;
    }
    let _layer = be_u16(body, off)?;
    let _alt = be_u16(body, off + 2)?;
    let _vol = be_u16(body, off + 4)?;
    off += 8;
    let matrix_start = off;
    let mut matrix = [0i32; 9];
    for (i, slot) in matrix.iter_mut().enumerate() {
        *slot = be_i32(body, matrix_start + i * 4)?;
    }
    off += 36;
    let w_fixed = be_i32(body, off)?;
    let h_fixed = be_i32(body, off + 4)?;
    let w = fixed16(w_fixed).max(0);
    let h = fixed16(h_fixed).max(0);
    track.width = w as u32;
    track.height = h as u32;
    let tx_fixed = matrix[6];
    let ty_fixed = matrix[7];
    Some((fixed16(tx_fixed), fixed16(ty_fixed)))
}


fn parse_stsd_video(body: &[u8]) -> Option<(VideoCodec, u32, u32, u16)> {
    if body.len() < 16 {
        return None;
    }
    let count = be_u32(body, 4)?;
    if count == 0 {
        return None;
    }
    let entry_start = 8usize;
    let entry_size = be_u32(body, entry_start)? as usize;
    if entry_size < 84 || entry_start.saturating_add(entry_size) > body.len() {
        return None;
    }
    let entry = &body[entry_start..entry_start + entry_size];
    let format = entry.get(4..8)?;
    let codec = match format {
        b"cvid" => VideoCodec::Cinepak,
        b"rle " => VideoCodec::Animation,
        _ => return None,
    };
    let width = u32::from(be_u16(entry, 32)?);
    let height = u32::from(be_u16(entry, 34)?);
    let depth = be_u16(entry, 82).unwrap_or(24);
    Some((codec, width, height, depth))
}

fn parse_stsd_audio(body: &[u8]) -> Option<(AudioCodec, u16, u32)> {
    if body.len() < 16 {
        return None;
    }
    let count = be_u32(body, 4)?;
    if count == 0 {
        return None;
    }
    let entry_start = 8usize;
    let entry_size = be_u32(body, entry_start)? as usize;
    if entry_size < 36 || entry_start.saturating_add(entry_size) > body.len() {
        return None;
    }
    let entry = &body[entry_start..entry_start + entry_size];
    let format = entry.get(4..8)?;
    let codec = match format {
        b"raw " => AudioCodec::RawU8,
        b"twos" => AudioCodec::TwosBe16,
        b"sowt" => AudioCodec::SowtLe16,
        _ => return None,
    };
    let desc = entry.get(8..)?;
    let channels = be_u16(desc, 16)?;
    let bits = be_u16(desc, 18)?;
    if channels == 0 || channels > 2 {
        return None;
    }
    match codec {
        AudioCodec::RawU8 if bits != 8 => return None,
        AudioCodec::TwosBe16 | AudioCodec::SowtLe16 if bits != 16 => return None,
        _ => {}
    }
    let sample_rate = be_u32(desc, 24)? >> 16;
    if sample_rate == 0 || sample_rate > 192_000 {
        return None;
    }
    Some((codec, channels, sample_rate))
}

fn parse_stbl_audio(
    body: &[u8],
    codec: AudioCodec,
    channels: u16,
    sample_rate: u32,
) -> Option<ParsedAudio> {
    let children = atoms(body);
    let mut stsc = None;
    let mut stsz = None;
    let mut stco = None;
    let mut co64 = None;
    for atom in &children {
        match &atom.typ {
            b"stsc" => stsc = Some(atom.body),
            b"stsz" => stsz = Some(atom.body),
            b"stco" => stco = Some(atom.body),
            b"co64" => co64 = Some(atom.body),
            _ => {}
        }
    }
    const MAX_SAMPLES: usize = 64_000_000;
    const MAX_AUDIO_BYTES: u64 = 64 * 1024 * 1024;
    let stsc_body = stsc?;
    let sc_count = be_u32(stsc_body, 4)? as usize;
    if sc_count == 0
        || sc_count > 1_000_000
        || stsc_body.len() < 8usize.saturating_add(sc_count.saturating_mul(12))
    {
        return None;
    }
    let mut sc_entries = Vec::with_capacity(sc_count);
    for i in 0..sc_count {
        let first_chunk = be_u32(stsc_body, 8 + i * 12)?;
        let samples_per_chunk = be_u32(stsc_body, 12 + i * 12)?;
        if samples_per_chunk == 0 {
            return None;
        }
        sc_entries.push((first_chunk, samples_per_chunk));
    }
    let stsz_body = stsz?;
    let sample_size = be_u32(stsz_body, 4)?;
    let sample_count = be_u32(stsz_body, 8)? as usize;
    if sample_count == 0 || sample_count > MAX_SAMPLES {
        return None;
    }
    let mut variable_sizes = Vec::new();
    if sample_size == 0 {
        if stsz_body.len() < 12usize.saturating_add(sample_count.saturating_mul(4)) {
            return None;
        }
        variable_sizes.reserve(sample_count);
        for i in 0..sample_count {
            variable_sizes.push(be_u32(stsz_body, 12 + i * 4)?);
        }
    }
    let mut chunk_offsets = Vec::new();
    if let Some(stco_body) = stco {
        let n = be_u32(stco_body, 4)? as usize;
        if n == 0 || stco_body.len() < 8usize.saturating_add(n.saturating_mul(4)) {
            return None;
        }
        for i in 0..n {
            chunk_offsets.push(u64::from(be_u32(stco_body, 8 + i * 4)?));
        }
    } else if let Some(co64_body) = co64 {
        let n = be_u32(co64_body, 4)? as usize;
        if n == 0 || co64_body.len() < 8usize.saturating_add(n.saturating_mul(8)) {
            return None;
        }
        for i in 0..n {
            chunk_offsets.push(be_u64(co64_body, 8 + i * 8)?);
        }
    } else {
        return None;
    }
    let mut chunks = Vec::with_capacity(chunk_offsets.len());
    let mut sample_index = 0usize;
    let mut sc_index = 0usize;
    let mut total_bytes = 0u64;
    for (chunk_index, &offset) in chunk_offsets.iter().enumerate() {
        let chunk_number = (chunk_index + 1) as u32;
        while sc_index + 1 < sc_entries.len() && sc_entries[sc_index + 1].0 <= chunk_number {
            sc_index += 1;
        }
        let samples_here = sc_entries[sc_index].1 as usize;
        let bytes = if sample_size != 0 {
            (samples_here as u64).checked_mul(u64::from(sample_size))?
        } else {
            let end = sample_index.checked_add(samples_here)?;
            if end > variable_sizes.len() {
                return None;
            }
            let mut sum = 0u64;
            for size in &variable_sizes[sample_index..end] {
                sum = sum.checked_add(u64::from(*size))?;
            }
            sum
        };
        if bytes == 0 || bytes > u64::from(u32::MAX) {
            return None;
        }
        total_bytes = total_bytes.checked_add(bytes)?;
        if total_bytes > MAX_AUDIO_BYTES {
            return None;
        }
        chunks.push(AudioChunkSpec {
            offset,
            size: bytes as u32,
        });
        sample_index = sample_index.checked_add(samples_here)?;
        if sample_index >= sample_count {
            break;
        }
    }
    if sample_index < sample_count {
        return None;
    }
    Some(ParsedAudio {
        codec,
        channels,
        sample_rate,
        chunks,
    })
}

fn load_movie_audio(audio: &ParsedAudio, path: &Path) -> Option<MovieAudio> {
    let file = std::fs::read(path).ok()?;
    let mut raw = Vec::new();
    for chunk in &audio.chunks {
        let start = usize::try_from(chunk.offset).ok()?;
        let size = chunk.size as usize;
        let end = start.checked_add(size)?;
        if end > file.len() {
            return None;
        }
        raw.extend_from_slice(&file[start..end]);
    }
    let pcm: Vec<i16> = match audio.codec {
        AudioCodec::RawU8 => raw
            .iter()
            .map(|&b| (i16::from(b) - 128) << 8)
            .collect(),
        AudioCodec::TwosBe16 => raw
            .chunks_exact(2)
            .map(|c| i16::from_be_bytes([c[0], c[1]]))
            .collect(),
        AudioCodec::SowtLe16 => raw
            .chunks_exact(2)
            .map(|c| i16::from_le_bytes([c[0], c[1]]))
            .collect(),
    };
    if pcm.is_empty() {
        return None;
    }
    Some(MovieAudio {
        sample_rate: audio.sample_rate,
        channels: audio.channels,
        pcm,
    })
}

fn parse_stbl_video(body: &[u8], codec: VideoCodec, width: u32, height: u32, depth: u16) -> Option<ParsedVideo> {
    let children = atoms(body);
    let mut stsd = None;
    let mut stts = None;
    let mut stsc = None;
    let mut stsz = None;
    let mut stco = None;
    let mut co64 = None;
    let mut stss = None;
    for atom in &children {
        match &atom.typ {
            b"stsd" => stsd = Some(atom.body),
            b"stts" => stts = Some(atom.body),
            b"stsc" => stsc = Some(atom.body),
            b"stsz" => stsz = Some(atom.body),
            b"stco" => stco = Some(atom.body),
            b"co64" => co64 = Some(atom.body),
            b"stss" => stss = Some(atom.body),
            _ => {}
        }
    }
    let _ = stsd?;
    const MAX_SAMPLES: usize = 1_000_000;
    let stsz = stsz?;
    let sample_size = be_u32(stsz, 4)?;
    let sample_count = be_u32(stsz, 8)? as usize;
    if sample_count == 0 || sample_count > MAX_SAMPLES {
        return None;
    }
    let mut sample_sizes = Vec::with_capacity(sample_count);
    if sample_size != 0 {
        sample_sizes.resize(sample_count, sample_size);
    } else {
        if stsz.len() < 12usize.saturating_add(sample_count.saturating_mul(4)) {
            return None;
        }
        for i in 0..sample_count {
            sample_sizes.push(be_u32(stsz, 12 + i * 4)?);
        }
    }
    let stts = stts?;
    let ts_count = be_u32(stts, 4)? as usize;
    if ts_count > MAX_SAMPLES || stts.len() < 8usize.saturating_add(ts_count.saturating_mul(8)) {
        return None;
    }
    let mut sample_starts = Vec::with_capacity(sample_count);
    let mut time = 0u32;
    for i in 0..ts_count {
        let count = be_u32(stts, 8 + i * 8)? as usize;
        let delta = be_u32(stts, 12 + i * 8)?;
        if sample_starts.len().saturating_add(count) > sample_count {
            return None;
        }
        for _ in 0..count {
            sample_starts.push(time);
            time = time.saturating_add(delta);
        }
    }
    if sample_starts.len() < sample_count {
        // Some editors leave a truncated stts; keep the real samples and
        // extend the final start time rather than rejecting the movie.
        let last = sample_starts.last().copied().unwrap_or(0);
        sample_starts.resize(sample_count, last);
    }

    let stsc_body = stsc?;
    let sc_count = be_u32(stsc_body, 4)? as usize;
    if sc_count == 0 || sc_count > MAX_SAMPLES || stsc_body.len() < 8usize.saturating_add(sc_count.saturating_mul(12)) {
        return None;
    }
    let mut sc_entries = Vec::with_capacity(sc_count);
    for i in 0..sc_count {
        let first_chunk = be_u32(stsc_body, 8 + i * 12)?;
        let samples_per_chunk = be_u32(stsc_body, 12 + i * 12)? as usize;
        sc_entries.push((first_chunk, samples_per_chunk));
    }

    let mut chunk_offsets: Vec<u64> = Vec::new();
    if let Some(stco_body) = stco {
        let n = be_u32(stco_body, 4)? as usize;
        if stco_body.len() < 8usize.saturating_add(n.saturating_mul(4)) {
            return None;
        }
        for i in 0..n {
            chunk_offsets.push(u64::from(be_u32(stco_body, 8 + i * 4)?));
        }
    } else if let Some(co64_body) = co64 {
        let n = be_u32(co64_body, 4)? as usize;
        if co64_body.len() < 8usize.saturating_add(n.saturating_mul(8)) {
            return None;
        }
        for i in 0..n {
            chunk_offsets.push(be_u64(co64_body, 8 + i * 8)?);
        }
    } else {
        return None;
    }
    if chunk_offsets.is_empty() {
        return None;
    }

    let mut sample_offsets = vec![0u64; sample_count];
    let mut sample_index = 0usize;
    let mut sc_index = 0usize;
    for (chunk_index, &chunk_offset) in chunk_offsets.iter().enumerate() {
        let chunk_number = (chunk_index + 1) as u32;
        while sc_index + 1 < sc_entries.len() && sc_entries[sc_index + 1].0 <= chunk_number {
            sc_index += 1;
        }
        let samples_here = sc_entries[sc_index].1;
        if samples_here == 0 {
            return None;
        }
        let mut offset = chunk_offset;
        for _ in 0..samples_here {
            if sample_index >= sample_count {
                break;
            }
            sample_offsets[sample_index] = offset;
            offset = offset.saturating_add(u64::from(sample_sizes[sample_index]));
            sample_index += 1;
        }
        if sample_index >= sample_count {
            break;
        }
    }
    if sample_index < sample_count {
        return None;
    }

    let mut sync_samples = Vec::new();
    if let Some(stss_body) = stss {
        let n = be_u32(stss_body, 4)? as usize;
        if stss_body.len() >= 8usize.saturating_add(n.saturating_mul(4)) {
            for i in 0..n {
                let sample_number = be_u32(stss_body, 8 + i * 4)?;
                if sample_number >= 1 && (sample_number as usize) <= sample_count {
                    sync_samples.push(sample_number as usize - 1);
                }
            }
        }
    }
    sync_samples.sort_unstable();
    sync_samples.dedup();
    Some(ParsedVideo {
        codec,
        width,
        height,
        depth,
        timescale: 0,
        sample_starts,
        sample_sizes,
        sample_offsets,
        sync_samples,
    })
}

fn parse_moov(data: &[u8]) -> Option<ParsedMovie> {
    let top = atoms(data);
    let moov = top.iter().find(|a| &a.typ == b"moov").or_else(|| {
        // Some old resource-fork moov resources store the movie atom's
        // contents without its outer header.
        if top.iter().any(|a| &a.typ == b"mvhd") {
            None
        } else {
            None
        }
    });
    let body: &[u8] = match moov {
        Some(a) => a.body,
        None => data,
    };
    let mut parsed = ParsedMovie::default();
    let children = atoms(body);
    if children.is_empty() {
        return None;
    }
    let mut saw_mvhd = false;
    let mut min_left = i32::MAX;
    let mut min_top = i32::MAX;
    let mut max_right = i32::MIN;
    let mut max_bottom = i32::MIN;
    for atom in &children {
        match &atom.typ {
            b"mvhd" => {
                let b = atom.body;
                let version = *b.first()?;
                let mut off = 4usize;
                let (ct, mt, ts, dur) = if version == 1 {
                    let ct = be_u32(b, off)?;
                    off += 8;
                    let mt = be_u32(b, off)?;
                    off += 8;
                    let ts = be_u32(b, off)?;
                    off += 4;
                    let dur = be_u64(b, off)?;
                    off += 8;
                    (ct, mt, ts, dur.min(u32::MAX as u64) as u32)
                } else {
                    let ct = be_u32(b, off)?;
                    off += 4;
                    let mt = be_u32(b, off)?;
                    off += 4;
                    let ts = be_u32(b, off)?;
                    off += 4;
                    let dur = be_u32(b, off)?;
                    off += 4;
                    (ct, mt, ts, dur)
                };
                if ts == 0 {
                    return None;
                }
                parsed.creation_time = ct;
                parsed.modification_time = mt;
                parsed.timescale = ts;
                parsed.duration = dur;
                parsed.rate = be_i32(b, off).unwrap_or(0x0001_0000);
                off += 4;
                let vol = be_u16(b, off).unwrap_or(0x0100); // volume is 8.8 fixed
                parsed.volume = vol as i16;
                off += 2;
                off += 2 + 8; // reserved
                if off + 36 <= b.len() {
                    for i in 0..9 {
                        parsed.matrix[i] = be_i32(b, off + i * 4).unwrap_or(0);
                    }
                    off += 36;
                }
                if off + 24 <= b.len() {
                    parsed.preview_time = be_u32(b, off).unwrap_or(0);
                    parsed.preview_duration = be_u32(b, off + 4).unwrap_or(0);
                    parsed.poster_time = be_u32(b, off + 8).unwrap_or(0);
                    parsed.selection_time = be_u32(b, off + 12).unwrap_or(0);
                    parsed.selection_duration = be_u32(b, off + 16).unwrap_or(0);
                    parsed.current_time = be_u32(b, off + 20).unwrap_or(0);
                }
                saw_mvhd = true;
            }
            b"trak" => {
                let mut track = MovieTrack::default();
                let mut parsed_video: Option<ParsedVideo> = None;
                let mut parsed_audio: Option<ParsedAudio> = None;
                let mut origin = (0i32, 0i32);
                for child in atoms(&atom.body) {
                    match &child.typ {
                        b"tkhd" => {
                            if let Some(o) = parse_tkhd(&child.body, &mut track) {
                                origin = o;
                            }
                        }
                        b"mdia" => {
                            for media_atom in atoms(&child.body) {
                                match &media_atom.typ {
                                    b"mdhd" => {
                                        let b = media_atom.body;
                                        if let Some(version) = b.first().copied() {
                                            let mut o = 4usize;
                                            if version == 1 {
                                                o += 16;
                                                track.media_timescale = be_u32(b, o).unwrap_or(0);
                                                o += 4;
                                                track.media_duration = be_u64(b, o)
                                                    .unwrap_or(0)
                                                    .min(u32::MAX as u64)
                                                    as u32;
                                            } else if b.len() >= 20 {
                                                o += 8;
                                                track.media_timescale = be_u32(b, o).unwrap_or(0);
                                                o += 4;
                                                track.media_duration = be_u32(b, o).unwrap_or(0);
                                            }
                                        }
                                        if track.timescale == 0 {
                                            track.timescale = track.media_timescale;
                                        }
                                    }
                                    b"hdlr" => {
                                        let b = media_atom.body;
                                        // handler type is at offset 8 after version/flags
                                        // and component type.
                                        if b.get(8..12) == Some(b"soun") {
                                            track.is_audio = true;
                                        }
                                    }
                                    b"minf" => {
                                        for minf_atom in atoms(&media_atom.body) {
                                            if &minf_atom.typ != b"stbl" {
                                                continue;
                                            }
                                            let stbl_children = atoms(minf_atom.body);
                                            let stsd = stbl_children
                                                .iter()
                                                .find(|a| &a.typ == b"stsd")
                                                .map(|a| a.body);
                                            if let Some(stsd_body) = stsd {
                                                if track.is_audio {
                                                    if let Some((codec, channels, rate)) =
                                                        parse_stsd_audio(stsd_body)
                                                    {
                                                        parsed_audio = parse_stbl_audio(
                                                            minf_atom.body,
                                                            codec,
                                                            channels,
                                                            rate,
                                                        );
                                                    }
                                                } else if let Some((codec, w, h, depth)) =
                                                    parse_stsd_video(stsd_body)
                                                {
                                                    parsed_video = parse_stbl_video(
                                                        minf_atom.body, codec, w, h, depth,
                                                    );
                                                }
                                            }
                                        }
                                    }
                                    _ => {}
                                }
                            }
                        }
                        _ => {}
                    }
                }
                if track.timescale == 0 {
                    track.timescale = parsed.timescale;
                }
                if let Some(mut video) = parsed_video {
                    video.timescale = if track.media_timescale != 0 {
                        track.media_timescale
                    } else {
                        track.timescale
                    };
                    if video.width == 0 {
                        video.width = track.width;
                    }
                    if video.height == 0 {
                        video.height = track.height;
                    }
                    if !track.is_audio && video.width > 0 && video.height > 0 {
                        parsed.video = Some(video);
                    }
                }
                if let Some(audio) = parsed_audio {
                    if track.is_audio && parsed.audio.is_none() {
                        parsed.audio = Some(audio);
                    }
                }
                if track.width > 0 && track.height > 0 {
                    let left = origin.0;
                    let top = origin.1;
                    let right = left.saturating_add(track.width as i32);
                    let bottom = top.saturating_add(track.height as i32);
                    min_left = min_left.min(left);
                    min_top = min_top.min(top);
                    max_right = max_right.max(right);
                    max_bottom = max_bottom.max(bottom);
                }
                parsed.tracks.push(track);
            }
            _ => {}
        }
    }
    if !saw_mvhd {
        return None;
    }
    if min_left == i32::MAX {
        parsed.box_rect = Rect::new(0, 0, 0, 0);
    } else {
        parsed.box_rect = Rect::new(
            min_top.clamp(i16::MIN as i32, i16::MAX as i32) as i16,
            min_left.clamp(i16::MIN as i32, i16::MAX as i32) as i16,
            max_bottom.clamp(i16::MIN as i32, i16::MAX as i32) as i16,
            max_right.clamp(i16::MIN as i32, i16::MAX as i32) as i16,
        );
    }
    if parsed.selection_duration == 0 {
        parsed.selection_duration = parsed.duration;
    }
    Some(parsed)
}

fn find_movie_in_data(data: &[u8]) -> Option<Vec<u8>> {
    let mut pos = 0usize;
    let mut steps = 0usize;
    while pos + 8 <= data.len() && steps < 64 {
        steps += 1;
        let size32 = u32::from_be_bytes([data[pos], data[pos + 1], data[pos + 2], data[pos + 3]]);
        let typ = &data[pos + 4..pos + 8];
        let (size, hdr) = match size32 {
            0 => (data.len() - pos, 8usize),
            1 => {
                if pos + 16 > data.len() {
                    return None;
                }
                let sz = u64::from_be_bytes([
                    data[pos + 8],
                    data[pos + 9],
                    data[pos + 10],
                    data[pos + 11],
                    data[pos + 12],
                    data[pos + 13],
                    data[pos + 14],
                    data[pos + 15],
                ]);
                if sz < 16 || sz > usize::MAX as u64 {
                    return None;
                }
                (sz as usize, 16usize)
            }
            n => (n as usize, 8usize),
        };
        if size < hdr || pos.saturating_add(size) > data.len() {
            return None;
        }
        if typ == b"moov" {
            return Some(data[pos..pos + size].to_vec());
        }
        pos = pos.saturating_add(size);
    }
    None
}

fn res_moov_from_fork(fork_bytes: &[u8], wanted_id: Option<i16>) -> Option<(i16, Vec<u8>)> {
    let fork = ad_resource::ResourceFork::parse(fork_bytes).ok()?;
    let mut fallback = None;
    for r in fork.all() {
        if r.res_type == *b"moov" {
            if let Some(want) = wanted_id {
                if want != 0 && r.id == want {
                    return Some((r.id, r.data.to_vec()));
                }
            }
            if fallback.is_none() {
                fallback = Some((r.id, r.data.to_vec()));
            }
        }
    }
    fallback
}

fn load_movie_from_path(
    path: &Path,
    wanted_res_id: Option<i16>,
    mounted_hfs: Option<&crate::MountedHfs>,
) -> Result<(ParsedMovie, Option<i16>), i16> {
    // An explicit nonzero resource ID means "load that moov resource".
    if let Some(want) = wanted_res_id.filter(|id| *id != 0) {
        if let Some(fork_bytes) = crate::read_resource_fork_from(path, mounted_hfs) {
            if let Some((rid, moov)) = res_moov_from_fork(&fork_bytes, Some(want)) {
                if let Some(parsed) = parse_moov(&moov) {
                    return Ok((parsed, Some(rid)));
                }
            }
        }
        return Err(-2048); // noMovieFound
    }
    // First try the data fork (flattened movie / QuickTime atom file).
    if let Ok(data) = std::fs::read(path) {
        if let Some(moov) = find_movie_in_data(&data) {
            if let Some(parsed) = parse_moov(&moov) {
                return Ok((parsed, None));
            }
        }
    }
    // Resource-fork movie: `moov` resource.
    if let Some(fork_bytes) = crate::read_resource_fork_from(path, mounted_hfs) {
        if let Some((rid, moov)) = res_moov_from_fork(&fork_bytes, None) {
            if let Some(parsed) = parse_moov(&moov) {
                return Ok((parsed, Some(rid)));
            }
        }
    }
    Err(-2048) // noMovieFound
}

fn write_rect(tb: &mut Toolbox, addr: u32, rect: &Rect) {
    if addr != 0 {
        rect.write(&mut tb.mem, addr);
    }
}

fn write_u32_mem(tb: &mut Toolbox, addr: u32, value: u32) {
    if addr != 0 {
        tb.mem.write_u32(addr, value);
    }
}
fn write_u16_mem(tb: &mut Toolbox, addr: u32, value: u16) {
    if addr != 0 {
        tb.mem.write_u16(addr, value);
    }
}


pub(crate) fn draw_movie(tb: &mut Toolbox, state: &mut XcmdState, ptr: u32) {
    let Some(movie) = state.quicktime.movies.get(&ptr).cloned() else {
        return;
    };
    let port_ptr = movie.gworld_port;
    if port_ptr == 0 {
        return;
    }
    let Some(pixmap_handle) = state.gworlds.get(&port_ptr).map(|g| g.pixmap) else {
        return;
    };
    let Some(pmp) = tb.mem.deref_handle(pixmap_handle) else {
        return;
    };
    let base = tb.mem.read_u32(pmp);
    let row_word = tb.mem.read_u16(pmp.wrapping_add(port::pixmap::ROW_BYTES));
    let row_bytes = usize::from(row_word & 0x3FFF);
    let bounds = Rect::read(&mut tb.mem, pmp.wrapping_add(port::pixmap::BOUNDS));
    let dest_w = usize::try_from(bounds.width().max(0)).unwrap_or(0);
    let dest_h = usize::try_from(bounds.height().max(0)).unwrap_or(0);
    if base == 0 || row_bytes == 0 || dest_w == 0 || dest_h == 0 {
        return;
    }
    // The movie's box is the picture area within the window (a controller
    // strip may occupy the rest of the GWorld).
    let box_left = usize::try_from(movie.box_rect.left.max(0)).unwrap_or(0);
    let box_top = usize::try_from(movie.box_rect.top.max(0)).unwrap_or(0);
    let box_w = usize::try_from(movie.box_rect.width().max(0)).unwrap_or(0);
    let box_h = usize::try_from(movie.box_rect.height().max(0)).unwrap_or(0);
    let (frame_w, frame_h) = if box_w > 0 && box_h > 0 {
        (box_w, box_h)
    } else {
        (dest_w, dest_h)
    };
    if box_left >= dest_w || box_top >= dest_h {
        return;
    }
    let frame_w = frame_w.min(dest_w - box_left);
    let frame_h = frame_h.min(dest_h - box_top);
    if frame_w == 0 || frame_h == 0 {
        return;
    }
    let Some(video) = state.quicktime.videos.get_mut(&ptr) else {
        return;
    };
    let Some(target) = video.sample_for_time(movie.current_time, movie.timescale) else {
        return;
    };
    if !video.decode_to(target) {
        if state.diag {
            eprintln!("[qt] draw movie {ptr:#x}: decode sample {target} failed");
        }
        return;
    }
    let src_w = video.width;
    let src_h = video.height;
    if state.diag {
        let first = video.decoder.frame().get(0..3).unwrap_or(&[]);
        eprintln!(
            "[qt] draw movie {ptr:#x} port={port_ptr:#x} target={target} time={} {}x{} -> {}x{} base={base:#x} first={first:?}",
            movie.current_time, src_w, src_h, dest_w, dest_h
        );
    }
    let frame = video.decoder.frame();
    if src_w == 0 || src_h == 0 || frame.len() < src_w.saturating_mul(src_h).saturating_mul(3) {
        return;
    }
    let palette = tb.qd.fb.palette.clone();
    let mut cache: HashMap<u32, u8> = HashMap::new();
    let copy_w = frame_w.min(row_bytes.saturating_sub(box_left));
    if copy_w == 0 {
        return;
    }
    for y in 0..frame_h {
        let sy = ((y * src_h) / frame_h).min(src_h - 1);
        let mut row = Vec::with_capacity(copy_w);
        for x in 0..copy_w {
            let sx = ((x * src_w) / frame_w).min(src_w - 1);
            let at = (sy * src_w + sx) * 3;
            let r = frame[at];
            let g = frame[at + 1];
            let b = frame[at + 2];
            let key = (u32::from(r) << 16) | (u32::from(g) << 8) | u32::from(b);
            let index = *cache
                .entry(key)
                .or_insert_with(|| ad_toolbox::quickdraw::nearest_in(&palette, [r, g, b]));
            row.push(index);
        }
        let dst = base
            .wrapping_add(((box_top + y) as u32).wrapping_mul(row_bytes as u32))
            .wrapping_add(box_left as u32);
        tb.mem.write_bytes(dst, &row);
    }
}

const AUDIO_OUT_RATE: u64 = 44_100;

/// Resample a movie's PCM interval to ZacCard's output format: S16LE stereo
/// at 44.1 kHz. Output sample positions are absolute in movie time, so chunk
/// boundaries stay continuous without resampler carry state.
fn render_audio_interval(
    audio: &MovieAudio,
    movie_timescale: u32,
    old_time: u32,
    new_time: u32,
    volume: i16,
    out: &mut Vec<u8>,
) {
    if movie_timescale == 0 || audio.sample_rate == 0 || new_time <= old_time {
        return;
    }
    let frames = audio.frames();
    if frames == 0 {
        return;
    }
    let scale = u128::from(movie_timescale);
    let out_rate = u128::from(AUDIO_OUT_RATE);
    let mut start = (u128::from(old_time) * out_rate / scale) as u64;
    let end = (u128::from(new_time) * out_rate / scale) as u64;
    if end <= start {
        return;
    }
    // Bound a single chunk so a bogus enormous movie rate cannot queue an
    // unbounded amount of PCM in one helper tick.
    let max_chunk = AUDIO_OUT_RATE.saturating_mul(2);
    if end - start > max_chunk {
        start = end - max_chunk;
    }
    let volume = i64::from(volume.max(0));
    for n in start..end {
        let num = u128::from(n) * u128::from(audio.sample_rate);
        let idx = num / out_rate;
        if idx >= frames as u128 {
            break;
        }
        let frac = (num % out_rate) as i64;
        let i0 = idx as usize;
        let i1 = (i0 + 1).min(frames - 1);
        let mix = |channel: usize| -> i16 {
            let a = i64::from(audio.sample(i0, channel));
            let b = i64::from(audio.sample(i1, channel));
            let interpolated = a + (b - a) * frac / AUDIO_OUT_RATE as i64;
            let scaled = interpolated * volume / 256;
            scaled.clamp(i64::from(i16::MIN), i64::from(i16::MAX)) as i16
        };
        let left = mix(0);
        let right = mix(1);
        out.extend_from_slice(&left.to_le_bytes());
        out.extend_from_slice(&right.to_le_bytes());
    }
}

/// Advance playing movies by `ticks` (1/60 s) and redraw the frames whose
/// time changed.  The helper's serve loop calls this as wall time passes.
pub(crate) fn advance_movies(tb: &mut Toolbox, state: &mut XcmdState, ticks: u32) -> Vec<PendingCallback> {
    if ticks == 0 {
        return Vec::new();
    }
    let movie_ptrs: Vec<u32> = state.quicktime.movies.keys().copied().collect();
    let mut changed = Vec::new();
    let mut steps = Vec::new();
    for ptr in movie_ptrs {
        let Some(movie) = state.quicktime.movies.get_mut(&ptr) else {
            continue;
        };
        if movie.rate == 0 || movie.timescale == 0 {
            continue;
        }
        let old_time = movie.current_time;
        let delta = (i128::from(ticks) * i128::from(movie.timescale) * i128::from(movie.rate))
            / (60 * 65536);
        let mut next = i128::from(old_time) + delta;
        if next < 0 {
            next = 0;
        }
        let duration = i128::from(movie.duration);
        if duration > 0 && next >= duration {
            next = duration;
            movie.rate = 0;
        }
        if next as u32 != old_time {
            movie.current_time = next as u32;
            changed.push(ptr);
            steps.push((ptr, old_time, next as u32));
        }
    }
    if let Some((movie_ptr, old_time, new_time)) = steps
        .iter()
        .copied()
        .find(|(ptr, old_time, new_time)| {
            old_time != new_time && state.quicktime.audios.contains_key(ptr)
        })
    {
        let mut rendered = Vec::new();
        if let (Some(audio), Some(movie)) = (
            state.quicktime.audios.get(&movie_ptr),
            state.quicktime.movies.get(&movie_ptr),
        ) {
            render_audio_interval(
                audio,
                movie.timescale,
                old_time,
                new_time,
                movie.volume,
                &mut rendered,
            );
        }
        if !rendered.is_empty() {
            state.quicktime.audio_pcm.extend_from_slice(&rendered);
        }
    }
    for ptr in changed {
        draw_movie(tb, state, ptr);
    }
    let mut pending = Vec::new();
    for (movie_ptr, old_time, new_time) in steps {
        let Some(movie) = state.quicktime.movies.get(&movie_ptr) else {
            continue;
        };
        let timescale = movie.timescale;
        if timescale == 0 {
            continue;
        }
        for cb in state.quicktime.call_when.values_mut() {
            if cb.timebase != movie_ptr && cb.timebase != 0 {
                continue;
            }
            let callback_scale = i128::from(cb.param3.max(1));
            let trigger = (i128::from(cb.param2) * i128::from(timescale)
                / callback_scale)
                .min(i128::from(u32::MAX)) as u32;
            let triggered = match cb.param1 {
                1 => old_time < trigger && new_time >= trigger,
                2 => old_time > trigger && new_time <= trigger,
                _ => false,
            };
            if cb.param1 == 1 && new_time < trigger {
                cb.fired = false;
            }
            if triggered && !cb.fired {
                cb.fired = true;
                pending.push(PendingCallback {
                    cb: cb.cb,
                    proc: cb.proc,
                    refcon: cb.refcon,
                    owner_code: cb.owner_code.clone(),
                });
            }
        }
    }
    pending
}

fn find_movie<'a>(state: &'a QuickTimeState, ptr: u32) -> Option<&'a Movie> {
    state.movies.get(&ptr)
}

fn finish_word(tb: &mut Toolbox, regs: &mut dyn Registers, arg_total: u32, value: i16) {
    let new_sp = regs.sp().wrapping_add(arg_total);
    regs.set_sp(new_sp);
    tb.mem.write_u16(new_sp, value as u16);
}
fn finish_long(tb: &mut Toolbox, regs: &mut dyn Registers, arg_total: u32, value: u32) {
    let new_sp = regs.sp().wrapping_add(arg_total);
    regs.set_sp(new_sp);
    tb.mem.write_u32(new_sp, value);
}
fn finish_void(regs: &mut dyn Registers, arg_total: u32) {
    let new_sp = regs.sp().wrapping_add(arg_total);
    regs.set_sp(new_sp);
}

/// Handle `_QuickTimeDispatch` (`$AAAA`).  Returns with SP advanced past the
/// arguments; non-void selectors leave the result at the new SP, where the
/// caller's reserved result slot lives.
pub(crate) fn dispatch(tb: &mut Toolbox, state: &mut XcmdState, regs: &mut dyn Registers) {
    let selector = (regs.data(0) & 0xFFFF) as u16;
    let current_code = if selector == sel::CALL_ME_WHEN {
        state.current_code.clone()
    } else {
        Vec::new()
    };
    let volume_root = state.volume_root.clone();
    let dir_paths = state.dir_paths.clone();
    let mounted_hfs = state.mounted_hfs.as_ref();
    let diag = state.diag;
    let q = &mut state.quicktime;
    let sp = regs.sp();
    let rd32 = |tb: &mut Toolbox, off: u32| tb.mem.read_u32(sp.wrapping_add(off));
    let rd16 = |tb: &mut Toolbox, off: u32| tb.mem.read_u16(sp.wrapping_add(off));
    if diag {
        eprintln!("[qt] selector {selector:#06x} sp={sp:#x}");
    }
    let mut error: i16 = 0;
    let mut handled = true;
    let mut draw_after: Vec<u32> = Vec::new();
    match selector {
        sel::ENTER_MOVIES => {
            q.initialized = true;
            q.error = 0;
            finish_word(tb, regs, 0, 0);
        }
        sel::EXIT_MOVIES => {
            q.initialized = false;
            finish_void(regs, 0);
        }
        sel::GET_MOVIES_ERROR => {
            let e = q.error;
            finish_word(tb, regs, 0, e);
        }
        sel::GET_MOVIES_STICKY_ERROR => {
            let e = q.error;
            finish_word(tb, regs, 0, e);
        }
        sel::DISPOSE_MOVIE => {
            let movie = rd32(tb, 0);
            q.videos.remove(&movie);
            q.audios.remove(&movie);
            q.audio_clear = true;
            q.audio_pcm.clear();
            if let Some(m) = q.movies.remove(&movie) {
                for t in &m.tracks {
                    if t.ptr != 0 {
                        tb.mem.dispose_ptr(t.ptr);
                    }
                }
                tb.mem.dispose_ptr(movie);
            }
            finish_void(regs, 4);
        }
        sel::GET_MOVIE_TIME_SCALE => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.timescale).unwrap_or(0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_DURATION => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.duration).unwrap_or(0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_PREFERRED_RATE => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie)
                .map(|m| m.preferred_rate as u32)
                .unwrap_or(0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_RATE => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.rate as u32).unwrap_or(0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_PREFERRED_VOLUME => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.preferred_volume).unwrap_or(0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_word(tb, regs, 4, value);
        }
        sel::GET_MOVIE_VOLUME => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.volume).unwrap_or(0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_word(tb, regs, 4, value);
        }
        sel::GET_MOVIE_BOX => {
            let movie = rd32(tb, 4);
            let rect_ptr = rd32(tb, 0);
            if let Some(m) = find_movie(q, movie).cloned() {
                write_rect(tb, rect_ptr, &m.box_rect);
            } else {
                error = -2002;
            }
            finish_void(regs, 8);
        }
        sel::GET_MOVIE_PREVIEW_TIME => {
            let movie = rd32(tb, 8);
            let pt = rd32(tb, 4);
            let pd = rd32(tb, 0);
            if let Some(m) = find_movie(q, movie).cloned() {
                write_u32_mem(tb, pt, m.preview_time);
                write_u32_mem(tb, pd, m.preview_duration);
            } else {
                error = -2002;
            }
            finish_void(regs, 12);
        }
        sel::GET_MOVIE_SELECTION => {
            let movie = rd32(tb, 8);
            let st = rd32(tb, 4);
            let sd = rd32(tb, 0);
            if let Some(m) = find_movie(q, movie).cloned() {
                write_u32_mem(tb, st, m.selection_time);
                write_u32_mem(tb, sd, m.selection_duration);
            } else {
                error = -2002;
            }
            finish_void(regs, 12);
        }
        sel::GET_MOVIE_POSTER_TIME => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.poster_time).unwrap_or(0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_CREATION_TIME => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.creation_time).unwrap_or(0);
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_MODIFICATION_TIME => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie)
                .map(|m| m.modification_time)
                .unwrap_or(0);
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_TIME => {
            let movie = rd32(tb, 4);
            let trec = rd32(tb, 0);
            if let Some(m) = find_movie(q, movie).cloned() {
                if trec != 0 {
                    tb.mem.write_u32(trec, 0);
                    tb.mem.write_u32(trec.wrapping_add(4), m.current_time);
                    tb.mem.write_u32(trec.wrapping_add(8), m.timescale);
                }
                finish_long(tb, regs, 8, m.current_time);
            } else {
                error = -2002;
                finish_long(tb, regs, 8, 0);
            }
        }
        sel::SET_MOVIE_TIME_VALUE => {
            let movie = rd32(tb, 4);
            let new_time = rd32(tb, 0);
            let found = if let Some(m) = q.movies.get_mut(&movie) {
                m.current_time = new_time;
                draw_after.push(movie);
                true
            } else {
                error = -2002;
                false
            };
            if found {
                q.audio_clear = true;
                q.audio_pcm.clear();
            }
            finish_void(regs, 8);
        }
        sel::SET_MOVIE_TIME => {
            // SetMovieTime(Movie, const TimeRecord*)
            let movie = rd32(tb, 4);
            let trec = rd32(tb, 0);
            let found = if let Some(m) = q.movies.get_mut(&movie) {
                if trec != 0 {
                    m.current_time = tb.mem.read_u32(trec.wrapping_add(4));
                }
                draw_after.push(movie);
                true
            } else {
                error = -2002;
                false
            };
            if found {
                q.audio_clear = true;
                q.audio_pcm.clear();
            }
            finish_void(regs, 8);
        }
        sel::SET_MOVIE_RATE => {
            let movie = rd32(tb, 4);
            let rate = rd32(tb, 0) as i32;
            let mut reset_audio = false;
            if let Some(m) = q.movies.get_mut(&movie) {
                reset_audio = rate == 0 || (m.rate == 0 && rate != 0);
                m.rate = rate;
                draw_after.push(movie);
            } else {
                error = -2002;
            }
            if reset_audio {
                q.audio_clear = true;
                q.audio_pcm.clear();
            }
            finish_void(regs, 8);
        }
        sel::SET_MOVIE_VOLUME => {
            let movie = rd32(tb, 2);
            let vol = rd16(tb, 0) as i16;
            if let Some(m) = q.movies.get_mut(&movie) {
                m.volume = vol;
            } else {
                error = -2002;
            }
            finish_void(regs, 6);
        }
        sel::SET_MOVIE_SELECTION => {
            // SetMovieSelection(Movie, TimeValue selectionTime, TimeValue selectionDuration)
            let movie = rd32(tb, 8);
            let st = rd32(tb, 4);
            let sd = rd32(tb, 0);
            if let Some(m) = q.movies.get_mut(&movie) {
                m.selection_time = st;
                m.selection_duration = sd;
            } else {
                error = -2002;
            }
            finish_void(regs, 12);
        }
        sel::SET_MOVIE_PREVIEW_TIME => {
            let movie = rd32(tb, 8);
            let pt = rd32(tb, 4);
            let pd = rd32(tb, 0);
            if let Some(m) = q.movies.get_mut(&movie) {
                m.preview_time = pt;
                m.preview_duration = pd;
            } else {
                error = -2002;
            }
            finish_void(regs, 12);
        }
        sel::SET_MOVIE_POSTER_TIME => {
            let movie = rd32(tb, 4);
            let pt = rd32(tb, 0);
            if let Some(m) = q.movies.get_mut(&movie) {
                m.poster_time = pt;
            } else {
                error = -2002;
            }
            finish_void(regs, 8);
        }
        sel::SET_MOVIE_BOX => {
            let movie = rd32(tb, 4);
            let rect_ptr = rd32(tb, 0);
            let rect = Rect::read(&mut tb.mem, rect_ptr);
            if diag {
                eprintln!("[qt] SetMovieBox movie={movie:#x} rect={rect:?}");
            }
            if let Some(m) = q.movies.get_mut(&movie) {
                m.box_rect = rect;
                draw_after.push(movie);
            } else {
                error = -2002;
            }
            finish_void(regs, 8);
        }
        sel::SET_MOVIE_PREFERRED_RATE => {
            let movie = rd32(tb, 4);
            let rate = rd32(tb, 0) as i32;
            if let Some(m) = q.movies.get_mut(&movie) {
                m.preferred_rate = rate;
            } else {
                error = -2002;
            }
            finish_void(regs, 8);
        }
        sel::SET_MOVIE_PREFERRED_VOLUME => {
            let movie = rd32(tb, 2);
            let vol = rd16(tb, 0) as i16;
            if let Some(m) = q.movies.get_mut(&movie) {
                m.preferred_volume = vol;
            } else {
                error = -2002;
            }
            finish_void(regs, 6);
        }
        sel::SET_MOVIE_TIME_SCALE => {
            let movie = rd32(tb, 4);
            let ts = rd32(tb, 0);
            let found = if let Some(m) = q.movies.get_mut(&movie) {
                m.timescale = ts;
                true
            } else {
                error = -2002;
                false
            };
            if found {
                q.audio_clear = true;
                q.audio_pcm.clear();
            }
            finish_void(regs, 8);
        }
        sel::GET_MOVIE_TRACK_COUNT => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.tracks.len() as u32).unwrap_or(0);
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_TRACK => {
            let movie = rd32(tb, 4);
            let track_id = rd32(tb, 0);
            let ptr = find_movie(q, movie)
                .and_then(|m| m.tracks.iter().find(|t| t.track_id == track_id))
                .map(|t| t.ptr)
                .unwrap_or(0);
            if ptr == 0 {
                error = -2009;
            }
            finish_long(tb, regs, 8, ptr);
        }
        sel::GET_TRACK_ENABLED => {
            let track = rd32(tb, 0);
            let val = q
                .movies
                .values()
                .flat_map(|m| m.tracks.iter())
                .find(|t| t.ptr == track)
                .map(|t| u32::from(t.enabled))
                .unwrap_or(0);
            finish_word(tb, regs, 4, if val != 0 { 0x0100 } else { 0 });
        }
        sel::SET_TRACK_ENABLED => {
            let track = rd32(tb, 2);
            let en = rd16(tb, 0) != 0;
            for m in q.movies.values_mut() {
                for t in &mut m.tracks {
                    if t.ptr == track {
                        t.enabled = en;
                    }
                }
            }
            finish_void(regs, 6);
        }
        sel::GET_TRACK_DURATION => {
            let track = rd32(tb, 0);
            let dur = q
                .movies
                .values()
                .flat_map(|m| m.tracks.iter())
                .find(|t| t.ptr == track)
                .map(|t| t.duration)
                .unwrap_or(0);
            finish_long(tb, regs, 4, dur);
        }
        sel::GET_TRACK_OFFSET => {
            finish_long(tb, regs, 4, 0);
        }
        sel::GET_TRACK_DIMENSIONS => {
            let track = rd32(tb, 8);
            let width_ptr = rd32(tb, 4);
            let height_ptr = rd32(tb, 0);
            let dims = q
                .movies
                .values()
                .flat_map(|m| m.tracks.iter())
                .find(|t| t.ptr == track)
                .map(|t| (t.width, t.height))
                .unwrap_or((0, 0));
            if width_ptr != 0 {
                tb.mem.write_u32(width_ptr, dims.0);
            }
            if height_ptr != 0 {
                tb.mem.write_u32(height_ptr, dims.1);
            }
            finish_void(regs, 12);
        }
        sel::GET_MEDIA_TIME_SCALE => {
            let _media = rd32(tb, 0);
            finish_long(tb, regs, 4, 0);
        }
        sel::GET_MEDIA_DURATION => {
            let _media = rd32(tb, 0);
            finish_long(tb, regs, 4, 0);
        }
        sel::GET_MOVIE_GWORLD => {
            // GetMovieGWorld(Movie, CGrafPtr *port, GDHandle *gdh)
            let movie = rd32(tb, 8);
            let port_ptr = rd32(tb, 4);
            let gdh_ptr = rd32(tb, 0);
            if let Some(m) = find_movie(q, movie).cloned() {
                if port_ptr != 0 {
                    tb.mem.write_u32(port_ptr, m.gworld_port);
                }
                if gdh_ptr != 0 {
                    tb.mem.write_u32(gdh_ptr, m.gworld_gdh);
                }
            } else {
                error = -2002;
            }
            finish_void(regs, 12);
        }
        sel::SET_MOVIE_GWORLD => {
            // SetMovieGWorld(Movie, CGrafPtr port, GDHandle gdh, ...?)
            // TrapInfo: stack32(8) Movie, stack32(4) CGrafPtr, stack32(0) GDHandle
            let movie = rd32(tb, 8);
            let port = rd32(tb, 4);
            let gdh = rd32(tb, 0);
            if let Some(m) = q.movies.get_mut(&movie) {
                m.gworld_port = port;
                m.gworld_gdh = gdh;
                draw_after.push(movie);
            } else {
                error = -2002;
            }
            finish_void(regs, 12);
        }
        sel::GET_MOVIE_MATRIX => {
            let movie = rd32(tb, 4);
            let matrix_ptr = rd32(tb, 0);
            if let Some(m) = find_movie(q, movie).cloned() {
                if matrix_ptr != 0 {
                    for (i, v) in m.matrix.iter().enumerate() {
                        tb.mem
                            .write_u32(matrix_ptr.wrapping_add(i as u32 * 4), *v as u32);
                    }
                }
            } else {
                error = -2002;
            }
            finish_void(regs, 8);
        }
        sel::GET_MOVIE_ACTIVE => {
            let movie = rd32(tb, 0);
            let active = find_movie(q, movie).map(|m| m.active).unwrap_or(false);
            finish_word(tb, regs, 4, if active { 0x0100 } else { 0 });
        }
        sel::SET_MOVIE_ACTIVE => {
            let movie = rd32(tb, 2);
            let active = rd16(tb, 0) != 0;
            if let Some(m) = q.movies.get_mut(&movie) {
                m.active = active;
            } else {
                error = -2002;
            }
            finish_void(regs, 6);
        }
        sel::START_MOVIE | sel::STOP_MOVIE | sel::GO_TO_BEGINNING | sel::GO_TO_END => {
            let movie = rd32(tb, 0);
            let found = if let Some(m) = q.movies.get_mut(&movie) {
                match selector {
                    sel::START_MOVIE => m.rate = m.preferred_rate,
                    sel::STOP_MOVIE => m.rate = 0,
                    sel::GO_TO_BEGINNING => m.current_time = 0,
                    sel::GO_TO_END => m.current_time = m.duration,
                    _ => {}
                }
                draw_after.push(movie);
                true
            } else {
                error = -2002;
                false
            };
            if found {
                q.audio_clear = true;
                q.audio_pcm.clear();
            }
            finish_void(regs, 4);
        }
        sel::PREROLL_MOVIE => {
            // PrerollMovie(Movie, TimeValue time, Fixed rate) -> OSError word.
            let movie = rd32(tb, 8);
            let time = rd32(tb, 4);
            let rate = rd32(tb, 0) as i32;
            if let Some(m) = q.movies.get_mut(&movie) {
                m.current_time = time;
                m.rate = rate;
                draw_after.push(movie);
            } else {
                error = -2002;
            }
            if error == 0 {
                q.audio_clear = true;
                q.audio_pcm.clear();
                finish_word(tb, regs, 12, 0);
            } else {
                finish_word(tb, regs, 12, -2002);
            }
        }
        sel::GET_MOVIE_PREVIEW_MODE => {
            let movie = rd32(tb, 0);
            let _ = find_movie(q, movie);
            finish_word(tb, regs, 4, 0);
        }
        sel::SET_MOVIE_PREVIEW_MODE => {
            let movie = rd32(tb, 2);
            let use_preview = rd16(tb, 0) != 0;
            let found = if let Some(m) = q.movies.get_mut(&movie) {
                if use_preview {
                    m.current_time = m.preview_time;
                }
                draw_after.push(movie);
                true
            } else {
                error = -2002;
                false
            };
            if found {
                q.audio_clear = true;
                q.audio_pcm.clear();
            }
            finish_void(regs, 6);
        }
        sel::SHOW_MOVIE_POSTER => {
            let movie = rd32(tb, 0);
            let found = if let Some(m) = q.movies.get_mut(&movie) {
                m.current_time = m.poster_time;
                draw_after.push(movie);
                true
            } else {
                error = -2002;
                false
            };
            if found {
                q.audio_clear = true;
                q.audio_pcm.clear();
            }
            finish_void(regs, 4);
        }
        sel::UPDATE_MOVIE => {
            let movie = rd32(tb, 0);
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            draw_after.push(movie);
            finish_word(tb, regs, 4, 0);
        }
        sel::GET_MOVIE_TIME_BASE => {
            let movie = rd32(tb, 0);
            let value = find_movie(q, movie).map(|m| m.ptr).unwrap_or(0);
            if value == 0 {
                error = -2002;
            }
            finish_long(tb, regs, 4, value);
        }
        sel::GET_MOVIE_PICT | sel::GET_MOVIE_POSTER_PICT => {
            let movie = if selector == sel::GET_MOVIE_PICT {
                rd32(tb, 4)
            } else {
                rd32(tb, 0)
            };
            if find_movie(q, movie).is_none() {
                error = -2002;
            }
            finish_long(tb, regs, if selector == sel::GET_MOVIE_PICT { 8 } else { 4 }, 0);
        }
        sel::NEW_CALLBACK => {
            let tb_ptr = rd32(tb, 2);
            let _cb_type = rd16(tb, 0);
            if tb_ptr == 0 {
                finish_long(tb, regs, 6, 0);
            } else {
                let cb = tb.mem.new_ptr(16, true);
                if cb != 0 {
                    q.callbacks.insert(cb, tb_ptr);
                }
                finish_long(tb, regs, 6, cb);
            }
        }
        sel::DISPOSE_CALLBACK => {
            let cb = rd32(tb, 0);
            q.call_when.remove(&cb);
            if q.callbacks.remove(&cb).is_some() {
                tb.mem.dispose_ptr(cb);
            }
            finish_void(regs, 4);
        }
        sel::CALL_ME_WHEN => {
            // CallMeWhen(cb, callBackProc, long refCon, long param1,
            //            long param2, long param3) -> OSError word.
            let param3 = rd32(tb, 0);
            let param2 = rd32(tb, 4);
            let param1 = rd32(tb, 8);
            let refcon = rd32(tb, 12);
            let proc = rd32(tb, 16);
            let cb = rd32(tb, 20);
            if cb != 0 {
                let timebase = q.callbacks.get(&cb).copied().unwrap_or(0);
                q.call_when.insert(
                    cb,
                    CallWhen {
                        cb,
                        proc,
                        refcon,
                        param1,
                        param2,
                        param3,
                        timebase,
                        owner_code: current_code,
                        fired: false,
                    },
                );
            }
            finish_word(tb, regs, 24, 0);
        }
        sel::CONVERT_TIME_SCALE => {
            let trec = rd32(tb, 4);
            let new_scale = rd32(tb, 0) as i32;
            if trec != 0 && new_scale != 0 {
                let hi = tb.mem.read_u32(trec) as i32;
                let lo = tb.mem.read_u32(trec.wrapping_add(4));
                let scale = tb.mem.read_u32(trec.wrapping_add(8)) as i32;
                if scale > 0 {
                    let value = ((hi as i64) << 32) | (lo as i64);
                    let converted = ((value as i128) * (new_scale as i128) / (scale as i128)) as i64;
                    tb.mem.write_u32(trec, (converted >> 32) as u32);
                    tb.mem.write_u32(trec.wrapping_add(4), converted as u32);
                    tb.mem.write_u32(trec.wrapping_add(8), new_scale as u32);
                }
            }
            finish_void(regs, 8);
        }
        sel::NEW_MOVIE_CONTROLLER => {
            // NewMovieController(Movie, const Rect*, long flags) -> ComponentInstance
            let movie = rd32(tb, 8);
            let rect_ptr = rd32(tb, 4);
            let _flags = rd32(tb, 0);
            let rect = if rect_ptr != 0 {
                Rect::read(&mut tb.mem, rect_ptr)
            } else {
                Rect::new(0, 0, 0, 0)
            };
            if find_movie(q, movie).is_none() {
                error = -2002;
                finish_long(tb, regs, 12, 0);
            } else {
                let ptr = tb.mem.new_ptr(16, true);
                if ptr == 0 {
                    error = -108;
                    finish_long(tb, regs, 12, 0);
                } else {
                    let bar = Rect::new(
                        rect.bottom,
                        rect.left,
                        rect.bottom.saturating_add(20),
                        rect.right,
                    );
                    let ctrl = Controller {
                        movie,
                        bounds: bar,
                    };
                    q.controllers.insert(ptr, ctrl);
                    finish_long(tb, regs, 12, ptr);
                }
            }
        }
        sel::DISPOSE_MOVIE_CONTROLLER => {
            let mc = rd32(tb, 0);
            if q.controllers.remove(&mc).is_some() {
                tb.mem.dispose_ptr(mc);
            }
            finish_void(regs, 4);
        }
        sel::OPEN_MOVIE_FILE => {
            // OpenMovieFile(const FSSpec*, short *resRefNum, SInt8 permission)
            let permission = tb.mem.read_u8(sp);
            let res_ref_ptr = rd32(tb, 2);
            let fs_ptr = rd32(tb, 6);
            let _ = permission;
            let (name, par_id) = if fs_ptr != 0 {
                let name_ptr = fs_ptr.wrapping_add(6);
                let len = usize::from(tb.mem.read_u8(name_ptr));
                let bytes = tb.mem.read_bytes(name_ptr.wrapping_add(1), len.min(255));
                (
                    ad_resource::macroman::decode(&bytes),
                    tb.mem.read_u32(fs_ptr.wrapping_add(2)),
                )
            } else {
                (String::new(), 0)
            };
            let resolved = dir_paths
                .get(&par_id)
                .and_then(|parent| crate::resolve_under_dir_public(parent, &name))
                .or_else(|| {
                    volume_root
                        .as_deref()
                        .and_then(|root| crate::resolve_volume_path_in(root, &name))
                });
            let result = match resolved {
                Some(path) if path.is_file() => {
                    let mut refnum = q.next_file_ref;
                    if refnum == 0 {
                        refnum = 200;
                    }
                    q.next_file_ref = refnum.wrapping_add(1).max(200);
                    q.files.insert(refnum, MovieFile { path });
                    if res_ref_ptr != 0 {
                        tb.mem.write_u16(res_ref_ptr, refnum as u16);
                    }
                    0
                }
                _ => -43, // fnfErr
            };
            error = result;
            finish_word(tb, regs, 10, result);
        }
        sel::CLOSE_MOVIE_FILE => {
            let refnum = rd16(tb, 0) as i16;
            let result = if q.files.remove(&refnum).is_some() {
                0
            } else {
                -50 // paramErr
            };
            error = result;
            finish_word(tb, regs, 2, result);
        }
        sel::NEW_MOVIE_FROM_FILE => {
            // NewMovieFromFile(Movie *theMovie, short resRefNum, short *resId,
            //                  StringPtr resName, short newMovieFlags,
            //                  Boolean *dataRefWasChanged)
            let movie_ptr = rd32(tb, 16);
            let refnum = rd16(tb, 14) as i16;
            let res_id_ptr = rd32(tb, 10);
            let res_name_ptr = rd32(tb, 6);
            let _flags = rd16(tb, 4);
            let changed_ptr = rd32(tb, 0);
            let mut result: i16 = 0;
            let mut wanted_id = None;
            if res_id_ptr != 0 {
                let v = tb.mem.read_u16(res_id_ptr) as i16;
                if v != 0 {
                    wanted_id = Some(v);
                }
            }
            let Some(file) = q.files.get(&refnum).cloned() else {
                result = -50;
                q.error = result;
                finish_word(tb, regs, 20, result);
                return;
            };
            match load_movie_from_path(&file.path, wanted_id, mounted_hfs) {
                Ok((parsed, used_id)) => {
                    let ptr = tb.mem.new_ptr(16, true);
                    if ptr == 0 {
                        result = -108;
                    } else {
                        for i in 0..16u32 {
                            tb.mem.write_u8(ptr.wrapping_add(i), 0);
                        }
                        let parsed_audio = parsed.audio.clone();
                        let mut tracks = parsed.tracks;
                        for t in &mut tracks {
                            let tp = tb.mem.new_ptr(16, true);
                            if tp == 0 {
                                result = -108;
                                break;
                            }
                            for i in 0..16u32 {
                                tb.mem.write_u8(tp.wrapping_add(i), 0);
                            }
                            // store track id in low-level opaque block
                            tb.mem.write_u32(tp, t.track_id);
                            t.ptr = tp;
                        }
                        if result != 0 {
                            for t in &tracks {
                                if t.ptr != 0 {
                                    tb.mem.dispose_ptr(t.ptr);
                                }
                            }
                            tb.mem.dispose_ptr(ptr);
                        } else {
                            let video_state = parsed.video.clone().map(|v| {
                                let data = std::fs::read(&file.path).unwrap_or_default();
                                let decoder = VideoDecoder::new(v.codec, v.width as usize, v.height as usize);
                                MovieVideo {
                                    codec: v.codec,
                                    width: v.width as usize,
                                    height: v.height as usize,
                                    depth: v.depth,
                                    timescale: v.timescale,
                                    sample_starts: v.sample_starts,
                                    sample_sizes: v.sample_sizes,
                                    sample_offsets: v.sample_offsets,
                                    sync_samples: v.sync_samples,
                                    data,
                                    decoder,
                                    current_sample: None,
                                    frame_valid: false,
                                }
                            });
                            let audio_state = parsed_audio
                                .as_ref()
                                .and_then(|a| load_movie_audio(a, &file.path));
                            let movie = Movie {
                                ptr,
                                box_rect: parsed.box_rect,
                                timescale: parsed.timescale,
                                duration: parsed.duration,
                                rate: 0,
                                preferred_rate: parsed.rate,
                                volume: parsed.volume,
                                preferred_volume: parsed.volume,
                                preview_time: parsed.preview_time,
                                preview_duration: parsed.preview_duration,
                                poster_time: parsed.poster_time,
                                selection_time: parsed.selection_time,
                                selection_duration: parsed.selection_duration,
                                current_time: parsed.current_time,
                                creation_time: parsed.creation_time,
                                modification_time: parsed.modification_time,
                                active: false,
                                matrix: parsed.matrix,
                                tracks,
                                gworld_port: 0,
                                gworld_gdh: 0,
                            };
                            write_u32_mem(tb, movie_ptr, ptr);
                            if let Some(rid) = used_id {
                                write_u16_mem(tb, res_id_ptr, rid as u16);
                            }
                            if res_name_ptr != 0 {
                                let fname = file
                                    .path
                                    .file_name()
                                    .map(|s| s.to_string_lossy().into_owned())
                                    .unwrap_or_default();
                                let bytes = fname.as_bytes();
                                let n = bytes.len().min(255);
                                tb.mem.write_u8(res_name_ptr, n as u8);
                                tb.mem
                                    .write_bytes(res_name_ptr.wrapping_add(1), &bytes[..n]);
                            }
                            if changed_ptr != 0 {
                                tb.mem.write_u8(changed_ptr, 0);
                            }
                            q.movies.insert(ptr, movie);
                            if let Some(video) = video_state {
                                if !video.data.is_empty() {
                                    if diag {
                                        eprintln!(
                                            "[qt] video {:?} {}x{} depth={} samples={} syncs={}",
                                            video.codec, video.width, video.height, video.depth,
                                            video.sample_sizes.len(), video.sync_samples.len()
                                        );
                                    }
                                    q.videos.insert(ptr, video);
                                }
                            }
                            if let Some(audio) = audio_state {
                                if diag {
                                    eprintln!(
                                        "[qt] audio {}Hz {}ch frames={}",
                                        audio.sample_rate,
                                        audio.channels,
                                        audio.frames()
                                    );
                                }
                                q.audios.insert(ptr, audio);
                            }
                        }
                    }
                }
                Err(e) => result = e,
            }
            error = result;
            finish_word(tb, regs, 20, result);
        }
        _ => {
            handled = false;
        }
    }
    if !handled {
        // Unknown selector: consult the generated signature table so the
        // stack stays balanced and callers see a harmless zero result.
        if let Some((arg_total, result_bytes, name)) = signature(selector) {
            if diag {
                eprintln!("[qt] unimplemented {name} (selector {selector:#06x})");
            }
            error = -2002;
            match result_bytes {
                2 => finish_word(tb, regs, arg_total, 0),
                4 => finish_long(tb, regs, arg_total, 0),
                _ => finish_void(regs, arg_total),
            }
        } else {
            if diag {
                eprintln!("[qt] unknown selector {selector:#06x}");
            }
            error = -2002;
            // No signature: leave SP alone, which is safer than guessing.
        }
    }
    if selector != sel::GET_MOVIES_ERROR && selector != sel::GET_MOVIES_STICKY_ERROR {
        q.error = error;
    }
    for ptr in draw_after {
        if state.quicktime.movies.contains_key(&ptr) {
            draw_movie(tb, state, ptr);
        }
    }
}

/// Codec Manager / Standard File trap (`$AAA3`).
///
/// The parts QuickTime Tools needs are the Codec Manager version and the
/// Standard File preview entry points it uses to pick a movie.  The host has
/// no interactive file dialog, so the dialog calls cancel cleanly by clearing
/// `StandardFileReply.sfGood`; the caller can then present its own prompt.
pub(crate) fn codec_dispatch(
    tb: &mut Toolbox,
    state: &mut XcmdState,
    regs: &mut dyn Registers,
) {
    let selector = regs.data(0);
    let sp = regs.sp();
    if state.diag {
        eprintln!("[codec] selector {selector:#x} sp={sp:#x}");
    }
    match selector {
        0x00 => {
            // CodecManagerVersion(long *version) -> OSError word.
            let out = tb.mem.read_u32(sp);
            if out != 0 {
                tb.mem.write_u32(out, 0x0001_0000);
            }
            let new_sp = sp.wrapping_add(4);
            regs.set_sp(new_sp);
            tb.mem.write_u16(new_sp, 0);
        }
        0x43 => {
            // StandardGetFilePreview(FileFilterUPP, short numTypes,
            //                        ConstSFTypeListPtr, StandardFileReply*)
            let reply = tb.mem.read_u32(sp);
            if reply != 0 {
                tb.mem.write_u16(reply, 0); // sfGood = false
            }
            let new_sp = sp.wrapping_add(14);
            regs.set_sp(new_sp);
        }
        0x44 => {
            // CustomGetFilePreview(... 11 arguments, StandardFileReply* at
            // stack offset 26).  Cancel, like the standard preview dialog.
            let reply = tb.mem.read_u32(sp.wrapping_add(26));
            if reply != 0 {
                tb.mem.write_u16(reply, 0);
            }
            let new_sp = sp.wrapping_add(40);
            regs.set_sp(new_sp);
        }
        _ => {
            if let Some((arg_total, result_bytes, name)) = codec_signature(selector) {
                if state.diag {
                    eprintln!("[codec] unimplemented {name} (selector {selector:#x})");
                }
                let new_sp = sp.wrapping_add(arg_total);
                regs.set_sp(new_sp);
                match result_bytes {
                    2 => tb.mem.write_u16(new_sp, (-2002i16) as u16),
                    4 => tb.mem.write_u32(new_sp, (-2002i32) as u32),
                    _ => {}
                }
            } else {
                if state.diag {
                    eprintln!("[codec] unknown selector {selector:#x}");
                }
            }
        }
    }
}

fn codec_signature(_selector: u32) -> Option<(u32, u8, &'static str)> {
    None
}


fn step_movie_time(state: &QuickTimeState, movie_ptr: u32, steps: i32) -> Option<u32> {
    let movie = state.movies.get(&movie_ptr)?;
    if let Some(video) = state.videos.get(&movie_ptr) {
        if !video.sample_starts.is_empty() {
            let current = video.sample_for_time(movie.current_time, movie.timescale)?;
            let next = if steps >= 0 {
                (current + steps as usize).min(video.sample_starts.len() - 1)
            } else {
                current.saturating_sub((-steps) as usize)
            };
            let media_time = video.sample_starts[next];
            let converted = (u64::from(media_time) * u64::from(movie.timescale.max(1))
                / u64::from(video.timescale.max(1)))
            .min(u64::from(u32::MAX)) as u32;
            return Some(converted.min(movie.duration));
        }
    }
    let delta = i64::from(steps) * i64::from(movie.timescale.max(1)) / 15;
    Some((i64::from(movie.current_time) + delta).clamp(0, i64::from(movie.duration)) as u32)
}

/// Component Manager trap (`$A82A`).  Movie XCMDs use the older QuickTime
/// Component Manager calling convention: D0=0 and a 32-bit selector at SP+0
/// for component functions, or D0=8 + an instance for CloseComponent.
pub(crate) fn component_dispatch(
    tb: &mut Toolbox,
    state: &mut XcmdState,
    regs: &mut dyn Registers,
) {
    let d0 = regs.data(0) & 0xFFFF;
    let sp = regs.sp();
    if state.diag {
        eprintln!("[component] d0={d0:#06x} sp={sp:#x}");
    }
    if d0 != 0 {
        match d0 as u16 {
            0x0008 => {
                // CloseComponent(ComponentInstance): OSError word.
                let inst = tb.mem.read_u32(sp);
                if state.quicktime.controllers.remove(&inst).is_some() {
                    tb.mem.dispose_ptr(inst);
                }
                let new_sp = sp.wrapping_add(4);
                regs.set_sp(new_sp);
                tb.mem.write_u16(new_sp, 0);
            }
            _ => {
                // Leave the stack untouched only if we know nothing; most
                // callers do not use other direct Component Manager calls.
                if state.diag {
                    eprintln!("[component] unimplemented direct selector {d0:#x}");
                }
                let (args, res) = component_signature(d0 as u32).unwrap_or((0, 0));
                let new_sp = sp.wrapping_add(args);
                regs.set_sp(new_sp);
                if res == 2 {
                    tb.mem.write_u16(new_sp, (-2002i16) as u16);
                } else if res == 4 {
                    tb.mem.write_u32(new_sp, (-2002i32) as u32);
                }
            }
        }
        return;
    }
    let selector = tb.mem.read_u32(sp);
    if state.diag {
        eprintln!("[component] selector {selector:#010x} sp={sp:#x}");
    }
    let (args_total, result_size) = match selector {
        0x0002_0005 => (10, 4), // MCGetIndMovie(mc, short index) -> Movie
        0x0002_000A => (10, 4), // MCSetControllerAttached(mc, Boolean)
        0x0002_000E => (10, 4), // MCSetVisible(mc, Boolean)
        0x0006_0009 => (14, 4), // MCDoAction(mc, short action, void* params)
        0x0004_0014 => (12, 4), // MCMovieChanged(mc, Movie)
        0x0004_0010 => (12, 4), // MCGetControllerBoundsRect(mc, Rect*)
        0x0004_0008 => (12, 4), // MCSetActionFilter(mc, filter)
        0x0004_0007 => (12, 4), // MCIsPlayerEvent(mc, EventRecord*)
        0x0000_001A => (8, 4),  // MCIdle(mc)
        _ => component_signature(selector).unwrap_or((0, 0)),
    };
    let new_sp = sp.wrapping_add(args_total);
    let mut result: u32 = 0;
    let mut redraw_movie: Option<u32> = None;
    match selector {
        0x0002_0005 => {
            // MCGetIndMovie: index 1 is the movie.
            let index = tb.mem.read_u16(sp.wrapping_add(4)) as i16;
            let mc = tb.mem.read_u32(sp.wrapping_add(6));
            if index == 1 {
                if let Some(ctrl) = state.quicktime.controllers.get(&mc) {
                    result = ctrl.movie;
                }
            }
        }
        0x0004_0010 => {
            // MCGetControllerBoundsRect(mc, Rect* bounds)
            let bounds_ptr = tb.mem.read_u32(sp.wrapping_add(4));
            let mc = tb.mem.read_u32(sp.wrapping_add(8));
            if bounds_ptr != 0 {
                let rect = state
                    .quicktime
                    .controllers
                    .get(&mc)
                    .map(|c| c.bounds)
                    .unwrap_or(Rect::new(0, 0, 0, 0));
                rect.write(&mut tb.mem, bounds_ptr);
            }
        }
        0x0004_0014 => {
            // MCMovieChanged(mc, movie) - track current movie on controller.
            let movie = tb.mem.read_u32(sp.wrapping_add(4));
            let mc = tb.mem.read_u32(sp.wrapping_add(8));
            if let Some(ctrl) = state.quicktime.controllers.get_mut(&mc) {
                ctrl.movie = movie;
            }
        }
        0x0006_0009 => {
            // MCDoAction(mc, short action, void *params)
            let mc = tb.mem.read_u32(sp.wrapping_add(10));
            let action = tb.mem.read_u16(sp.wrapping_add(8)) as i16;
            let param = tb.mem.read_u32(sp.wrapping_add(4));
            let movie_ptr = state
                .quicktime
                .controllers
                .get(&mc)
                .map(|ctrl| ctrl.movie);
            if let Some(movie_ptr) = movie_ptr {
                match action {
                    8 => {
                        // mcActionPlay: params is the Fixed play rate.
                        if let Some(m) = state.quicktime.movies.get_mut(&movie_ptr) {
                            m.rate = param as i32;
                        }
                        redraw_movie = Some(movie_ptr);
                    }
                    12 => {
                        // mcActionGoToTime: params is a TimeRecord*.
                        if param != 0 {
                            let time = tb.mem.read_u32(param.wrapping_add(4));
                            if let Some(m) = state.quicktime.movies.get_mut(&movie_ptr) {
                                m.current_time = time;
                            }
                            redraw_movie = Some(movie_ptr);
                        }
                    }
                    14 => {
                        if let Some(m) = state.quicktime.movies.get_mut(&movie_ptr) {
                            m.volume = param as i16;
                        }
                    }
                    15 => {
                        if param != 0 {
                            let volume = state
                                .quicktime
                                .movies
                                .get(&movie_ptr)
                                .map(|m| m.volume)
                                .unwrap_or(0);
                            tb.mem.write_u16(param, volume as u16);
                        }
                    }
                    18 => {
                        // Step one frame forward/backward, using the video
                        // sample table when available.
                        let steps = param as i32;
                        let new_time = step_movie_time(&state.quicktime, movie_ptr, steps);
                        if let Some(time) = new_time {
                            if let Some(m) = state.quicktime.movies.get_mut(&movie_ptr) {
                                m.current_time = time;
                            }
                        }
                        redraw_movie = Some(movie_ptr);
                    }
                    1 | 2 => {
                        redraw_movie = Some(movie_ptr);
                    }
                    _ => {}
                }
            }
        }
        0x0000_001A => {
            // MCIdle(mc)
            let mc = tb.mem.read_u32(sp.wrapping_add(4));
            if let Some(ctrl) = state.quicktime.controllers.get(&mc) {
                redraw_movie = Some(ctrl.movie);
            } else if state.quicktime.movies.contains_key(&mc) {
                redraw_movie = Some(mc);
            }
        }
        0x0002_000A | 0x0002_000E | 0x0004_0008 | 0x0004_0007 => {
            // Attachment/visibility/filter/event bookkeeping.
        }
        _ => {}
    }
    if let Some(movie_ptr) = redraw_movie {
        if state.quicktime.movies.contains_key(&movie_ptr) {
            draw_movie(tb, state, movie_ptr);
        }
    }
    regs.set_sp(new_sp);
    match result_size {
        2 => tb.mem.write_u16(new_sp, result as u16),
        4 => tb.mem.write_u32(new_sp, result),
        _ => {}
    }
}

fn component_signature(_selector: u32) -> Option<(u32, u8)> {
    None
}

fn signature(selector: u16) -> Option<(u32, u8, &'static str)> {
    // Generated from classic QuickTime dispatch signatures; used only for
    // unimplemented selectors to keep the stack balanced.
    SIGNATURES
        .iter()
        .find(|(sel, _, _, _)| *sel == selector)
        .map(|(_, args, res, name)| (*args, *res, *name))
}

// (selector, total argument bytes including 1-byte args padded to 2,
//  result size in bytes (0/2/4), name).  Filled in below.
include!("qt_signatures.rs");


#[cfg(test)]
mod tests {
    use super::*;

    fn atom(typ: &[u8; 4], body: &[u8]) -> Vec<u8> {
        let mut out = Vec::with_capacity(8 + body.len());
        out.extend_from_slice(&((8 + body.len()) as u32).to_be_bytes());
        out.extend_from_slice(typ);
        out.extend_from_slice(body);
        out
    }

    fn u32_bytes(v: u32) -> [u8; 4] {
        v.to_be_bytes()
    }

    fn mvhd(timescale: u32, duration: u32, rate: u32, volume: u16) -> Vec<u8> {
        let mut b = vec![0u8; 100];
        b[12..16].copy_from_slice(&u32_bytes(timescale));
        b[16..20].copy_from_slice(&u32_bytes(duration));
        b[20..24].copy_from_slice(&u32_bytes(rate));
        b[24..26].copy_from_slice(&volume.to_be_bytes());
        // identity matrix
        b[36..40].copy_from_slice(&u32_bytes(0x0001_0000));
        b[52..56].copy_from_slice(&u32_bytes(0x0001_0000));
        b[68..72].copy_from_slice(&u32_bytes(0x4000_0000));
        atom(b"mvhd", &b)
    }

    fn tkhd(track_id: u32, width: u32, height: u32, duration: u32) -> Vec<u8> {
        let mut b = vec![0u8; 84];
        b[12..16].copy_from_slice(&u32_bytes(track_id));
        b[20..24].copy_from_slice(&u32_bytes(duration));
        // identity matrix at offset 40
        b[40..44].copy_from_slice(&u32_bytes(0x0001_0000));
        b[56..60].copy_from_slice(&u32_bytes(0x0001_0000));
        b[72..76].copy_from_slice(&u32_bytes(0x4000_0000));
        b[76..80].copy_from_slice(&u32_bytes(width));
        b[80..84].copy_from_slice(&u32_bytes(height));
        atom(b"tkhd", &b)
    }

    fn mdhd(timescale: u32, duration: u32) -> Vec<u8> {
        let mut b = vec![0u8; 24];
        b[12..16].copy_from_slice(&u32_bytes(timescale));
        b[16..20].copy_from_slice(&u32_bytes(duration));
        atom(b"mdhd", &b)
    }

    fn hdlr(kind: &[u8; 4]) -> Vec<u8> {
        let mut b = vec![0u8; 32];
        b[8..12].copy_from_slice(kind);
        atom(b"hdlr", &b)
    }

    fn trak(id: u32, w: u32, h: u32, kind: &[u8; 4]) -> Vec<u8> {
        let tkhd = tkhd(id, w << 16, h << 16, 1200);
        let mdhd = mdhd(600, 1200);
        let hdlr = hdlr(kind);
        let mut mdia = Vec::new();
        mdia.extend_from_slice(&mdhd);
        mdia.extend_from_slice(&hdlr);
        let mdia = atom(b"mdia", &mdia);
        let mut body = Vec::new();
        body.extend_from_slice(&tkhd);
        body.extend_from_slice(&mdia);
        atom(b"trak", &body)
    }

    #[test]
    fn parse_moov_reads_movie_header_and_track_bounds() {
        let mut body = Vec::new();
        body.extend_from_slice(&mvhd(600, 60640, 0x0001_0000, 0x00ff));
        body.extend_from_slice(&trak(1, 320, 240, b"vide"));
        body.extend_from_slice(&trak(2, 0, 0, b"soun"));
        let mut data = Vec::new();
        // Put moov after an mdat atom, matching classic flattened movies.
        data.extend_from_slice(&atom(b"mdat", &[0u8; 32]));
        data.extend_from_slice(&atom(b"moov", &body));
        let moov = find_movie_in_data(&data).expect("moov found");
        let parsed = parse_moov(&moov).expect("parsed");
        assert_eq!(parsed.timescale, 600);
        assert_eq!(parsed.duration, 60640);
        assert_eq!(parsed.rate, 0x0001_0000);
        assert_eq!(parsed.volume, 0xff);
        assert_eq!(parsed.tracks.len(), 2);
        assert_eq!(parsed.tracks[0].track_id, 1);
        assert_eq!(parsed.tracks[0].width, 320);
        assert_eq!(parsed.tracks[0].height, 240);
        assert!(parsed.tracks[1].is_audio);
        assert_eq!(parsed.box_rect, Rect::new(0, 0, 240, 320));
        assert_eq!(parsed.selection_time, 0);
        assert_eq!(parsed.selection_duration, 60640);
    }

    #[test]
    fn malformed_atoms_are_rejected_without_panicking() {
        assert!(parse_moov(&[]).is_none());
        assert!(parse_moov(&atom(b"moov", &[0xff; 7])).is_none());
        assert!(parse_moov(&atom(b"mvhd", &[0u8; 12])).is_none());
        let mut lopsided = Vec::new();
        lopsided.extend_from_slice(&atom(b"moov", &atom(b"trak", &[0u8; 99])));
        assert!(parse_moov(&lopsided).is_none());
    }

    #[test]
    fn parse_moov_reads_video_sample_tables() {
        let mut stsd_entry = vec![0u8; 86];
        stsd_entry[0..4].copy_from_slice(&86u32.to_be_bytes());
        stsd_entry[4..8].copy_from_slice(b"cvid");
        stsd_entry[32..34].copy_from_slice(&320u16.to_be_bytes());
        stsd_entry[34..36].copy_from_slice(&240u16.to_be_bytes());
        stsd_entry[82..84].copy_from_slice(&24u16.to_be_bytes());
        let mut stsd = vec![0u8; 8];
        stsd[4..8].copy_from_slice(&1u32.to_be_bytes());
        stsd.extend_from_slice(&stsd_entry);

        let mut stts = vec![0u8; 4];
        stts.extend_from_slice(&2u32.to_be_bytes());
        stts.extend_from_slice(&1u32.to_be_bytes());
        stts.extend_from_slice(&600u32.to_be_bytes());
        stts.extend_from_slice(&1u32.to_be_bytes());
        stts.extend_from_slice(&40u32.to_be_bytes());

        let mut stsc = vec![0u8; 4];
        stsc.extend_from_slice(&1u32.to_be_bytes());
        stsc.extend_from_slice(&1u32.to_be_bytes());
        stsc.extend_from_slice(&1u32.to_be_bytes());
        stsc.extend_from_slice(&1u32.to_be_bytes());

        let mut stsz = vec![0u8; 4];
        stsz.extend_from_slice(&0u32.to_be_bytes());
        stsz.extend_from_slice(&2u32.to_be_bytes());
        stsz.extend_from_slice(&100u32.to_be_bytes());
        stsz.extend_from_slice(&150u32.to_be_bytes());

        let mut stco = vec![0u8; 4];
        stco.extend_from_slice(&2u32.to_be_bytes());
        stco.extend_from_slice(&1000u32.to_be_bytes());
        stco.extend_from_slice(&2000u32.to_be_bytes());

        let mut stbl = Vec::new();
        stbl.extend_from_slice(&atom(b"stsd", &stsd));
        stbl.extend_from_slice(&atom(b"stts", &stts));
        stbl.extend_from_slice(&atom(b"stsc", &stsc));
        stbl.extend_from_slice(&atom(b"stsz", &stsz));
        stbl.extend_from_slice(&atom(b"stco", &stco));
        let minf = atom(b"minf", &atom(b"stbl", &stbl));
        let mut mdia = Vec::new();
        mdia.extend_from_slice(&mdhd(600, 640));
        mdia.extend_from_slice(&hdlr(b"vide"));
        mdia.extend_from_slice(&minf);
        let mut trak_body = Vec::new();
        trak_body.extend_from_slice(&tkhd(1, 320 << 16, 240 << 16, 640));
        trak_body.extend_from_slice(&atom(b"mdia", &mdia));
        let mut body = mvhd(600, 640, 0x0001_0000, 0x00ff);
        body.extend_from_slice(&atom(b"trak", &trak_body));
        let moov = atom(b"moov", &body);
        let parsed = parse_moov(&moov).expect("parsed");
        let video = parsed.video.expect("video track");
        assert_eq!(video.codec, VideoCodec::Cinepak);
        assert_eq!((video.width, video.height), (320, 240));
        assert_eq!(video.depth, 24);
        assert_eq!(video.timescale, 600);
        assert_eq!(video.sample_starts, vec![0, 600]);
        assert_eq!(video.sample_sizes, vec![100, 150]);
        assert_eq!(video.sample_offsets, vec![1000, 2000]);
    }

    #[test]
    fn parse_moov_reads_raw_audio_chunks() {
        let mut entry = vec![0u8; 36];
        entry[0..4].copy_from_slice(&36u32.to_be_bytes());
        entry[4..8].copy_from_slice(b"raw ");
        entry[24..26].copy_from_slice(&1u16.to_be_bytes()); // channels
        entry[26..28].copy_from_slice(&8u16.to_be_bytes()); // bits
        entry[32..36].copy_from_slice(&(11127u32 << 16).to_be_bytes());
        let mut stsd = vec![0u8; 8];
        stsd[4..8].copy_from_slice(&1u32.to_be_bytes());
        stsd.extend_from_slice(&entry);
        let mut stsc = vec![0u8; 4];
        stsc.extend_from_slice(&1u32.to_be_bytes());
        stsc.extend_from_slice(&1u32.to_be_bytes());
        stsc.extend_from_slice(&2u32.to_be_bytes());
        stsc.extend_from_slice(&1u32.to_be_bytes());
        let mut stsz = vec![0u8; 4];
        stsz.extend_from_slice(&1u32.to_be_bytes()); // sample_size
        stsz.extend_from_slice(&4u32.to_be_bytes()); // sample_count
        let mut stco = vec![0u8; 4];
        stco.extend_from_slice(&2u32.to_be_bytes());
        stco.extend_from_slice(&500u32.to_be_bytes());
        stco.extend_from_slice(&600u32.to_be_bytes());
        let mut stbl = Vec::new();
        stbl.extend_from_slice(&atom(b"stsd", &stsd));
        stbl.extend_from_slice(&atom(b"stsc", &stsc));
        stbl.extend_from_slice(&atom(b"stsz", &stsz));
        stbl.extend_from_slice(&atom(b"stco", &stco));
        let minf = atom(b"minf", &atom(b"stbl", &stbl));
        let mut mdia = Vec::new();
        mdia.extend_from_slice(&mdhd(11127, 4));
        mdia.extend_from_slice(&hdlr(b"soun"));
        mdia.extend_from_slice(&minf);
        let mut trak_body = Vec::new();
        trak_body.extend_from_slice(&tkhd(2, 0, 0, 4));
        trak_body.extend_from_slice(&atom(b"mdia", &mdia));
        let mut body = mvhd(600, 4, 0x0001_0000, 0x0100);
        body.extend_from_slice(&atom(b"trak", &trak_body));
        let parsed = parse_moov(&atom(b"moov", &body)).expect("parsed");
        let audio = parsed.audio.expect("audio track");
        assert_eq!(audio.codec, AudioCodec::RawU8);
        assert_eq!(audio.channels, 1);
        assert_eq!(audio.sample_rate, 11127);
        assert_eq!(audio.chunks.len(), 2);
        assert_eq!((audio.chunks[0].offset, audio.chunks[0].size), (500, 2));
        assert_eq!((audio.chunks[1].offset, audio.chunks[1].size), (600, 2));
    }

    #[test]
    fn render_audio_resamples_and_duplicates_mono_to_stereo() {
        let audio = MovieAudio {
            sample_rate: 44100,
            channels: 1,
            pcm: vec![0, 16384, 32767, -32768],
        };
        let mut out = Vec::new();
        render_audio_interval(&audio, 44100, 0, 4, 256, &mut out);
        assert_eq!(out.len(), 4 * 4);
        let sample = |frame: usize, channel: usize| -> i16 {
            let at = (frame * 2 + channel) * 2;
            i16::from_le_bytes([out[at], out[at + 1]])
        };
        assert_eq!(sample(0, 0), 0);
        assert_eq!(sample(0, 1), 0);
        assert_eq!(sample(1, 0), 16384);
        assert_eq!(sample(1, 1), 16384);
        assert_eq!(sample(3, 0), -32768);
    }

    #[test]
    fn fixed16_rounds_to_nearest_pixel() {
        assert_eq!(fixed16(0), 0);
        assert_eq!(fixed16(240 << 16), 240);
        assert_eq!(fixed16((112 << 16) + 0x8000), 113);
        assert_eq!(fixed16(-(16 << 16)), -16);
    }
}
