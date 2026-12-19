//! `zacos9-zaccard-xcmd`: the sandboxed 68k HyperCard external host.
//!
//! Two modes:
//! * `--serve` speaks the persistent binary protocol used by ZacCard's
//!   `XcmdClient` (load a resource fork, invoke an XCMD/XFCN, flush patched
//!   `_CopyBits`, read the 640x480 RGB screen).
//! * one-shot `--fork FILE --resource NAME ...` doubles as a compatibility
//!   probe: run a real resource, see the result, the drawn screen and traps.

mod sandbox;

use ad_xcmd::{HostError, XcmdHost};
use std::collections::VecDeque;
use std::fs;
use std::io::{self, BufReader, BufWriter, Read, Write};
use std::path::{Path, PathBuf};
use std::sync::{mpsc, Arc, Mutex};
use std::process::ExitCode;

fn usage() -> ! {
    eprintln!(
        "usage: zacos9-zaccard-xcmd --serve [--volume-root DIR] [--volume-name NAME]\n\
         \x20      zacos9-zaccard-xcmd --fork FILE (--resource NAME | --id N) [--function]\n\
         \x20      [--arg VALUE]... [--it VALUE] [--event WHAT,MESSAGE,H,V[,MODIFIERS[,DELAY]]]...\n\
         \x20      [--out FILE.ppm] [--summary] [--diag] [--flush]\n\
         \x20      [--budget CYCLES] [--volume-root DIR] [--volume-name NAME]\n\
         \x20      [--working-dir DIR] [--fonts DIR_OR_FORK]"
    );
    std::process::exit(2);
}


fn load_font_fork(host: &mut XcmdHost, path: &str) {
    if let Ok(bytes) = fs::read(path) {
        let _ = host.load_font_fork(&bytes);
    }
}

fn load_font_path(host: &mut XcmdHost, path: &str) {
    let meta = match fs::metadata(path) {
        Ok(m) => m,
        Err(_) => return,
    };
    if meta.is_dir() {
        if let Ok(entries) = fs::read_dir(path) {
            let mut files: Vec<_> = entries.flatten().map(|e| e.path()).collect();
            files.sort();
            for file in files {
                if file.is_file() {
                    load_font_fork(host, &file.to_string_lossy());
                }
            }
        }
    } else {
        load_font_fork(host, path);
    }
}

fn load_configured_fonts(host: &mut XcmdHost, extra: Option<&str>) {
    if let Some(path) = extra {
        load_font_path(host, path);
    }
    if let Ok(paths) = std::env::var("ZACCARD_XCMD_FONTS") {
        for path in paths.split(':').filter(|p| !p.is_empty()) {
            load_font_path(host, path);
        }
    }
}

const OP_LOAD_FORK: u8 = 1;
const OP_INVOKE: u8 = 2;
const OP_FLUSH: u8 = 3;
const OP_GET_SCREEN: u8 = 4;
const OP_SHUTDOWN: u8 = 5;
const OP_POST_EVENT: u8 = 6;
const OP_POST_EVENT_LIVE: u8 = 7;
const OP_XWINDOW_LIST: u8 = 8;
const OP_XWINDOW_SHOW: u8 = 9;
const OP_XWINDOW_CLOSE: u8 = 10;
const OP_XWINDOW_SEND: u8 = 11;
const OP_XWINDOW_PROP: u8 = 12;
const OP_XWINDOW_EVENT: u8 = 13;
const OP_XWINDOW_SNAPSHOT: u8 = 14;

enum ReaderMessage {
    Frame(Vec<u8>),
    Eof,
    Error(String),
}

fn read_u8<R: Read>(r: &mut R) -> io::Result<u8> {
    let mut b = [0u8; 1];
    r.read_exact(&mut b)?;
    Ok(b[0])
}

fn read_u16<R: Read>(r: &mut R) -> io::Result<u16> {
    let mut b = [0u8; 2];
    r.read_exact(&mut b)?;
    Ok(u16::from_be_bytes(b))
}

fn read_u32<R: Read>(r: &mut R) -> io::Result<u32> {
    let mut b = [0u8; 4];
    r.read_exact(&mut b)?;
    Ok(u32::from_be_bytes(b))
}

fn read_blob<R: Read>(r: &mut R) -> io::Result<Vec<u8>> {
    let len = read_u32(r)? as usize;
    let mut out = vec![0u8; len];
    r.read_exact(&mut out)?;
    Ok(out)
}

fn put_u32(out: &mut Vec<u8>, value: u32) {
    out.extend_from_slice(&value.to_be_bytes());
}

fn put_blob(out: &mut Vec<u8>, bytes: &[u8]) {
    put_u32(out, bytes.len() as u32);
    out.extend_from_slice(bytes);
}

fn error_frame(message: &str) -> Vec<u8> {
    let mut out = vec![1u8];
    put_blob(&mut out, message.as_bytes());
    out
}

fn write_frame<W: Write>(w: &mut W, payload: &[u8]) -> io::Result<()> {
    w.write_all(&(payload.len() as u32).to_be_bytes())?;
    w.write_all(payload)?;
    w.flush()
}

fn serve(argv: &[String]) -> ExitCode {
    let mut volume_root = None;
    let mut volume_name = String::new();
    let mut working_dir = None;
    let mut diag = false;
    let mut budget = None;
    let mut fonts = None;
    let mut i = 0;
    while i < argv.len() {
        match argv[i].as_str() {
            "--serve" => {}
            "--volume-root" => {
                i += 1;
                volume_root = argv.get(i).cloned();
            }
            "--volume-name" => {
                i += 1;
                if let Some(v) = argv.get(i) {
                    volume_name = v.clone();
                }
            }
            "--working-dir" => {
                i += 1;
                working_dir = argv.get(i).cloned();
            }
            "--diag" => diag = true,
            "--fonts" => {
                i += 1;
                fonts = argv.get(i).cloned();
            }
            "--budget" => {
                i += 1;
                budget = argv.get(i).and_then(|v| v.parse::<u32>().ok());
            }
            _ => {}
        }
        i += 1;
    }
    let mut host = XcmdHost::new();
    load_configured_fonts(&mut host, fonts.as_deref());
    if let Some(budget) = budget {
        host.set_cycle_budget(budget);
    }
    host.set_diag(diag);
    let mounted_hfs = volume_root
        .as_deref()
        .and_then(|root| ad_xcmd::MountedHfs::detect(Path::new(root)));
    let mut sandbox_read: Vec<PathBuf> = volume_root.iter().map(PathBuf::from).collect();
    if let Some(mounted) = &mounted_hfs {
        sandbox_read.push(mounted.image_path().to_path_buf());
    }
    if let Some(root) = volume_root {
        host.set_volume(root, volume_name);
    }
    if let Some(mounted) = mounted_hfs {
        host.set_mounted_hfs(mounted);
    }
    if let Some(dir) = working_dir {
        host.set_working_dir(dir);
    }
    let mut current_fork: Option<String> = None;
    let live_queue: Arc<Mutex<VecDeque<ad_toolbox::events::RawHostEvent>>> =
        Arc::new(Mutex::new(VecDeque::new()));
    host.set_live_event_queue(live_queue.clone());
    let (sender, receiver) = mpsc::channel::<ReaderMessage>();
    std::thread::spawn(move || {
        let stdin = io::stdin();
        let mut input = BufReader::new(stdin.lock());
        loop {
            let mut header = [0u8; 4];
            match input.read_exact(&mut header) {
                Ok(()) => {}
                Err(e) if e.kind() == io::ErrorKind::UnexpectedEof => {
                    let _ = sender.send(ReaderMessage::Eof);
                    return;
                }
                Err(e) => {
                    let _ = sender.send(ReaderMessage::Error(e.to_string()));
                    return;
                }
            }
            let length = u32::from_be_bytes(header) as usize;
            if length > 64 * 1024 * 1024 {
                let _ = sender.send(ReaderMessage::Error("oversized request frame".to_owned()));
                return;
            }
            let mut payload = vec![0u8; length];
            if let Err(e) = input.read_exact(&mut payload) {
                let _ = sender.send(ReaderMessage::Error(e.to_string()));
                return;
            }
            if payload.first() == Some(&OP_POST_EVENT_LIVE) {
                let mut cur = &payload[1..];
                let parsed = (|| -> Option<ad_toolbox::events::RawHostEvent> {
                    let what = read_u16(&mut cur).ok()? as i16;
                    let message = read_u32(&mut cur).ok()?;
                    let h = read_u16(&mut cur).ok()? as i16;
                    let v = read_u16(&mut cur).ok()? as i16;
                    let modifiers = read_u16(&mut cur).ok()?;
                    Some((what, message, h, v, modifiers))
                })();
                if let Some(event) = parsed {
                    if let Ok(mut queue) = live_queue.lock() {
                        queue.push_back(event);
                    }
                }
                continue;
            }
            if sender.send(ReaderMessage::Frame(payload)).is_err() {
                return;
            }
        }
    });
    // The reader thread is spawned before seccomp (which denies clone); it
    // performs only stdin reads.  The main thread that runs emulated 68k code
    // and touches host files gets the full Landlock + seccomp + rlimit sandbox.
    match sandbox::harden(&sandbox_read, &[]) {
        Ok(report) => {
            if diag {
                eprintln!("[sandbox] {report}");
            }
        }
        Err(error) => {
            eprintln!("xcmd helper: sandbox setup failed: {error}");
            return ExitCode::FAILURE;
        }
    }
    let stdout = io::stdout();
    let mut output = BufWriter::new(stdout.lock());

    loop {
        let payload = match receiver.recv() {
            Ok(ReaderMessage::Frame(payload)) => payload,
            Ok(ReaderMessage::Eof) | Err(_) => return ExitCode::SUCCESS,
            Ok(ReaderMessage::Error(e)) => {
                eprintln!("xcmd helper: read: {e}");
                return ExitCode::FAILURE;
            }
        };
        let mut cur = payload.as_slice();
        let opcode = match read_u8(&mut cur) {
            Ok(v) => v,
            Err(_) => {
                let _ = write_frame(&mut output, &error_frame("empty request"));
                continue;
            }
        };
        let response = match opcode {
            OP_LOAD_FORK => {
                let id = read_blob(&mut cur)
                    .map(|b| String::from_utf8_lossy(&b).into_owned());
                let fork = read_blob(&mut cur);
                match (id, fork) {
                    (Ok(id), Ok(fork)) => {
                        if current_fork.as_deref() == Some(id.as_str()) {
                            vec![0u8]
                        } else {
                            match host.load_fork(&fork) {
                                Ok(()) => {
                                    current_fork = Some(id);
                                    vec![0u8]
                                }
                                Err(e) => error_frame(&e.to_string()),
                            }
                        }
                    }
                    _ => error_frame("bad load-fork request"),
                }
            }
            OP_INVOKE => {
                let function = read_u8(&mut cur).unwrap_or(0) != 0;
                let argc = read_u16(&mut cur).unwrap_or(0) as usize;
                let mut args = Vec::with_capacity(argc);
                let mut ok = true;
                for _ in 0..argc {
                    match read_blob(&mut cur) {
                        Ok(b) => args.push(b),
                        Err(_) => {
                            ok = false;
                            break;
                        }
                    }
                }
                let name = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                let it = read_blob(&mut cur).unwrap_or_default();
                let card_width = read_u16(&mut cur).ok();
                let card_height = read_u16(&mut cur).ok();
                match (ok, name) {
                    (true, Ok(name)) => {
                        host.set_it(it);
                        if let (Some(width), Some(height)) = (card_width, card_height) {
                            host.set_card_size(width, height);
                        }
                        match host.call_by_name_raw(&name, function, &args) {
                        Ok(result) => {
                            let mut out = vec![0u8];
                            put_blob(&mut out, result.value.as_deref().unwrap_or("").as_bytes());
                            out.push(u8::from(result.pass));
                            out.push(u8::from(host.flush_needed()));
                            out
                        }
                        Err(e) => {
                            if diag {
                                eprintln!("[serve] invoke {name:?} failed: {e}");
                                print_diag(&mut host);
                            }
                            error_frame(&e.to_string())
                        }
                    }
                    }
                    _ => error_frame("bad invoke request"),
                }
            }
            OP_FLUSH => {
                let width = read_u16(&mut cur).unwrap_or(0);
                let height = read_u16(&mut cur).unwrap_or(0);
                let row_bytes = read_u16(&mut cur).unwrap_or(0);
                let bits = read_blob(&mut cur).unwrap_or_default();
                host.flush_screen_with_bitmap(width, height, row_bytes, &bits);
                vec![0u8]
            }
            OP_XWINDOW_EVENT => {
            // blob title (empty = hit-test topmost visible window at h,v),
            // then what, message, when, h, v, modifiers.
            let title = read_blob(&mut cur)
                .map(|b| ad_resource::macroman::decode(&b));
            let what = read_u16(&mut cur).unwrap_or(0) as i16;
            let message = read_u32(&mut cur).unwrap_or(0);
            let when = read_u32(&mut cur).unwrap_or(0);
            let h = read_u16(&mut cur).unwrap_or(0) as i16;
            let v = read_u16(&mut cur).unwrap_or(0) as i16;
            let modifiers = read_u16(&mut cur).unwrap_or(0);
            match title {
                Ok(title) => {
                    let wanted = (!title.is_empty()).then_some(title.as_str());
                    let event = ad_xcmd::WindowEvent {
                        what,
                        message,
                        when,
                        h,
                        v,
                        modifiers,
                    };
                    match host.dispatch_window_input(wanted, event) {
                        Ok(hit) => {
                            let messages = host.take_pending_messages();
                            let mut out = vec![0u8];
                            out.push(u8::from(hit.is_some()));
                            put_blob(&mut out, hit.as_deref().unwrap_or("").as_bytes());
                            out.extend_from_slice(
                                &(messages.len().min(u16::MAX as usize) as u16).to_be_bytes(),
                            );
                            for msg in messages.into_iter().take(u16::MAX as usize) {
                                put_blob(&mut out, &msg);
                            }
                            out
                        }
                        Err(e) => error_frame(&e.to_string()),
                    }
                }
                Err(_) => error_frame("bad window event request"),
            }
        }
        OP_GET_SCREEN => {
                host.advance_playback(2);
                let (width, height) = host.screen_dimensions();
                let rgb = host.screen_rgb();
                let (audio_clear, audio) = host.take_audio();
                let mut out = vec![0u8];
                out.extend_from_slice(&width.to_be_bytes());
                out.extend_from_slice(&height.to_be_bytes());
                put_blob(&mut out, &rgb);
                out.push(u8::from(audio_clear));
                put_blob(&mut out, &audio);
                out
            }
            OP_POST_EVENT => {
                let what = read_u16(&mut cur).unwrap_or(0) as i16;
                let message = read_u32(&mut cur).unwrap_or(0);
                let h = read_u16(&mut cur).unwrap_or(0) as i16;
                let v = read_u16(&mut cur).unwrap_or(0) as i16;
                let modifiers = read_u16(&mut cur).unwrap_or(0);
                let delay_ticks = read_u32(&mut cur).unwrap_or(0);
                if delay_ticks == 0 {
                    host.inject_event(what, message, h, v, modifiers);
                } else {
                    host.schedule_event(delay_ticks, what, message, h, v, modifiers);
                }
                vec![0u8]
            }
            OP_POST_EVENT_LIVE => vec![0u8],
            OP_XWINDOW_LIST => {
                let windows = host.window_list();
                let mut out = vec![0u8];
                out.extend_from_slice(&(windows.len().min(u16::MAX as usize) as u16).to_be_bytes());
                for (port, title, visible) in windows.into_iter().take(u16::MAX as usize) {
                    out.extend_from_slice(&port.to_be_bytes());
                    out.push(u8::from(visible));
                    put_blob(&mut out, title.as_bytes());
                }
                out
            }
            OP_XWINDOW_SHOW => {
                let show = read_u8(&mut cur).unwrap_or(0) != 0;
                let title = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                match title {
                    Ok(title) => match host.set_window_visible(&title, show) {
                        Ok(_) => vec![0u8],
                        Err(e) => error_frame(&e.to_string()),
                    },
                    Err(_) => error_frame("bad window show request"),
                }
            }
            OP_XWINDOW_CLOSE => {
                let title = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                match title {
                    Ok(title) => match host.close_window(&title) {
                        Ok(_) => vec![0u8],
                        Err(e) => error_frame(&e.to_string()),
                    },
                    Err(_) => error_frame("bad window close request"),
                }
            }
            OP_XWINDOW_SEND => {
                let title = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                let message = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                match (title, message) {
                    (Ok(title), Ok(message)) => match host.send_window_message(&title, &message) {
                        Ok(value) => {
                            let mut out = vec![0u8];
                            put_blob(&mut out, value.as_bytes());
                            out
                        }
                        Err(e) => error_frame(&e.to_string()),
                    },
                    _ => error_frame("bad window send request"),
                }
            }
            OP_XWINDOW_PROP => {
                let set = read_u8(&mut cur).unwrap_or(0) != 0;
                let title = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                let property = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                let value = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b))
                    .unwrap_or_default();
                match (title, property) {
                    (Ok(title), Ok(property)) => {
                        if set {
                            match host.set_window_property(&title, &property, &value) {
                                Ok(found) => {
                                    let mut out = vec![0u8];
                                    put_blob(&mut out, if found { b"true" } else { b"false" });
                                    out
                                }
                                Err(e) => error_frame(&e.to_string()),
                            }
                        } else {
                            match host.get_window_property(&title, &property) {
                                Ok(Some(value)) => {
                                    let mut out = vec![0u8];
                                    put_blob(&mut out, value.as_bytes());
                                    out
                                }
                                Ok(None) => {
                                    let mut out = vec![0u8];
                                    put_blob(&mut out, b"");
                                    out
                                }
                                Err(e) => error_frame(&e.to_string()),
                            }
                        }
                    }
                    _ => error_frame("bad window property request"),
                }
            }
            OP_XWINDOW_SNAPSHOT => {
                let title = read_blob(&mut cur)
                    .map(|b| ad_resource::macroman::decode(&b));
                match title {
                    Ok(title) => match host.window_snapshot(&title) {
                        Ok(Some((width, height, rgb))) => {
                            let mut out = vec![0u8, 1];
                            out.extend_from_slice(&width.to_be_bytes());
                            out.extend_from_slice(&height.to_be_bytes());
                            put_blob(&mut out, &rgb);
                            out
                        }
                        Ok(None) => vec![0u8, 0],
                        Err(e) => error_frame(&e.to_string()),
                    },
                    Err(_) => error_frame("bad window snapshot request"),
                }
            }
            OP_SHUTDOWN => {
                let _ = write_frame(&mut output, &[0u8]);
                return ExitCode::SUCCESS;
            }
            _ => error_frame(&format!("unknown request opcode {opcode}")),
        };
        if let Err(e) = write_frame(&mut output, &response) {
            eprintln!("xcmd helper: write: {e}");
            return ExitCode::FAILURE;
        }
    }
}

fn print_diag(host: &mut XcmdHost) {
    let trace = host.instruction_trace();
    let tail: Vec<String> = trace
        .iter()
        .rev()
        .take(64)
        .rev()
        .map(|pc| format!("{pc:#x}"))
        .collect();
    eprintln!("[trace] {}", tail.join(" "));
    let regs = host.cpu_regs();
    eprintln!(
        "[regs] pc={:#x} sr={:#x} d={:08x?} a={:08x?}",
        regs.pc, regs.sr, regs.d, regs.a
    );
    for (name, base, len) in [
        ("pc", regs.pc.saturating_sub(32), 96u32),
        ("a5", regs.a[5].saturating_sub(192), 384),
        ("sp", regs.a[7].saturating_sub(32), 128),
        ("a0", regs.a[0].saturating_sub(32), 96),
    ] {
        let bytes = host.read_memory(base, len as usize);
        let mut line = String::new();
        for (i, b) in bytes.iter().enumerate() {
            if i % 16 == 0 {
                line.push_str(&format!("\n[{name}] {:#08x}: ", base.wrapping_add(i as u32)));
            }
            line.push_str(&format!("{b:02x} "));
        }
        eprintln!("{line}");
    }
}

fn main() -> ExitCode {
    let mut fork = None;
    let mut resource = None;
    let mut id = None;
    let mut function = false;
    let mut args: Vec<String> = Vec::new();
    let mut it_value = String::new();
    let mut out = None;
    let mut summary = false;
    let mut diag = false;
    let mut history = false;
    let mut refresh = false;
    let mut flush = false;
    let mut budget = None;
    let mut fonts = None;
    let mut volume_root = None;
    let mut volume_name = "Pyramids".to_owned();
    let mut working_dir = None;
    let mut events: Vec<(i16, u32, i16, i16, u16, u32)> = Vec::new();

    let argv: Vec<String> = std::env::args().skip(1).collect();
    sandbox::close_extra_fds();
    if argv.first().map(String::as_str) == Some("--sandbox-check") {
        return sandbox_check(&argv[1..]);
    }
    if argv.iter().any(|a| a == "--serve") {
        return serve(&argv);
    }
    let mut i = 0;
    while i < argv.len() {
        match argv[i].as_str() {
            "--fork" => {
                i += 1;
                fork = argv.get(i).cloned();
                if fork.is_none() {
                    usage();
                }
            }
            "--resource" => {
                i += 1;
                resource = argv.get(i).cloned();
                if resource.is_none() {
                    usage();
                }
            }
            "--id" => {
                i += 1;
                let Some(v) = argv.get(i) else { usage() };
                id = v.parse::<i16>().ok();
                if id.is_none() {
                    usage();
                }
            }
            "--function" => function = true,
            "--arg" => {
                i += 1;
                let Some(v) = argv.get(i) else { usage() };
                args.push(v.clone());
            }
            "--it" => {
                i += 1;
                let Some(v) = argv.get(i) else { usage() };
                it_value = v.clone();
            }
            "--event" => {
                i += 1;
                let Some(v) = argv.get(i) else { usage() };
                let Some(event) = parse_event_arg(v) else { usage() };
                events.push(event);
            }
            "--out" => {
                i += 1;
                out = argv.get(i).cloned();
                if out.is_none() {
                    usage();
                }
            }
            "--summary" => summary = true,
            "--diag" => diag = true,
            "--history" => history = true,
            "--refresh" => refresh = true,
            "--flush" => flush = true,
            "--volume-root" => {
                i += 1;
                volume_root = argv.get(i).cloned();
                if volume_root.is_none() {
                    usage();
                }
            }
            "--volume-name" => {
                i += 1;
                let Some(v) = argv.get(i) else { usage() };
                volume_name = v.clone();
            }
            "--working-dir" => {
                i += 1;
                working_dir = argv.get(i).cloned();
                if working_dir.is_none() {
                    usage();
                }
            }
            "--fonts" => {
                i += 1;
                fonts = argv.get(i).cloned();
                if fonts.is_none() {
                    usage();
                }
            }
            "--budget" => {
                i += 1;
                let Some(v) = argv.get(i) else { usage() };
                budget = v.parse::<u32>().ok();
                if budget.is_none() {
                    usage();
                }
            }
            _ => usage(),
        }
        i += 1;
    }

    let Some(fork) = fork else { usage() };
    if resource.is_some() == id.is_some() {
        usage();
    }

    let bytes = match fs::read(&fork) {
        Ok(bytes) => bytes,
        Err(error) => {
            eprintln!("{fork}: {error}");
            return ExitCode::FAILURE;
        }
    };
    let mut host = XcmdHost::new();
    load_configured_fonts(&mut host, fonts.as_deref());
    if let Some(budget) = budget {
        host.set_cycle_budget(budget);
    }
    host.set_diag(diag);
    host.set_it(it_value.into_bytes());
    if diag && host.font_count() > 0 {
        eprintln!("[fonts] {} strikes loaded", host.font_count());
    }
    let mounted_hfs = volume_root
        .as_deref()
        .and_then(|root| ad_xcmd::MountedHfs::detect(Path::new(root)));
    let mut sandbox_read: Vec<PathBuf> = volume_root.iter().map(PathBuf::from).collect();
    if let Some(mounted) = &mounted_hfs {
        sandbox_read.push(mounted.image_path().to_path_buf());
    }
    if let Some(root) = volume_root {
        host.set_volume(root, volume_name);
    }
    if let Some(mounted) = mounted_hfs {
        host.set_mounted_hfs(mounted);
    }
    if working_dir.is_none() {
        // One-shot callers name a resource fork (often `.rsrc/Home`), not a
        // stack path; treat its parent stack folder as the Mac current
        // directory so sibling files such as MacroMind Player resolve.
        let p = Path::new(&fork);
        if let Some(parent) = p.parent() {
            let dir = if parent.file_name().and_then(|n| n.to_str()) == Some(".rsrc") {
                parent.parent().unwrap_or(parent)
            } else {
                parent
            };
            if !dir.as_os_str().is_empty() {
                working_dir = Some(dir.to_string_lossy().into_owned());
            }
        }
    }
    if let Some(dir) = working_dir {
        host.set_working_dir(dir);
    }
    if let Err(error) = host.load_fork(&bytes) {
        eprintln!("{fork}: {error}");
        return ExitCode::FAILURE;
    }
    let sandbox_write: Vec<PathBuf> = out
        .as_deref()
        .map(std::path::Path::new)
        .and_then(std::path::Path::parent)
        .map(|parent| {
            if parent.as_os_str().is_empty() {
                PathBuf::from(".")
            } else {
                parent.to_path_buf()
            }
        })
        .into_iter()
        .collect();
    match sandbox::harden(&sandbox_read, &sandbox_write) {
        Ok(report) => {
            if diag {
                eprintln!("[sandbox] {report}");
            }
        }
        Err(error) => {
            eprintln!("xcmd helper: sandbox setup failed: {error}");
            return ExitCode::FAILURE;
        }
    }
    for (what, message, h, v, modifiers, delay) in events {
        if delay == 0 {
            host.inject_event(what, message, h, v, modifiers);
        } else {
            host.schedule_event(delay, what, message, h, v, modifiers);
        }
    }

    let result = if let Some(name) = resource.as_deref() {
        host.call_by_name(name, function, &args)
    } else {
        host.call_by_id(id.unwrap_or_default(), function, &args)
    };
    let result = match result {
        Ok(result) => result,
        Err(error) => {
            eprintln!("{error}");
            if diag {
                print_diag(&mut host);
            }
            if summary {
                eprintln!("traps: {}", host.tb.log.summary());
            }
            return match error {
                HostError::Cpu(_) | HostError::Hung { .. } => ExitCode::from(3),
                _ => ExitCode::FAILURE,
            };
        }
    };

    println!("result: {}", result.value.as_deref().unwrap_or(""));
    println!("pass: {}", result.pass);
    println!("cycles: {}", result.cycles);
    if summary {
        eprintln!("traps: {}", host.tb.log.summary());
    }
    if history {
        for call in &host.tb.log.history {
            eprintln!(
                "trap {:04x} {} at {:#x}",
                call.word,
                call.name.unwrap_or("?"),
                call.pc
            );
        }
    }

    if refresh {
        host.simulate_screen_copy();
    }
    if flush {
        host.flush_screen();
    }

    if let Some(out) = out {
        let (width, height) = host.screen_dimensions();
        let rgb = host.screen_rgb();
        let mut file = match fs::File::create(&out) {
            Ok(file) => file,
            Err(error) => {
                eprintln!("{out}: {error}");
                return ExitCode::FAILURE;
            }
        };
        if let Err(error) = write!(file, "P6\n{width} {height}\n255\n").and_then(|()| file.write_all(&rgb)) {
            eprintln!("{out}: {error}");
            return ExitCode::FAILURE;
        }
    }
    ExitCode::SUCCESS
}


fn sandbox_check(args: &[String]) -> ExitCode {
    let Some(allowed) = args.first() else { usage() };
    let denied = args.get(1);
    let allowed_path = PathBuf::from(allowed);
    let report = match sandbox::harden(std::slice::from_ref(&allowed_path), &[]) {
        Ok(report) => report,
        Err(error) => {
            eprintln!("sandbox setup failed: {error}");
            return ExitCode::FAILURE;
        }
    };
    let allowed_read = fs::read(&allowed_path).is_ok();
    let read_only = std::fs::OpenOptions::new()
        .write(true)
        .open(&allowed_path)
        .is_err();
    let denied_read = denied
        .map(|path| fs::read(path).is_err())
        .unwrap_or(true);
    let network_blocked = std::net::TcpListener::bind("127.0.0.1:0").is_err();
    println!(
        "sandbox: {report} allowed_read={} read_only={} denied_read={} network_blocked={}",
        u8::from(allowed_read),
        u8::from(read_only),
        u8::from(denied_read),
        u8::from(network_blocked)
    );
    if allowed_read && read_only && denied_read && network_blocked && report.landlock {
        ExitCode::SUCCESS
    } else {
        ExitCode::FAILURE
    }
}

fn parse_cli_int(text: &str) -> Option<i64> {
    let text = text.trim();
    if let Some(hex) = text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")) {
        i64::from_str_radix(hex, 16).ok()
    } else {
        text.parse::<i64>().ok()
    }
}

/// `--event WHAT,MESSAGE,H,V[,MODIFIERS[,DELAY_TICKS]]`: numeric fields,
/// optional 0x hex.
fn parse_event_arg(text: &str) -> Option<(i16, u32, i16, i16, u16, u32)> {
    let parts: Vec<&str> = text.split(',').map(str::trim).collect();
    if !(4..=6).contains(&parts.len()) {
        return None;
    }
    let what = i16::try_from(parse_cli_int(parts[0])?).ok()?;
    let message = u32::try_from(parse_cli_int(parts[1])?).ok()?;
    let h = i16::try_from(parse_cli_int(parts[2])?).ok()?;
    let v = i16::try_from(parse_cli_int(parts[3])?).ok()?;
    let modifiers = if parts.len() >= 5 {
        u16::try_from(parse_cli_int(parts[4])?).ok()?
    } else {
        0
    };
    let delay = if parts.len() == 6 {
        u32::try_from(parse_cli_int(parts[5])?).ok()?
    } else {
        0
    };
    Some((what, message, h, v, modifiers, delay))
}
