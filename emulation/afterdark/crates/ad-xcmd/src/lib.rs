//! Run classic 68k HyperCard XCMD/XFCN resources on the After Dark Toolbox.
//!
//! This is the first slice of the general external-command host described in
//! `zaccard/docs/xcmd-host.md`.  It deliberately knows about HyperCard's
//! `XCmdBlock`, not about any particular command: the resource's own 68k code
//! runs, and the Toolbox traps decide what it can do.
//!
//! The initial target is `DrawPictRes`, which needs Resource Manager and
//! QuickDraw but no Window Manager or QuickTime.  Unimplemented traps still
//! fail loudly, as they do in the After Dark runtime.

use ad_m68k::{Bus, Cpu, Registers, RunError, TrapError, VECTOR_LINE_A, TRAP_GATE};
mod mounted_hfs;
mod quicktime;
mod video;
pub use mounted_hfs::MountedHfs;

use ad_memory::{HOST_ARENA, HOST_ARENA_SIZE, STACK_TOP};
use ad_resource::ResourceFork;
use ad_toolbox::resources::{ResourceStore, StoredResource};
use ad_toolbox::{Toolbox, port, quickdraw};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

/// The address HyperCard's return jumps to.  The CPU hook stops before fetching
/// an instruction there.  It sits in the host arena's reserved prefix.
pub const HOST_RETURN: u32 = HOST_ARENA;

/// `XCmdBlock` is 128 bytes on a 68k Mac:
///
/// ```text
///   0  short  paramCount
///   2  Handle params[16]      (64 bytes)
///  66  Handle returnValue
///  70  Boolean passFlag
///  71  pad
///  72  ProcPtr entryPoint
///  76  short request
///  78  short result
///  80  long inArgs[8]
/// 112  long outArgs[4]
/// ```
const XCMD_BLOCK_SIZE: u32 = 128;
const OFF_PARAM_COUNT: u32 = 0;
const OFF_PARAMS: u32 = 2;
const OFF_RETURN_VALUE: u32 = 66;
const OFF_PASS_FLAG: u32 = 70;
const OFF_ENTRY_POINT: u32 = 72;
const OFF_REQUEST: u32 = 76;
const OFF_RESULT: u32 = 78;
const OFF_IN_ARGS: u32 = 80;
const OFF_OUT_ARGS: u32 = 112;


const MAX_PARAMS: usize = 16;
const CYCLE_CHUNK: u32 = 100_000;
const DEFAULT_CYCLE_BUDGET: u32 = 50_000_000;

#[derive(Debug)]
pub struct XcmdResource {
    pub res_type: [u8; 4],
    pub id: i16,
    pub name: Option<String>,
    pub code: Vec<u8>,
}

#[derive(Debug, Clone)]
pub struct XcmdResult {
    pub value: Option<String>,
    pub pass: bool,
    pub cycles: u32,
}

#[derive(Debug)]
pub enum HostError {
    Fork(String),
    NoSuchResource { name: String, function: bool },
    CodeTooLarge(usize),
    TooManyParameters(usize),
    OutOfMemory(&'static str),
    Cpu(RunError),
    Hung { cycles: u64 },
}

impl std::fmt::Display for HostError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Fork(e) => write!(f, "resource fork: {e}"),
            Self::NoSuchResource { name, function } => {
                write!(f, "no {} named {:?}", if *function { "XFCN" } else { "XCMD" }, name)
            }
            Self::CodeTooLarge(n) => write!(f, "XCMD code is too large: {n} bytes"),
            Self::TooManyParameters(n) => write!(f, "too many parameters: {n}"),
            Self::OutOfMemory(what) => write!(f, "out of emulated memory: {what}"),
            Self::Cpu(e) => write!(f, "{e}"),
            Self::Hung { cycles } => write!(f, "XCMD did not return after {cycles} cycles"),
        }
    }
}

impl std::error::Error for HostError {}

pub struct XcmdHost {
    pub tb: Toolbox,
    cpu: Cpu,
    resources: Vec<XcmdResource>,
    cycle_budget: u32,
    callback: u32,
    callback_word: u16,
    last_screen_dirty: bool,
    state: XcmdState,
    host_a5: u32,
}

#[derive(Debug)]
struct OpenFile {
    data: Vec<u8>,
    pos: usize,
    path: Option<PathBuf>,
}

#[derive(Debug)]
struct XcmdState {
    volume_root: Option<PathBuf>,
    volume_name: String,
    /// Backing image of a Linux-mounted HFS volume, used when resource forks
    /// are not present as sidecars beside the mounted data forks.
    mounted_hfs: Option<MountedHfs>,
    /// Mac "current directory" for bare/relative file and resource names.
    working_dir: Option<PathBuf>,
    files: BTreeMap<i16, OpenFile>,
    next_ref: i16,
    diag: bool,
    gworlds: BTreeMap<u32, GWorldInfo>,
    globals: BTreeMap<Vec<u8>, Vec<u8>>,
    /// HyperCard's `it` variable in the calling handler, for EvalExpr.
    it_value: Vec<u8>,
    /// Bounds of the calling stack's card, reported through EvalExpr.
    card_width: u16,
    card_height: u16,
    windows: BTreeMap<u32, WindowInfo>,
    quicktime: quicktime::QuickTimeState,
    dir_ids: BTreeMap<PathBuf, u32>,
    dir_paths: BTreeMap<u32, PathBuf>,
    next_dir_id: u32,
    current_code: Vec<u8>,
    /// HyperTalk messages requested by XCMDs through callback requests 1/5
    /// (for example TextWindow's `WinCommand G024`).  Raw MacRoman message
    /// bytes, drained by the client after a window event.
    pending_messages: Vec<Vec<u8>>,
    /// Saved caller contexts for Control Manager actionProc callbacks.  The
    /// callback must run synchronously inside TrackControl, while the owning
    /// external's handler is still live (TextWindow's line-pointer table is
    /// only absolute during its event handler).
    control_resume: Vec<ControlResume>,
    /// Address of the 2-byte A-line trap used to return from an actionProc.
    trap_stub: u32,
    /// Window event paused inside a TrackControl thumb drag.  The owning
    /// XCMD's stack frame stays live so mouseUp can finish the handler.
    suspended_event: Option<SuspendedEvent>,
    /// Set by XcmdBus::trap when TrackControl starts a thumb drag; the event
    /// loop notices it after stopping at HOST_RETURN.
    pending_suspend: Option<PendingSuspend>,
    /// True only while a window event handler is running (so TrackControl
    /// may suspend it; standalone invocations must return normally).
    window_event_active: bool,
}

#[derive(Debug)]
struct SuspendedEvent {
    port: u32,
    record: u32,
    block: u32,
    msg_ptr: u32,
    value_handle: u32,
    code: Vec<u8>,
    d: [u32; 8],
    a: [u32; 7],
    sp: u32,
    sr: u32,
    pc: u32,
    thumb: ad_toolbox::ThumbTrack,
}

#[derive(Debug, Clone, Copy)]
struct PendingSuspend {
    continuation_pc: u32,
    thumb: ad_toolbox::ThumbTrack,
}

/// Pseudo EventRecord types ZacCard sends for events classic Macs did not
/// have / that are delivered outside the normal mouseDown path.  The helper
/// intercepts them for XCMD windows with controls.
pub const WINDOW_DRAG_MOVE_EVENT: i16 = 1002;
pub const WINDOW_WHEEL_EVENT: i16 = 1003;

#[derive(Debug, Clone)]
struct ControlResume {
    d: [u32; 8],
    a: [u32; 7],
    sp: u32,
    pc: u32,
    ccr: Option<u8>,
}

/// Custom A-line trap used as the return address for a synchronous
/// TrackControl actionProc.  XcmdBus intercepts it before Trap dispatch.
const ACTION_RETURN_TRAP: u16 = 0xA9FE;

/// One Event Manager record delivered to an external window's owning XCMD
/// (`paramCount = -1` HyperCard XWindow protocol).
#[derive(Debug, Clone, Copy, Default)]
pub struct WindowEvent {
    pub what: i16,
    pub message: u32,
    pub when: u32,
    pub h: i16,
    pub v: i16,
    pub modifiers: u16,
}

#[derive(Debug, Clone)]
struct WindowInfo {
    global: quickdraw::Rect,
    title: String,
    owner_code: Vec<u8>,
}

#[derive(Debug)]
struct GWorldInfo {
    port: u32,
    pixmap: u32,
    device: u32,
    pixels: u32,
    color_table: u32,
    owns_color_table: bool,
}

/// Paint classic Mac title-bar chrome for an XCMD window.  The window's
/// content is still drawn from its own port; chrome lives above it in the
/// composited screen image, matching the Window Manager region that
/// `FindWindow`/`TrackGoAway` hit-test.
fn draw_xwindow_chrome(
    pixels: &mut [u8],
    width: usize,
    height: usize,
    bounds: quickdraw::Rect,
    title: &str,
) {
    let bar = ad_toolbox::xwindow_titlebar_rect(bounds);
    if bar.width() <= 0 || bar.height() <= 0 {
        return;
    }
    let mut put = |x: i32, y: i32, v: u8| {
        if x >= 0 && y >= 0 && (x as usize) < width && (y as usize) < height {
            pixels[y as usize * width + x as usize] = v;
        }
    };
    let left = i32::from(bar.left);
    let right = i32::from(bar.right);
    let top = i32::from(bar.top);
    let bottom = i32::from(bar.bottom);
    for y in top..bottom {
        for x in left..right {
            put(x, y, 0); // white title bar
        }
    }
    // Classic pinstripes.
    let mut y = top + 3;
    while y < bottom - 3 {
        for x in (left + 2)..(right - 2) {
            put(x, y, 255);
        }
        y += 2;
    }
    for x in left..right {
        put(x, top, 255);
        put(x, bottom - 1, 255);
    }
    for y in top..bottom {
        put(left, y, 255);
        put(right - 1, y, 255);
    }
    let close = ad_toolbox::xwindow_close_box_rect(bounds);
    for y in i32::from(close.top)..i32::from(close.bottom) {
        for x in i32::from(close.left)..i32::from(close.right) {
            put(x, y, 0);
        }
    }
    for x in i32::from(close.left)..i32::from(close.right) {
        put(x, i32::from(close.top), 255);
        put(x, i32::from(close.bottom) - 1, 255);
    }
    for y in i32::from(close.top)..i32::from(close.bottom) {
        put(i32::from(close.left), y, 255);
        put(i32::from(close.right) - 1, y, 255);
    }
    // Centered title, using the Toolbox fallback face.
    let chars: Vec<u8> = title
        .as_bytes()
        .iter()
        .copied()
        .filter(|b| (0x20..=0x7e).contains(b))
        .take(40)
        .collect();
    if !chars.is_empty() {
        let text_w = i32::try_from(chars.len() * 6).unwrap_or(0);
        let start_x = (left + right - text_w) / 2;
        let start_y = top + 3;
        for y in start_y..(start_y + 13).min(bottom - 2) {
            for x in (start_x - 2)..(start_x + text_w + 2) {
                put(x, y, 0);
            }
        }
        let rows = ad_toolbox::builtin_glyph_rows();
        for (i, &ch) in chars.iter().enumerate() {
            let idx = usize::from(ch - 0x20);
            for row in 0..13usize {
                let bits = rows[idx * 13 + row];
                for col in 0..6usize {
                    if bits & (1 << (5 - col)) != 0 {
                        put(start_x + i as i32 * 6 + col as i32, start_y + row as i32, 255);
                    }
                }
            }
        }
    }
}

impl XcmdHost {
    /// Build a 68k Macintosh with the A-line trap gate installed.
    pub fn new() -> Self {
        let mut tb = Toolbox::new();
        // A Color QuickDraw machine clears the top two bits of ROM85.  The
        // After Dark default (0x7FFF) says "no Color QuickDraw" to XCMDs that
        // look for it, which makes ColorizeHC refuse to run before it even
        // opens its PICT.
        tb.mem.write_u16(ad_memory::globals::ROM85, 0x3FFE);
        // The A-line gate is the same one the After Dark host installs: every
        // `$Axxx` trap vectors here, the hook services it and resumes after
        // the trap word.
        tb.mem.write_u32(VECTOR_LINE_A, TRAP_GATE);
        tb.mem.write_u16(TRAP_GATE, 0x4E73); // RTE

        // The CPU core is a process-wide singleton.  One helper process runs
        // one XCMD host.
        tb.enable_trap_patching();
        let callback = tb.callout_slot("HyperCard callback");
        let callback_word = tb.mem.read_u16(callback);
        // HyperCard's A5 world is current while an XCMD executes.  Some code
        // resources copy the 32 application-parameter bytes from the caller's
        // A5 world into a private one, and QuickDraw reads the QD globals
        // pointer stored at *(A5), so provide a real initialized world rather
        // than leaving A5 at zero.
        let a5_world = tb.mem.reserve_host(0x400, "XCMD A5 world");
        let host_a5 = a5_world.wrapping_add(0x200);
        tb.init_graf(host_a5, host_a5.wrapping_sub(4));
        tb.mem
            .write_u32(host_a5.wrapping_sub(4), tb.screen.port);
        let cpu = Cpu::new(tb.profile.cpu.core_type());
        let mut host = Self {
            tb,
            cpu,
            resources: Vec::new(),
            cycle_budget: DEFAULT_CYCLE_BUDGET,
            callback,
            callback_word,
            last_screen_dirty: false,
            host_a5,
            state: XcmdState {
                volume_root: None,
                volume_name: "Pyramids".to_owned(),
                mounted_hfs: None,
                working_dir: None,
                files: BTreeMap::new(),
                next_ref: 100,
                diag: false,
                gworlds: BTreeMap::new(),
                globals: BTreeMap::new(),
                it_value: Vec::new(),
                card_width: 512,
                card_height: 384,
                windows: BTreeMap::new(),
                quicktime: quicktime::QuickTimeState {
                    next_file_ref: 200,
                    ..Default::default()
                },
                dir_ids: BTreeMap::new(),
                dir_paths: BTreeMap::new(),
                next_dir_id: 3,
                current_code: Vec::new(),
                pending_messages: Vec::new(),
                control_resume: Vec::new(),
                trap_stub: 0,
                suspended_event: None,
                pending_suspend: None,
                window_event_active: false,
            },
        };
        host.reset_cpu_bounds();
        host
    }

    fn reset_cpu_bounds(&mut self) {
        self.cpu.set_stop_address(Some(HOST_RETURN));
        self.cpu.set_wild_jump_floor(ad_memory::CODE_REGION);
        self.cpu
            .set_wild_jump_ceiling(HOST_ARENA.saturating_add(HOST_ARENA_SIZE));
    }

    /// Load `FONT`/`NFNT` strikes from a supplied resource fork.
    pub fn load_font_fork(&mut self, bytes: &[u8]) -> usize {
        self.tb.qd.fonts.load_fork(bytes)
    }

    #[must_use]
    pub fn font_count(&self) -> usize {
        self.tb.qd.fonts.len()
    }

    pub fn set_cycle_budget(&mut self, budget: u32) {
        self.cycle_budget = budget.max(1);
    }

    /// Map HFS paths in the XCMD's `Volume:Folder:File` form to a host tree.
    pub fn set_volume(&mut self, root: impl Into<PathBuf>, name: impl Into<String>) {
        self.state.volume_root = Some(root.into());
        self.state.volume_name = name.into();
    }

    /// Supply the backing image of a Linux-mounted HFS volume so resource
    /// forks can be read from it directly.
    pub fn set_mounted_hfs(&mut self, mounted: MountedHfs) {
        self.state.mounted_hfs = Some(mounted);
    }

    /// Set the Mac current directory used for relative file/resource lookups.
    pub fn set_working_dir(&mut self, dir: impl Into<PathBuf>) {
        self.state.working_dir = Some(dir.into());
    }

    /// Inject a host Event Manager event into the persistent emulated Mac.
    /// Mouse and key events update the mouse/button/KeyMap state and are
    /// queued for `GetNextEvent`, `EventAvail`, `GetOSEvent` and friends.
    pub fn inject_event(
        &mut self,
        what: i16,
        message: u32,
        h: i16,
        v: i16,
        modifiers: u16,
    ) {
        self.tb.inject_event(what, message, h, v, modifiers);
    }

    /// Install the helper's shared live-input queue (used by `--serve`).
    pub fn set_live_event_queue(
        &mut self,
        queue: std::sync::Arc<
            std::sync::Mutex<std::collections::VecDeque<ad_toolbox::events::RawHostEvent>>,
        >,
    ) {
        self.tb.set_live_event_queue(queue);
    }

    /// Schedule a host event to arrive after `delay_ticks` emulated ticks.
    pub fn schedule_event(
        &mut self,
        delay_ticks: u32,
        what: i16,
        message: u32,
        h: i16,
        v: i16,
        modifiers: u16,
    ) {
        self.tb
            .schedule_event(delay_ticks, what, message, h, v, modifiers);
    }

    pub fn set_diag(&mut self, enabled: bool) {
        self.state.diag = enabled;
        let mut diag = self.tb.diag;
        diag.qd_log = enabled;
        self.tb.set_diagnostics(diag);
        self.cpu.set_trace(if enabled { 256 } else { 0 });
    }

    /// Set HyperCard's `it` variable for EvalExpr callbacks such as BarButton's
    /// `item 1 of It`.
    pub fn set_it(&mut self, value: Vec<u8>) {
        self.state.it_value = value;
    }

    /// Set the calling stack's card size for EvalExpr callbacks such as
    /// ColorizeHC's `the rect of this card`.
    pub fn set_card_size(&mut self, width: u16, height: u16) {
        if width > 0 && height > 0 {
            self.state.card_width = width;
            self.state.card_height = height;
        }
    }

    pub fn instruction_trace(&self) -> Vec<u32> {
        self.cpu.trace()
    }

    #[must_use]
    pub fn trap_summary(&self) -> String {
        self.tb.log.summary()
    }

    pub fn cpu_regs(&self) -> ad_m68k::RegisterFile {
        self.cpu.save_regs()
    }

    pub fn read_memory(&mut self, addr: u32, len: usize) -> Vec<u8> {
        self.tb.mem.read_bytes(addr, len)
    }

    pub fn resources(&self) -> &[XcmdResource] {
        &self.resources
    }

    /// Load a resource fork's resources into the Mac Resource Manager and
    /// remember its XCMD/XFCN code.  Replaces the previous fork.
    pub fn load_fork(&mut self, bytes: &[u8]) -> Result<(), HostError> {
        let fork = ResourceFork::parse(bytes).map_err(|e| HostError::Fork(format!("{e:?}")))?;
        let mut stored: Vec<StoredResource> = fork
            .all()
            .iter()
            .map(|r| StoredResource {
                res_type: r.res_type,
                id: r.id,
                name: r.name.clone(),
                name_bytes: r.name_bytes.map(<[u8]>::to_vec),
                attrs: r.attrs,
                data: r.data.to_vec(),
            })
            .collect();
        // System resources modules assume are present (KCHR and friends).
        stored.extend(ad_toolbox::resources::system_resources());
        self.tb.set_primary_resources(ResourceStore::new(stored));

        self.resources.clear();
        for r in fork.all() {
            if r.res_type == *b"XCMD" || r.res_type == *b"XFCN" {
                self.resources.push(XcmdResource {
                    res_type: r.res_type,
                    id: r.id,
                    name: r.name.clone(),
                    code: r.data.to_vec(),
                });
            }
        }
        Ok(())
    }

    pub fn find(&self, name: &str, function: bool) -> Option<&XcmdResource> {
        let wanted = if function { *b"XFCN" } else { *b"XCMD" };
        self.resources.iter().find(|r| {
            r.res_type == wanted
                && r.name
                    .as_deref()
                    .is_some_and(|n| n.eq_ignore_ascii_case(name))
        })
    }

    pub fn find_id(&self, id: i16, function: bool) -> Option<&XcmdResource> {
        let wanted = if function { *b"XFCN" } else { *b"XCMD" };
        self.resources
            .iter()
            .find(|r| r.res_type == wanted && r.id == id)
    }

    pub fn call_by_name(
        &mut self,
        name: &str,
        function: bool,
        args: &[String],
    ) -> Result<XcmdResult, HostError> {
        let code = self
            .find(name, function)
            .ok_or_else(|| HostError::NoSuchResource {
                name: name.to_owned(),
                function,
            })?
            .code
            .clone();
        self.call_code(&code, args)
    }

    /// Like [`Self::call_by_name`], but parameters stay raw MacRoman bytes.
    pub fn call_by_name_raw(
        &mut self,
        name: &str,
        function: bool,
        args: &[Vec<u8>],
    ) -> Result<XcmdResult, HostError> {
        let code = self
            .find(name, function)
            .ok_or_else(|| HostError::NoSuchResource {
                name: name.to_owned(),
                function,
            })?
            .code
            .clone();
        self.call_code_bytes(&code, args)
    }

    pub fn call_by_id(
        &mut self,
        id: i16,
        function: bool,
        args: &[String],
    ) -> Result<XcmdResult, HostError> {
        let code = self
            .find_id(id, function)
            .ok_or_else(|| HostError::NoSuchResource {
                name: format!("id {id}"),
                function,
            })?
            .code
            .clone();
        self.call_code(&code, args)
    }

    /// Execute one XCMD/XFCN code resource with C-string parameters.
    pub fn call_code(&mut self, code: &[u8], args: &[String]) -> Result<XcmdResult, HostError> {
        let raw: Vec<Vec<u8>> = args.iter().map(|arg| arg.as_bytes().to_vec()).collect();
        self.call_code_bytes(code, &raw)
    }

    /// Execute one XCMD/XFCN code resource with raw MacRoman parameter bytes.
    pub fn call_code_bytes(
        &mut self,
        code: &[u8],
        args: &[Vec<u8>],
    ) -> Result<XcmdResult, HostError> {
        if code.len() > (ad_memory::HEAP_BASE - ad_memory::CODE_REGION) as usize {
            return Err(HostError::CodeTooLarge(code.len()));
        }
        if args.len() > MAX_PARAMS {
            return Err(HostError::TooManyParameters(args.len()));
        }

        // A fresh Mac call: screen port current, stack resources current,
        // code at the code-region base.  HyperCard runs each external with
        // the stack's resource file active even if a previous external left
        // another file current; Pyramids' show1Map opens I029, then
        // DrawPictRes empty,"PrevDepressed" expects Home's PICT resources to
        // be found by name.
        let _ = self.tb.use_resource_file(1);
        let screen_port = self.tb.screen.port;
        self.tb.set_port(screen_port);
        self.tb.mem.write_bytes(ad_memory::CODE_REGION, code);

        let block = self
            .tb
            .mem
            .reserve_host(XCMD_BLOCK_SIZE, "XCmdBlock");
        for i in 0..XCMD_BLOCK_SIZE {
            self.tb.mem.write_u8(block.wrapping_add(i), 0);
        }
        self.tb
            .mem
            .write_u16(block.wrapping_add(OFF_PARAM_COUNT), args.len() as u16);

        for (i, bytes) in args.iter().enumerate() {
            let handle = self.tb.mem.new_handle((bytes.len() + 1) as u32, true);
            if handle == 0 {
                return Err(HostError::OutOfMemory("parameter handle"));
            }
            let data = self
                .tb
                .mem
                .deref_handle(handle)
                .ok_or(HostError::OutOfMemory("parameter handle"))?;
            self.tb.mem.write_bytes(data, bytes);
            self.tb.mem.write_u8(data.wrapping_add(bytes.len() as u32), 0);
            self.tb
                .mem
                .write_u32(block.wrapping_add(OFF_PARAMS).wrapping_add(i as u32 * 4), handle);
        }

        // HyperCard callbacks go through this callable slot.  The first
        // commands do not use callbacks; if one does, the After Dark host's
        // provenance machinery reports the slot instead of jumping nowhere.
        self.tb
            .mem
            .write_u32(block.wrapping_add(OFF_ENTRY_POINT), self.callback);
        self.tb
            .mem
            .write_u16(block.wrapping_add(OFF_REQUEST), 0);
        self.tb
            .mem
            .write_u16(block.wrapping_add(OFF_RESULT), 0);
        // The rest of inArgs/outArgs is already zeroed.

        // Pascal call: one argument, the XCmdBlock pointer, then the return
        // address.  At entry SP points at the return address; after LINK A6,
        // 8(A6) is the parameter block.
        let mut sp = STACK_TOP;
        sp = sp.wrapping_sub(4);
        self.tb.mem.write_u32(sp, block);
        sp = sp.wrapping_sub(4);
        self.tb.mem.write_u32(sp, HOST_RETURN);

        self.cpu.set_sp(sp);
        self.cpu.set_pc(ad_memory::CODE_REGION);
        self.cpu.set_sr(0x2000);
        self.cpu.set_addr(0, block);
        self.cpu.set_addr(5, self.host_a5);

        self.state.current_code = code.to_vec();
        let screen_base = self.tb.qd.screen_base;
        let screen_len = usize::from(quickdraw::SCREEN_WIDTH) * usize::from(quickdraw::SCREEN_HEIGHT);
        let screen_before = self.tb.mem.read_bytes(screen_base, screen_len);

        let mut total = 0u64;
        let budget = self.cycle_budget;
        let callback_word = self.callback_word;
        loop {
            let used = {
                let tb = &mut self.tb;
                let state = &mut self.state;
                let cpu = &mut self.cpu;
                let mut bus = XcmdBus {
                    tb,
                    state,
                    block,
                    callback_word,
                };
                cpu.run(&mut bus, CYCLE_CHUNK)
            };
            let used = match used {
                Ok(n) => n,
                Err(error) => return Err(HostError::Cpu(error)),
            };
            total = total.saturating_add(u64::from(used));
            // Let TickCount and QuickDraw's time-dependent traps move inside
            // long-running external code.
            self.tb.tick();
            if self.cpu.take_stop_hit() {
                break;
            }
            if total >= u64::from(budget) || used == 0 {
                return Err(HostError::Hung { cycles: total });
            }
        }

        self.state.current_code.clear();
        let screen_after = self.tb.mem.read_bytes(screen_base, screen_len);
        self.last_screen_dirty = screen_before != screen_after;

        let pass = self.tb.mem.read_u8(block.wrapping_add(OFF_PASS_FLAG)) != 0;
        let return_handle = self.tb.mem.read_u32(block.wrapping_add(OFF_RETURN_VALUE));
        let value = if return_handle == 0 {
            None
        } else {
            self.read_c_string_handle(return_handle)
        };
        Ok(XcmdResult {
            value,
            pass,
            cycles: u32::try_from(total).unwrap_or(u32::MAX),
        })
    }

    fn read_c_string_handle(&mut self, handle: u32) -> Option<String> {
        let data = self.tb.mem.deref_handle(handle)?;
        // The handle came from untrusted 68k code: never trust its recorded
        // size enough to allocate it verbatim. Read in bounded chunks until
        // the terminator (or the same 1 MiB cap used by other probes).
        let size = (self.tb.mem.handle_size(handle)? as usize).min(1 << 20);
        let bytes = self.tb.mem.read_bytes(data, size);
        let end = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
        Some(String::from_utf8_lossy(&bytes[..end]).into_owned())
    }

    /// Mimic HyperCard's final offscreen→window `CopyBits` after a card redraw.
    ///
    /// ColorizeHC (and its descendants) work by patching `_CopyBits` and
    /// merging a colour overlay whenever HyperCard copies its 1-bit card
    /// buffer to the window port.  In a standalone helper call nothing else
    /// triggers that copy, so the probe can request one explicitly.
    pub fn simulate_screen_copy(&mut self) {
        let width = self.state.card_width;
        let height = self.state.card_height;
        let row_bytes = width / 8;
        let pixels = vec![0u8; usize::from(row_bytes) * usize::from(height)];
        self.simulate_screen_copy_with_bitmap(width, height, row_bytes, &pixels);
    }

    /// Let a patched `_CopyBits` composite the real 1-bit card bitmap under its
    /// colour overlay, the way HyperCard's final offscreen-to-window copy did.
    pub fn simulate_screen_copy_with_bitmap(
        &mut self,
        width: u16,
        height: u16,
        row_bytes: u16,
        pixels: &[u8],
    ) {
        let min_row = ((u32::from(width) + 15) / 16) * 2;
        let valid = width > 0
            && height > 0
            && u32::from(width) <= u32::from(quickdraw::SCREEN_WIDTH)
            && u32::from(height) <= u32::from(quickdraw::SCREEN_HEIGHT)
            && u32::from(row_bytes) >= min_row
            && pixels.len() >= usize::from(row_bytes) * usize::from(height);
        let (w, h, rb, source): (u32, u32, u32, Vec<u8>) = if valid {
            (
                u32::from(width),
                u32::from(height),
                u32::from(row_bytes),
                pixels[..usize::from(row_bytes) * usize::from(height)].to_vec(),
            )
        } else {
            let w = u32::from(self.state.card_width.min(quickdraw::SCREEN_WIDTH));
            let h = u32::from(self.state.card_height.min(quickdraw::SCREEN_HEIGHT));
            let rb = ((w + 15) / 16) * 2;
            (w, h, rb, vec![0u8; (rb * h) as usize])
        };
        let pixels_ptr = self.tb.mem.new_ptr(rb * h, true);
        self.tb.mem.write_bytes(pixels_ptr, &source);
        let bitmap = self.tb.mem.new_ptr(14, true);
        self.tb.mem.write_u32(bitmap, pixels_ptr);
        self.tb.mem.write_u16(bitmap.wrapping_add(4), rb as u16);
        // bounds Rect: top,left,bottom,right
        self.tb.mem.write_u16(bitmap.wrapping_add(6), 0);
        self.tb.mem.write_u16(bitmap.wrapping_add(8), 0);
        self.tb.mem.write_u16(bitmap.wrapping_add(10), h as u16);
        self.tb.mem.write_u16(bitmap.wrapping_add(12), w as u16);
        let src_rect = self.tb.mem.new_ptr(8, true);
        let dst_rect = self.tb.mem.new_ptr(8, true);
        for r in [src_rect, dst_rect] {
            self.tb.mem.write_u16(r, 0);
            self.tb.mem.write_u16(r.wrapping_add(2), 0);
            self.tb.mem.write_u16(r.wrapping_add(4), h as u16);
            self.tb.mem.write_u16(r.wrapping_add(6), w as u16);
        }
        let screen_port = self.tb.screen.port;
        let dst_bits = screen_port.wrapping_add(port::port::PORT_BITS);
        let mask = 0u32;
        let mode = 0u16;
        let mut code = Vec::new();
        let long_push = |code: &mut Vec<u8>, v: u32| {
            code.extend_from_slice(&[0x2F, 0x3C]);
            code.extend_from_slice(&v.to_be_bytes());
        };
        long_push(&mut code, bitmap);
        long_push(&mut code, dst_bits);
        long_push(&mut code, src_rect);
        long_push(&mut code, dst_rect);
        code.extend_from_slice(&[0x3F, 0x3C]);
        code.extend_from_slice(&mode.to_be_bytes());
        long_push(&mut code, mask);
        code.extend_from_slice(&[0xA8, 0xEC]); // _CopyBits
        code.extend_from_slice(&[0x4E, 0x75]); // RTS
        let _ = self.call_code(&code, &[]);
        self.tb.mem.dispose_ptr(dst_rect);
        self.tb.mem.dispose_ptr(src_rect);
        self.tb.mem.dispose_ptr(bitmap);
        self.tb.mem.dispose_ptr(pixels_ptr);
    }

    /// Whether a patched `_CopyBits` handler is currently installed.
    #[must_use]
    pub fn copybits_patched(&self) -> bool {
        self.tb
            .trap_patch(0xA8EC)
            .is_some_and(|addr| addr != 0 && !self.tb.is_trap_vector(addr))
    }

    /// Whether the last call needs a patched CopyBits screen composite.
    #[must_use]
    pub fn flush_needed(&self) -> bool {
        self.copybits_patched() && !self.last_screen_dirty
    }

    /// Let a patched `_CopyBits` composite its overlay the way HyperCard's
    /// final offscreen-to-window copy would.  A no-op when no patch exists,
    /// so ordinary drawing XCMDs keep their direct screen output.
    pub fn flush_screen(&mut self) {
        let width = self.state.card_width;
        let height = self.state.card_height;
        let row_bytes = width / 8;
        let pixels = vec![0u8; usize::from(row_bytes) * usize::from(height)];
        self.flush_screen_with_bitmap(width, height, row_bytes, &pixels);
    }

    /// Flush with the caller's live 1-bit card bitmap.
    pub fn flush_screen_with_bitmap(
        &mut self,
        width: u16,
        height: u16,
        row_bytes: u16,
        pixels: &[u8],
    ) {
        if self.flush_needed() {
            self.simulate_screen_copy_with_bitmap(width, height, row_bytes, pixels);
        }
    }

    /// Copy the current 640x480×8 screen into RGB bytes, compositing any
    /// visible XCMD windows on top.
    pub fn screen_rgb(&mut self) -> Vec<u8> {
        self.tb.sync_screen();
        let width = usize::from(quickdraw::SCREEN_WIDTH);
        let height = usize::from(quickdraw::SCREEN_HEIGHT);
        let mut pixels = self.tb.qd.fb.pixels.clone();
        let window_ports: Vec<(u32, quickdraw::Rect, String)> = self
            .state
            .windows
            .iter()
            .map(|(port, info)| (*port, info.global, info.title.clone()))
            .collect();
        for (port, global, title) in window_ports {
            let visible = self.tb.mem.read_u16(port.wrapping_add(0x74)) != 0
                && self.tb.mem.read_u16(port.wrapping_add(0x78)) == 0;
            if self.state.diag {
                eprintln!("[screen] window {port:#x} global={global:?} visible={visible} v74={:#x} v78={:#x} v6e={:#x} has_gworld={}", self.tb.mem.read_u16(port.wrapping_add(0x74)), self.tb.mem.read_u16(port.wrapping_add(0x78)), self.tb.mem.read_u8(port.wrapping_add(0x6e)), self.state.gworlds.contains_key(&port));
            }
            if !visible {
                continue;
            }
            let Some(info) = self.state.gworlds.get(&port) else { continue };
            let Some(pm) = self.tb.mem.deref_handle(info.pixmap) else { continue };
            let base = self.tb.mem.read_u32(pm);
            let row_word = self.tb.mem.read_u16(pm.wrapping_add(port::pixmap::ROW_BYTES));
            let row_bytes = u32::from(row_word & 0x3FFF) as usize;
            let bounds = quickdraw::Rect::read(&mut self.tb.mem, pm.wrapping_add(port::pixmap::BOUNDS));
            let w = usize::from(bounds.width().max(0) as u16);
            let h = usize::from(bounds.height().max(0) as u16);
            if row_bytes == 0 || w == 0 || h == 0 {
                continue;
            }
            for y in 0..h {
                let gy = i32::from(global.top) + y as i32;
                if gy < 0 || gy >= height as i32 {
                    continue;
                }
                for x in 0..w {
                    let gx = i32::from(global.left) + x as i32;
                    if gx < 0 || gx >= width as i32 {
                        continue;
                    }
                    let v = self.tb.mem.read_u8(
                        base.wrapping_add((y * row_bytes + x) as u32),
                    );
                    pixels[usize::try_from(gy).unwrap_or(0) * width
                        + usize::try_from(gx).unwrap_or(0)] = v;
                }
            }
            draw_xwindow_chrome(&mut pixels, width, height, global, &title);
        }
        self.tb.composite_dialogs(&mut pixels, width, height);
        let palette = &self.tb.qd.fb.palette;
        let mut out = Vec::with_capacity(pixels.len() * 3);
        for &i in &pixels {
            let c = palette.get(usize::from(i)).copied().unwrap_or([0, 0, 0]);
            out.extend_from_slice(&c);
        }
        out
    }

    pub fn screen_dimensions(&self) -> (u16, u16) {
        (quickdraw::SCREEN_WIDTH, quickdraw::SCREEN_HEIGHT)
    }

    /// Drain PCM produced by `advance_playback`: (clearQueuedAudio, PCM).
    /// PCM is signed 16-bit little-endian stereo at 44.1 kHz.
    pub fn take_audio(&mut self) -> (bool, Vec<u8>) {
        let clear = std::mem::take(&mut self.state.quicktime.audio_clear);
        let pcm = std::mem::take(&mut self.state.quicktime.audio_pcm);
        (clear, pcm)
    }

    /// Advance playing QuickTime movies by `ticks` (60 Hz) and redraw frames.
    pub fn advance_playback(&mut self, ticks: u32) {
        // Never run guest callbacks or window events on top of a paused
        // TrackControl thumb-drag handler: its stack frame is still live.
        if self.state.suspended_event.is_some() {
            return;
        }
        let pending = quicktime::advance_movies(&mut self.tb, &mut self.state, ticks);
        if pending.is_empty() {
            return;
        }
        for callback in pending {
            let _ = self.run_qt_callback(&callback);
        }
        let windows_before: Vec<(u32, String, Vec<u8>)> = self
            .state
            .windows
            .iter()
            .map(|(port, info)| (*port, info.title.clone(), info.owner_code.clone()))
            .collect();
        let titles: Vec<String> = windows_before
            .iter()
            .map(|(_, title, _)| title.clone())
            .collect();
        for title in titles {
            let _ = self.dispatch_window_event(&title, 0, "", "");
        }
        // Closing an XWindow through callback 101 tells HyperCard to destroy
        // the port; HyperCard then delivers the close event so the XCMD can
        // dispose its document, movie and controller.
        for (port, _title, code) in windows_before {
            if !self.state.windows.contains_key(&port) && !code.is_empty() {
                let _ = self.dispatch_window_event_code(port, &code, 1001, "", "");
            }
        }
    }

    fn run_qt_callback(
        &mut self,
        callback: &quicktime::PendingCallback,
    ) -> Result<(), HostError> {
        if callback.owner_code.is_empty()
            || callback.owner_code.len() > (ad_memory::HEAP_BASE - ad_memory::CODE_REGION) as usize
        {
            return Ok(());
        }
        let screen_port = self.tb.screen.port;
        self.tb.set_port(screen_port);
        self.tb.mem.write_bytes(ad_memory::CODE_REGION, &callback.owner_code);
        let block = self.tb.mem.new_ptr(XCMD_BLOCK_SIZE, true);
        if block == 0 {
            return Err(HostError::OutOfMemory("QuickTime callback block"));
        }
        self.tb.mem.write_u32(block.wrapping_add(OFF_ENTRY_POINT), self.callback);
        let mut sp = STACK_TOP;
        sp = sp.wrapping_sub(4);
        self.tb.mem.write_u32(sp, callback.cb);
        sp = sp.wrapping_sub(4);
        self.tb.mem.write_u32(sp, callback.refcon);
        sp = sp.wrapping_sub(4);
        self.tb.mem.write_u32(sp, HOST_RETURN);
        self.cpu.set_sp(sp);
        self.cpu.set_pc(callback.proc);
        self.cpu.set_sr(0x2000);
        self.cpu.set_addr(0, block);
        self.cpu.set_addr(5, self.host_a5);
        self.state.current_code = callback.owner_code.clone();
        let mut total = 0u64;
        let budget = self.cycle_budget;
        let callback_word = self.callback_word;
        let result = loop {
            let used = {
                let tb = &mut self.tb;
                let state = &mut self.state;
                let cpu = &mut self.cpu;
                let mut bus = XcmdBus {
                    tb,
                    state,
                    block,
                    callback_word,
                };
                cpu.run(&mut bus, CYCLE_CHUNK)
            };
            let used = match used {
                Ok(n) => n,
                Err(error) => break Err(HostError::Cpu(error)),
            };
            total = total.saturating_add(u64::from(used));
            self.tb.tick();
            if self.cpu.take_stop_hit() {
                break Ok(());
            }
            if total >= u64::from(budget) || used == 0 {
                break Err(HostError::Hung { cycles: total });
            }
        };
        self.state.current_code.clear();
        self.tb.mem.dispose_ptr(block);
        result
    }

    /// Deliver an Event Manager record to the XCMD that owns `title`'s
    /// window, or to the topmost visible XCMD window at the event point when
    /// `title` is `None`.  Returns the title of the window that received it
    /// and any HyperTalk messages the XCMD queued through callback 1/5.
    pub fn dispatch_window_input(
        &mut self,
        title: Option<&str>,
        event: WindowEvent,
    ) -> Result<Option<String>, HostError> {
        self.state.pending_messages.clear();
        if self.state.suspended_event.is_some() {
            let (win_title, global) = {
                let suspended = self
                    .state
                    .suspended_event
                    .as_ref()
                    .expect("suspended event present");
                let info = self.state.windows.get(&suspended.port);
                (
                    info.map(|i| i.title.clone()).unwrap_or_default(),
                    info.map(|i| i.global),
                )
            };
            let matches = title
                .map_or(true, |wanted| wanted.eq_ignore_ascii_case(&win_title));
            if matches && (event.what == WINDOW_DRAG_MOVE_EVENT || event.what == 2) {
                if let Some(global) = global {
                    let local_v = i32::from(event.v) - i32::from(global.top);
                    let thumb = self
                        .state
                        .suspended_event
                        .as_ref()
                        .expect("suspended event present")
                        .thumb;
                    if self.tb.drag_thumb_to(&thumb, local_v) {
                        self.last_screen_dirty = true;
                    }
                    if event.what == 2 {
                        let _ = self.resume_suspended_event()?;
                    }
                    return Ok(Some(win_title));
                }
            }
            // The paused handler owns the guest stack and CPU until mouseUp.
            return Ok(None);
        }
        let port_code = match title {
            Some(wanted) => self.find_window(wanted),
            None => {
                let hit = self.tb.xwindow_at(event.h, event.v);
                hit.and_then(|port| {
                    self.state
                        .windows
                        .get(&port)
                        .map(|info| (port, info.owner_code.clone()))
                })
            }
        };
        let Some((port, code)) = port_code else {
            // A click outside every external window must not carry stale
            // callback messages into the next unrelated event.
            self.state.pending_messages.clear();
            return Ok(None);
        };
        let title = self
            .state
            .windows
            .get(&port)
            .map(|info| info.title.clone())
            .unwrap_or_default();
        if event.what == WINDOW_WHEEL_EVENT {
            let steps = (event.message as i32).clamp(-20, 20);
            if steps != 0 {
                let part = if steps > 0 { 21 } else { 20 };
                for _ in 0..steps.unsigned_abs().min(20) {
                    let Some((h, v)) = self.tb.scrollbar_part_point(port, part) else {
                        break;
                    };
                    self.dispatch_synthetic_click(port, &code, h, v)?;
                }
            }
            return Ok(Some(title));
        }
        if matches!(event.what, 3 | 5) {
            let key = ((event.message >> 8) & 0xFF) as u8;
            let part = match key {
                0x7E => Some(20), // up arrow
                0x7D => Some(21), // down arrow
                0x74 => Some(22), // page up
                0x79 => Some(23), // page down
                _ => None,
            };
            if let Some(part) = part {
                if self.tb.has_vertical_scrollbar(port) {
                    if let Some((h, v)) = self.tb.scrollbar_part_point(port, part) {
                        self.dispatch_synthetic_click(port, &code, h, v)?;
                    }
                    return Ok(Some(title));
                }
            }
        }
        self.dispatch_window_event_record(port, &code, event, "", "")?;
        Ok(Some(title))
    }

    /// Deliver a synthesized mouseDown/mouseUp pair to an XCMD window; used
    /// by wheel and keyboard scrolling to click its scrollbar like a user.
    fn dispatch_synthetic_click(
        &mut self,
        port: u32,
        code: &[u8],
        h: i16,
        v: i16,
    ) -> Result<(), HostError> {
        let down = WindowEvent {
            what: 1,
            h,
            v,
            ..WindowEvent::default()
        };
        self.dispatch_window_event_record(port, code, down, "", "")?;
        let up = WindowEvent {
            what: 2,
            h,
            v,
            ..WindowEvent::default()
        };
        let _ = self.dispatch_window_event_record(port, code, up, "", "")?;
        Ok(())
    }

    /// Continue a window event paused inside TrackControl's thumb drag.
    fn resume_suspended_event(&mut self) -> Result<String, HostError> {
        let Some(ctx) = self.state.suspended_event.take() else {
            return Ok(String::new());
        };
        self.tb.mem.write_bytes(ad_memory::CODE_REGION, &ctx.code);
        self.state.current_code = ctx.code.clone();
        self.tb.set_port(ctx.port);
        for n in 0..8u8 {
            self.cpu.set_data(n, ctx.d[usize::from(n)]);
        }
        for n in 0..7u8 {
            self.cpu.set_addr(n, ctx.a[usize::from(n)]);
        }
        self.cpu.set_sp(ctx.sp);
        self.cpu.set_sr(ctx.sr);
        self.cpu.set_pc(ctx.pc);
        let _ = self.cpu.take_stop_hit();
        self.state.window_event_active = true;
        let block = ctx.block;
        let mut total = 0u64;
        let budget = self.cycle_budget;
        let callback_word = self.callback_word;
        let run_result = loop {
            let used = {
                let tb = &mut self.tb;
                let state = &mut self.state;
                let cpu = &mut self.cpu;
                let mut bus = XcmdBus {
                    tb,
                    state,
                    block,
                    callback_word,
                };
                cpu.run(&mut bus, CYCLE_CHUNK)
            };
            let used = match used {
                Ok(n) => n,
                Err(error) => break Err(HostError::Cpu(error)),
            };
            total = total.saturating_add(u64::from(used));
            self.tb.tick();
            if self.cpu.take_stop_hit() {
                break Ok(());
            }
            if total >= u64::from(budget) || used == 0 {
                break Err(HostError::Hung { cycles: total });
            }
        };
        self.state.window_event_active = false;
        let result_ptr = self.tb.mem.read_u32(ctx.record.wrapping_add(56));
        let result = if result_ptr != 0 {
            let bytes = read_c_string(&mut self.tb, result_ptr, 4096);
            String::from_utf8_lossy(&bytes).into_owned()
        } else {
            String::new()
        };
        if ctx.value_handle != 0 {
            self.tb.mem.dispose_handle(ctx.value_handle);
        }
        if ctx.msg_ptr != 0 {
            self.tb.mem.dispose_ptr(ctx.msg_ptr);
        }
        self.tb.mem.dispose_ptr(ctx.record);
        self.tb.mem.dispose_ptr(ctx.block);
        self.state.current_code.clear();
        run_result?;
        self.last_screen_dirty = true;
        Ok(result)
    }

    /// Deliver an Event Manager record to the named XCMD window.
    pub fn send_window_event(&mut self, title: &str, event: WindowEvent) -> Result<bool, HostError> {
        Ok(self.dispatch_window_input(Some(title), event)?.is_some())
    }

    /// Take HyperTalk messages queued by XCMD callback requests 1/5 since the
    /// last call.
    pub fn take_pending_messages(&mut self) -> Vec<Vec<u8>> {
        std::mem::take(&mut self.state.pending_messages)
    }

    pub fn window_list(&mut self) -> Vec<(u32, String, bool)> {
        self.state
            .windows
            .iter()
            .map(|(port, info)| {
                let visible = self.tb.mem.read_u16(port.wrapping_add(0x74)) != 0
                    && self.tb.mem.read_u16(port.wrapping_add(0x78)) == 0;
                (*port, info.title.clone(), visible)
            })
            .collect()
    }

    /// Copy an XCMD window's content pixmap as RGB888, for native printing.
    pub fn window_snapshot(
        &mut self,
        title: &str,
    ) -> Result<Option<(u16, u16, Vec<u8>)>, HostError> {
        let Some((port, _)) = self.find_window(title) else {
            return Ok(None);
        };
        let Some(info) = self.state.gworlds.get(&port) else {
            return Ok(None);
        };
        let pixmap = info.pixmap;
        let Some(pm) = self.tb.mem.deref_handle(pixmap) else {
            return Ok(None);
        };
        let base = self.tb.mem.read_u32(pm);
        let row_word = self.tb.mem.read_u16(pm.wrapping_add(port::pixmap::ROW_BYTES));
        let row_bytes = usize::from(row_word & 0x3FFF);
        let bounds = quickdraw::Rect::read(&mut self.tb.mem, pm.wrapping_add(port::pixmap::BOUNDS));
        let w = usize::try_from(bounds.width().max(0)).unwrap_or(0);
        let h = usize::try_from(bounds.height().max(0)).unwrap_or(0);
        if row_bytes == 0 || w == 0 || h == 0 || w > 4096 || h > 4096 {
            return Ok(None);
        }
        let palette = self.tb.qd.fb.palette.clone();
        let mut rgb = Vec::with_capacity(w * h * 3);
        for y in 0..h {
            for x in 0..w {
                let v = self
                    .tb
                    .mem
                    .read_u8(base.wrapping_add((y * row_bytes + x) as u32));
                let c = palette.get(usize::from(v)).copied().unwrap_or([0, 0, 0]);
                rgb.extend_from_slice(&c);
            }
        }
        Ok(Some((w as u16, h as u16, rgb)))
    }

    fn find_window(&self, title: &str) -> Option<(u32, Vec<u8>)> {
        self.state
            .windows
            .iter()
            .find(|(_, info)| info.title.eq_ignore_ascii_case(title))
            .map(|(port, info)| (*port, info.owner_code.clone()))
    }

    pub fn set_window_visible(&mut self, title: &str, show: bool) -> Result<bool, HostError> {
        let Some((port, _)) = self.find_window(title) else {
            return Ok(false);
        };
        self.tb.mem.write_u16(port.wrapping_add(0x74), u16::from(show));
        self.tb.mem.write_u16(port.wrapping_add(0x78), u16::from(!show));
        self.tb.mem.write_u8(port.wrapping_add(0x6e), u8::from(show));
        if show {
            // HyperCard's ShowWindow generates an update event; give the
            // owning XCMD a chance to draw into its window.
            let _ = self.dispatch_window_event(title, 6, "", "");
        }
        Ok(true)
    }

    pub fn close_window(&mut self, title: &str) -> Result<bool, HostError> {
        let Some((port, _)) = self.find_window(title) else {
            return Ok(false);
        };
        let _ = self.dispatch_window_event(title, 1001, "", "");
        if self.state.windows.remove(&port).is_some() {
            self.tb.unregister_xwindow(port);
            self.tb.mem.write_u16(port.wrapping_add(0x74), 0);
            self.tb.mem.write_u16(port.wrapping_add(0x78), 1);
            self.tb.mem.write_u8(port.wrapping_add(0x6e), 0);
        }
        Ok(true)
    }

    pub fn send_window_message(&mut self, title: &str, message: &str) -> Result<String, HostError> {
        self.dispatch_window_event(title, 1200, message, "")
    }

    pub fn set_window_property(
        &mut self,
        title: &str,
        property: &str,
        value: &str,
    ) -> Result<bool, HostError> {
        if self.find_window(title).is_none() {
            return Ok(false);
        }
        let _ = self.dispatch_window_event(title, 1201, property, value)?;
        Ok(true)
    }

    pub fn get_window_property(
        &mut self,
        title: &str,
        property: &str,
    ) -> Result<Option<String>, HostError> {
        if self.find_window(title).is_none() {
            return Ok(None);
        }
        // 1202 expects the property name in the message field and writes a
        // result.  The movie XCMD copies its result through the record; if it
        // does not produce one we report an empty string.
        let result = self.dispatch_window_event(title, 1202, property, "")?;
        Ok(Some(result))
    }

    fn dispatch_window_event(
        &mut self,
        title: &str,
        what: i16,
        message: &str,
        value: &str,
    ) -> Result<String, HostError> {
        let Some((port, code)) = self.find_window(title) else {
            return Ok(String::new());
        };
        self.dispatch_window_event_code(port, &code, what, message, value)
    }

    fn dispatch_window_event_code(
        &mut self,
        port: u32,
        code: &[u8],
        what: i16,
        message: &str,
        value: &str,
    ) -> Result<String, HostError> {
        self.dispatch_window_event_record(
            port,
            code,
            WindowEvent {
                what,
                ..WindowEvent::default()
            },
            message,
            value,
        )
    }

    fn dispatch_window_event_record(
        &mut self,
        port: u32,
        code: &[u8],
        event: WindowEvent,
        message: &str,
        value: &str,
    ) -> Result<String, HostError> {
        let what = event.what;
        if code.is_empty() {
            return Ok(String::new());
        }
        if code.len() > (ad_memory::HEAP_BASE - ad_memory::CODE_REGION) as usize {
            return Err(HostError::CodeTooLarge(code.len()));
        }
        // The special window event packet HyperCard passes in params[0]:
        // 16-byte EventRecord, WindowPtr, message Pascal string, value handle,
        // ... and a result slot at offset 56.
        let record = self.tb.mem.new_ptr(64, true);
        if record == 0 {
            return Err(HostError::OutOfMemory("window event record"));
        }
        self.tb.mem.write_u16(record, what as u16);
        self.tb
            .mem
            .write_u32(record.wrapping_add(2), event.message);
        self.tb.mem.write_u32(record.wrapping_add(6), event.when);
        self.tb.mem.write_u16(record.wrapping_add(10), event.v as u16);
        self.tb.mem.write_u16(record.wrapping_add(12), event.h as u16);
        self.tb
            .mem
            .write_u16(record.wrapping_add(14), event.modifiers);
        self.tb.mem.write_u32(record.wrapping_add(16), port);
        let mut msg_ptr = 0u32;
        let mut value_handle = 0u32;
        if (what == 1200 || what == 1201 || what == 1202) && !message.is_empty() {
            msg_ptr = self.tb.mem.new_ptr(256, true);
            if msg_ptr == 0 {
                self.tb.mem.dispose_ptr(record);
                return Err(HostError::OutOfMemory("window message"));
            }
            let bytes = message.as_bytes();
            let n = bytes.len().min(254);
            self.tb.mem.write_u8(msg_ptr, n as u8);
            self.tb.mem.write_bytes(msg_ptr.wrapping_add(1), &bytes[..n]);
            self.tb.mem.write_u32(record.wrapping_add(20), msg_ptr);
        }
        if what == 1201 && !value.is_empty() {
            let bytes = value.as_bytes();
            value_handle = self.tb.mem.new_handle(bytes.len() as u32 + 1, true);
            if value_handle == 0 {
                if msg_ptr != 0 {
                    self.tb.mem.dispose_ptr(msg_ptr);
                }
                self.tb.mem.dispose_ptr(record);
                return Err(HostError::OutOfMemory("window property value"));
            }
            if let Some(data) = self.tb.mem.deref_handle(value_handle) {
                self.tb.mem.write_bytes(data, bytes);
                self.tb.mem.write_u8(data.wrapping_add(bytes.len() as u32), 0);
            }
            self.tb.mem.write_u32(record.wrapping_add(24), value_handle);
        }
        let block = self.tb.mem.new_ptr(XCMD_BLOCK_SIZE, true);
        if block == 0 {
            if value_handle != 0 {
                self.tb.mem.dispose_handle(value_handle);
            }
            if msg_ptr != 0 {
                self.tb.mem.dispose_ptr(msg_ptr);
            }
            self.tb.mem.dispose_ptr(record);
            return Err(HostError::OutOfMemory("window XCmdBlock"));
        }
        self.tb.mem.write_u16(block.wrapping_add(OFF_PARAM_COUNT), (-1i16) as u16);
        self.tb.mem.write_u32(block.wrapping_add(OFF_PARAMS), record);
        self.tb.mem.write_u32(block.wrapping_add(OFF_ENTRY_POINT), self.callback);
        self.tb.mem.write_u16(block.wrapping_add(OFF_REQUEST), 0);
        self.tb.mem.write_u16(block.wrapping_add(OFF_RESULT), 0);

        let screen_port = self.tb.screen.port;
        self.tb.set_port(screen_port);
        self.tb.mem.write_bytes(ad_memory::CODE_REGION, code);
        let screen_base = self.tb.qd.screen_base;
        let screen_len = usize::from(quickdraw::SCREEN_WIDTH) * usize::from(quickdraw::SCREEN_HEIGHT);
        let screen_before = self.tb.mem.read_bytes(screen_base, screen_len);

        let mut sp = STACK_TOP;
        sp = sp.wrapping_sub(4);
        self.tb.mem.write_u32(sp, block);
        sp = sp.wrapping_sub(4);
        self.tb.mem.write_u32(sp, HOST_RETURN);
        self.cpu.set_sp(sp);
        self.cpu.set_pc(ad_memory::CODE_REGION);
        self.cpu.set_sr(0x2000);
        self.cpu.set_addr(0, block);
        self.state.current_code = code.to_vec();

        let mut total = 0u64;
        let budget = self.cycle_budget;
        let callback_word = self.callback_word;
        self.state.window_event_active = true;
        let run_result = loop {
            let used = {
                let tb = &mut self.tb;
                let state = &mut self.state;
                let cpu = &mut self.cpu;
                let mut bus = XcmdBus {
                    tb,
                    state,
                    block,
                    callback_word,
                };
                cpu.run(&mut bus, CYCLE_CHUNK)
            };
            let used = match used {
                Ok(n) => n,
                Err(error) => break Err(HostError::Cpu(error)),
            };
            total = total.saturating_add(u64::from(used));
            self.tb.tick();
            if self.cpu.take_stop_hit() {
                break Ok(());
            }
            if total >= u64::from(budget) || used == 0 {
                break Err(HostError::Hung { cycles: total });
            }
        };
        self.state.window_event_active = false;
        if run_result.is_ok() {
            if let Some(pending) = self.state.pending_suspend.take() {
                let screen_after = self.tb.mem.read_bytes(screen_base, screen_len);
                let mut d = [0u32; 8];
                for i in 0..8u8 {
                    d[usize::from(i)] = self.cpu.data(i);
                }
                let mut a = [0u32; 7];
                for i in 0..7u8 {
                    a[usize::from(i)] = self.cpu.addr(i);
                }
                self.state.suspended_event = Some(SuspendedEvent {
                    port,
                    record,
                    block,
                    msg_ptr,
                    value_handle,
                    code: code.to_vec(),
                    d,
                    a,
                    sp: self.cpu.sp(),
                    sr: self.cpu.sr(),
                    pc: pending.continuation_pc,
                    thumb: pending.thumb,
                });
                self.last_screen_dirty = screen_before != screen_after;
                return Ok(String::new());
            }
        } else {
            self.state.pending_suspend = None;
        }
        let result_ptr = self.tb.mem.read_u32(record.wrapping_add(56));
        let result = if result_ptr != 0 {
            let bytes = read_c_string(&mut self.tb, result_ptr, 4096);
            String::from_utf8_lossy(&bytes).into_owned()
        } else {
            String::new()
        };
        if value_handle != 0 {
            self.tb.mem.dispose_handle(value_handle);
        }
        if msg_ptr != 0 {
            self.tb.mem.dispose_ptr(msg_ptr);
        }
        self.tb.mem.dispose_ptr(record);
        self.tb.mem.dispose_ptr(block);
        run_result?;
        let screen_after = self.tb.mem.read_bytes(screen_base, screen_len);
        self.last_screen_dirty = screen_before != screen_after;
        Ok(result)
    }
}

/// Screen dimensions shared with the After Dark runtime.
pub const SCREEN_WIDTH: u16 = quickdraw::SCREEN_WIDTH;
pub const SCREEN_HEIGHT: u16 = quickdraw::SCREEN_HEIGHT;

/// Bus wrapper that services the one HyperCard callback slot for the current
/// XCmdBlock, then delegates every real Toolbox trap to `Toolbox`.
struct XcmdBus<'a> {
    tb: &'a mut Toolbox,
    state: &'a mut XcmdState,
    block: u32,
    callback_word: u16,
}

impl Bus for XcmdBus<'_> {
    fn read_u8(&mut self, addr: u32) -> u8 {
        self.tb.mem.read_u8(addr)
    }
    fn read_u16(&mut self, addr: u32) -> u16 {
        self.tb.mem.read_u16(addr)
    }
    fn read_u32(&mut self, addr: u32) -> u32 {
        self.tb.mem.read_u32(addr)
    }
    fn write_u8(&mut self, addr: u32, value: u8) {
        Bus::write_u8(self.tb, addr, value);
    }
    fn write_u16(&mut self, addr: u32, value: u16) {
        Bus::write_u16(self.tb, addr, value);
    }
    fn write_u32(&mut self, addr: u32, value: u32) {
        Bus::write_u32(self.tb, addr, value);
    }
    fn trap(&mut self, trap: u16, regs: &mut dyn Registers) -> Result<(), TrapError> {
        if trap == ACTION_RETURN_TRAP {
            if let Some(ctx) = self.state.control_resume.pop() {
                for i in 0..8u8 {
                    regs.set_data(i, ctx.d[usize::from(i)]);
                }
                for i in 0..7u8 {
                    regs.set_addr(i, ctx.a[usize::from(i)]);
                }
                regs.set_sp(ctx.sp);
                regs.set_resume_pc(ctx.pc);
                if let Some(c) = ctx.ccr {
                    regs.set_condition_codes(c);
                }
            }
            return Ok(());
        }
        if trap == self.callback_word {
            let ret = self.tb.mem.read_u32(regs.sp());
            if self.state.diag {
                eprintln!(
                    "[cb] called from {ret:#x} sp={:#x} pc={:#x} block={:#x}",
                    regs.sp(),
                    regs.trap_pc(),
                    self.block
                );
            }
            let diag = self.state.diag;
            hypercard_callback(self.tb, self.state, self.block, diag);
            return Ok(());
        }
        if trap == 0xAAAA {
            quicktime::dispatch(self.tb, self.state, regs);
            return Ok(());
        }
        if trap == 0xAA52 {
            highlevel_fs_dispatch(self.tb, self.state, regs);
            return Ok(());
        }
        if trap == 0xA82A {
            quicktime::component_dispatch(self.tb, self.state, regs);
            return Ok(());
        }
        if trap == 0xAAA3 {
            quicktime::codec_dispatch(self.tb, self.state, regs);
            return Ok(());
        }
        if is_file_trap(trap) {
            handle_file_trap(self.tb, self.state, trap, regs);
            return Ok(());
        }
        if trap == 0xA997 {
            open_res_file(self.tb, self.state, regs);
            return Ok(());
        }
        if trap == 0xA9C4 {
            open_rf_perm(self.tb, self.state, regs);
            return Ok(());
        }
        if trap == 0xAB1D {
            qdoffscreen(self.tb, self.state, regs);
            return Ok(());
        }
        if trap == 0xA91D {
            let sp = regs.sp();
            let window = self.tb.mem.read_u32(sp.wrapping_add(6));
            let old_pixels = self.state.gworlds.get(&window).map(|g| g.pixels);
            Bus::trap(self.tb, trap, regs)?;
            if let Some(info) = self.state.gworlds.get_mut(&window) {
                if let Some(pm) = self.tb.mem.deref_handle(info.pixmap) {
                    let new_base = self.tb.mem.read_u32(pm);
                    if old_pixels != Some(new_base) {
                        info.pixels = new_base;
                    }
                }
            }
            return Ok(());
        }
        if trap == 0xA91B {
            let sp = regs.sp();
            let new_h = self.tb.mem.read_u16(sp.wrapping_add(4)) as i16;
            let new_v = self.tb.mem.read_u16(sp.wrapping_add(2)) as i16;
            let w = self.tb.mem.read_u32(sp.wrapping_add(6));
            if let Some(win) = self.state.windows.get_mut(&w) {
                win.global.left = new_h;
                win.global.top = new_v;
            }
            Bus::trap(self.tb, trap, regs)?;
            return Ok(());
        }
        Bus::trap(self.tb, trap, regs)?;
        if self.state.window_event_active && self.state.suspended_event.is_none() {
            if let Some(thumb) = self.tb.pending_thumb_track.take() {
                self.state.pending_suspend = Some(PendingSuspend {
                    continuation_pc: regs.trap_pc().wrapping_add(2),
                    thumb,
                });
                // Stop at HOST_RETURN instead of continuing after TrackControl;
                // mouseUp restores these registers and resumes the handler.
                regs.set_resume_pc(HOST_RETURN);
                return Ok(());
            }
        } else {
            self.tb.pending_thumb_track = None;
        }
        self.start_pending_control_action(regs);
        Ok(())
    }
}

impl XcmdBus<'_> {
    /// Classic TrackControl runs its actionProc synchronously, before the
    /// caller continues.  TextWindow depends on that: its event handler makes
    /// its line-pointer table absolute only for the handler's duration, so a
    /// callback deferred until after the XCMD returns sees offsets instead of
    /// pointers.  Redirect the CPU at the trap's return to the actionProc and
    /// return via ACTION_RETURN_TRAP, restoring the caller's registers/PC.
    fn start_pending_control_action(&mut self, regs: &mut dyn Registers) {
        let Some((proc, control, part)) = self.tb.pending_control_actions.pop() else {
            return;
        };
        if proc < ad_memory::CODE_REGION
            || (proc - ad_memory::CODE_REGION) as usize >= self.state.current_code.len()
        {
            return;
        }
        if self.state.trap_stub == 0 {
            let stub = self.tb.mem.new_ptr(8, true);
            if stub == 0 {
                return;
            }
            self.tb.mem.write_u16(stub, ACTION_RETURN_TRAP);
            self.state.trap_stub = stub;
        }
        let depth = u32::try_from(self.state.control_resume.len()).unwrap_or(0);
        let mut d = [0u32; 8];
        for (i, slot) in d.iter_mut().enumerate() {
            *slot = regs.data(i as u8);
        }
        let mut a = [0u32; 7];
        for (i, slot) in a.iter_mut().enumerate() {
            *slot = regs.addr(i as u8);
        }
        let saved_sp = regs.sp();
        let continuation = regs.trap_pc().wrapping_add(2);
        let ctx = ControlResume {
            d,
            a,
            sp: saved_sp,
            pc: continuation,
            ccr: regs.condition_codes(),
        };
        self.state.control_resume.push(ctx);
        let action_sp = saved_sp
            .wrapping_sub(0x2000)
            .wrapping_sub(depth.wrapping_mul(0x4000))
            & !1u32;
        self.tb.mem.write_u32(action_sp, self.state.trap_stub);
        self.tb.mem.write_u16(action_sp.wrapping_add(4), part as u16);
        self.tb.mem.write_u32(action_sp.wrapping_add(6), control);
        regs.set_sp(action_sp);
        regs.set_resume_pc(proc);
    }
}

/// Service the HyperCard 1.2 callback set used by ordinary XCMDs.  Unknown
/// requests report 2 (`xresNotImp`), the documented answer, so a caller can
/// take its fallback path instead of crashing.
fn hypercard_callback(tb: &mut Toolbox, state: &mut XcmdState, block: u32, diag: bool) {
    let request = tb.mem.read_u16(block.wrapping_add(OFF_REQUEST)) as i16;
    if diag {
        let mut preview = [0u32; 8];
        for (i, v) in preview.iter_mut().enumerate() {
            *v = tb
                .mem
                .read_u32(block.wrapping_add(OFF_IN_ARGS).wrapping_add(i as u32 * 4));
        }
        let extra = if request == 2 {
            format!(" expr={:?}", read_pascal(tb, preview[0]))
        } else if request == 45 || request == 46 || request == 47 || request == 48 {
            let a6 = preview[0].wrapping_add(256); // link #-256 in the XCMD helper
            let a1 = tb.mem.read_u32(a6.wrapping_add(8));
            let a2 = tb.mem.read_u32(a6.wrapping_add(12));
            let a3 = tb.mem.read_u32(a6.wrapping_add(16));
            format!(
                " str={:?} args=[{a1:#x},{a2:#x},{a3:#x}] local={:?}",
                read_number_text(tb, preview[0]),
                tb.mem.read_bytes(preview[0], 16)
            )
        } else {
            String::new()
        };
        eprintln!("[cb] request {request} in={preview:?}{extra}");
    }
    let mut ins = [0u32; 8];
    for (i, slot) in ins.iter_mut().enumerate() {
        *slot = tb
            .mem
            .read_u32(block.wrapping_add(OFF_IN_ARGS).wrapping_add(i as u32 * 4));
    }
    let mut outs = [0u32; 4];
    let mut result: u16 = 0;

    match request {
        1 | 5 => {
            // SendCardMessage / SendHCMessage: the argument is a Pascal
            // message string like "WinCommand G024".  Queue it for the host
            // window that owns this helper; the client dispatches it through
            // HyperTalk after the window event returns.
            let bytes = read_pascal(tb, ins[0]);
            if !bytes.is_empty() {
                state.pending_messages.push(bytes);
            }
        }
        2 => {
            // xreqEvalExpr(Pascal expression) -> Handle to a C string.
            let expr = read_pascal(tb, ins[0]);
            let text = String::from_utf8_lossy(&expr).trim().to_ascii_lowercase();
            let value: Option<Vec<u8>> = match text.as_str() {
                "the rect of this card" | "the rect of card window"
                | "the rect of this card window" => Some(
                    format!("0,0,{},{}", state.card_width, state.card_height).into_bytes(),
                ),
                "the version" => Some(b"2.4.1".to_vec()),
                // HyperCard's `the long version` is xxyyzzrr (major, minor,
                // stage, release), used by movie XCMD to require 2.1+.
                "the long version" => Some(b"02418000".to_vec()),
                "the environment" => Some(b"HyperCard".to_vec()),
                _ => eval_item_of_it(&text, &state.it_value),
            };
            if let Some(bytes) = value {
                let handle = tb.mem.new_handle(bytes.len() as u32 + 1, true);
                if handle == 0 {
                    result = 1;
                } else if let Some(data) = tb.mem.deref_handle(handle) {
                    tb.mem.write_bytes(data, &bytes);
                    tb.mem.write_u8(data.wrapping_add(bytes.len() as u32), 0);
                    outs[0] = handle;
                } else {
                    result = 1;
                }
            } else {
                result = 1;
            }
        }
        3 => {
            // xreqStringLength: C string -> long
            let bytes = read_c_string(tb, ins[0], 4096);
            outs[0] = bytes.len() as u32;
        }
        4 => {
            // xreqFindString: inArgs[0] = Pascal search string,
            // inArgs[1] = C string to search. Returns a pointer to the first
            // occurrence, or 0. HyperCard's string matching folds ASCII case.
            let needle = read_pascal(tb, ins[0]);
            let hay_ptr = ins[1];
            let hay = read_c_string(tb, hay_ptr, 1 << 20);
            if needle.is_empty() {
                outs[0] = hay_ptr;
            } else if needle.len() <= hay.len() {
                let fold = |b: u8| b.to_ascii_lowercase();
                let found = (0..=hay.len() - needle.len()).find(|&i| {
                    hay[i..i + needle.len()]
                        .iter()
                        .map(|&b| fold(b))
                        .eq(needle.iter().map(|&b| fold(b)))
                });
                if let Some(i) = found {
                    outs[0] = hay_ptr.wrapping_add(i as u32);
                }
            }
        }
        6 => {
            // xreqZeroBytes(ptr, count)
            let ptr = ins[0];
            let count = ins[1].min(1024 * 1024);
            for i in 0..count {
                tb.mem.write_u8(ptr.wrapping_add(i), 0);
            }
        }
        7 => {
            // xreqPasToZero(Pascal string) -> Handle to C string
            let bytes = read_pascal(tb, ins[0]);
            let handle = tb.mem.new_handle(bytes.len() as u32 + 1, true);
            if handle == 0 {
                result = 1;
            } else if let Some(data) = tb.mem.deref_handle(handle) {
                tb.mem.write_bytes(data, &bytes);
                tb.mem.write_u8(data.wrapping_add(bytes.len() as u32), 0);
                outs[0] = handle;
            } else {
                result = 1;
            }
        }
        8 => {
            // xreqZeroToPas(C string, dest Pascal)
            let bytes = read_c_string(tb, ins[0], 255);
            write_pascal(tb, ins[1], &bytes);
        }
        9 => {
            // xreqStrToLong(Pascal string) -> unsigned long
            let bytes = read_pascal(tb, ins[0]);
            let text = String::from_utf8_lossy(&bytes);
            outs[0] = text.trim().parse::<u32>().unwrap_or(0);
        }
        10 => {
            // xreqStrToNum(Pascal string) -> signed long
            let bytes = read_pascal(tb, ins[0]);
            let text = String::from_utf8_lossy(&bytes);
            outs[0] = text.trim().parse::<i32>().unwrap_or(0) as u32;
        }
        11 => {
            // xreqStrToBool(Pascal string)
            let bytes = read_pascal(tb, ins[0]);
            let text = String::from_utf8_lossy(&bytes).to_ascii_lowercase();
            outs[0] = u32::from(text == "true" || text == "1");
        }
        13 => {
            // xreqLongToStr(unsigned long, dest Pascal)
            let text = format!("{}", ins[0]);
            let bytes = text.as_bytes();
            let n = bytes.len().min(255);
            write_pascal(tb, ins[1], &bytes[..n]);
        }
        14 => {
            // xreqNumToStr(signed long, dest Pascal)
            let text = format!("{}", ins[0] as i32);
            let bytes = text.as_bytes();
            let n = bytes.len().min(255);
            write_pascal(tb, ins[1], &bytes[..n]);
        }
        15 => {
            // xreqLongToHex(value, digits, dest Pascal string).  The digits
            // argument is the minimum width; QuickTime Tools calls this with
            // 8 to turn the Gestalt 'qtim' response into a fixed-width hex
            // version string.
            let value = ins[0];
            let digits = ins[1].clamp(1, 16) as usize;
            let text = if digits >= 8 {
                format!("{value:08X}")
            } else {
                format!("{value:0digits$X}", digits = digits)
            };
            let text = if digits > 8 && text.len() < digits {
                format!("{text:0>digits$}", digits = digits)
            } else {
                text
            };
            write_pascal(tb, ins[2], text.as_bytes());
        }
        16 => {
            // xreqBoolToStr(bool, dest Pascal)
            let text = if ins[0] != 0 { "true" } else { "false" };
            write_pascal(tb, ins[1], text.as_bytes());
        }
        18 => {
            // xreqGetGlobal: inArgs[0] = Str255 name, outArgs[0] = Handle C string
            let name = read_pascal(tb, ins[0]);
            let value = state.globals.get(&name).cloned().unwrap_or_default();
            let handle = tb.mem.new_handle(value.len() as u32 + 1, true);
            if handle == 0 {
                result = 1;
            } else if let Some(data) = tb.mem.deref_handle(handle) {
                tb.mem.write_bytes(data, &value);
                tb.mem.write_u8(data.wrapping_add(value.len() as u32), 0);
                outs[0] = handle;
            } else {
                result = 1;
            }
        }
        19 => {
            // xreqSetGlobal: inArgs[0] = Str255 name, inArgs[1] = Handle C string
            let name = read_pascal(tb, ins[0]);
            let value = if ins[1] == 0 {
                Vec::new()
            } else if let Some(data) = tb.mem.deref_handle(ins[1]) {
                read_c_string(tb, data, 4096)
            } else {
                read_c_string(tb, ins[1], 4096)
            };
            state.globals.insert(name, value);
        }
        100 => {
            // NewXWindow (HyperCard 2.x Windoid): create a colour port for the
            // returned WindowPtr.  Bounds/title live in inArgs[5]/[6]; the
            // window-manager record fields are filled in as XCMDs ask for them.
            let bounds_ptr = ins[5];
            let global = if bounds_ptr != 0 {
                quickdraw::Rect::read(&mut tb.mem, bounds_ptr)
            } else {
                quickdraw::Rect::new(0, 0, 240, 320)
            };
            let title = if ins[6] != 0 {
                let len = usize::from(tb.mem.read_u8(ins[6]));
                ad_resource::macroman::decode(&tb.mem.read_bytes(ins[6].wrapping_add(1), len))
            } else {
                String::new()
            };
            if state.diag {
                eprintln!("[cb] NewXWindow bounds={global:?} title={title:?}");
            }
            // Window ports draw in local coordinates; the Window Manager's
            // global placement is applied when compositing windows.
            let local_h = global.height().clamp(1, i32::from(i16::MAX)) as i16;
            let local_w = global.width().clamp(1, i32::from(i16::MAX)) as i16;
            let local = quickdraw::Rect::new(0, 0, local_h, local_w);
            let out_ptr = block.wrapping_add(OFF_OUT_ARGS);
            tb.mem.write_u32(out_ptr, 0);
            let err = new_gworld(tb, state, &local, 8, 0, out_ptr);
            if err == 0 {
                let window = tb.mem.read_u32(out_ptr);
                outs[0] = window;
                tb.mem.write_u16(window.wrapping_add(0x74), 0);
                tb.mem.write_u16(window.wrapping_add(0x78), 1);
                tb.mem.write_u8(window.wrapping_add(0x6e), 0);
                state.windows.insert(
                    window,
                    WindowInfo {
                        global,
                        title,
                        owner_code: state.current_code.clone(),
                    },
                );
                tb.register_xwindow(window, global);
            } else {
                result = 1;
            }
        }
        101 => {
            // CloseXWindow
            let window = ins[0];
            state.windows.remove(&window);
            tb.unregister_xwindow(window);
            tb.mem.write_u16(window.wrapping_add(0x74), 0);
            tb.mem.write_u16(window.wrapping_add(0x78), 1);
            tb.mem.write_u8(window.wrapping_add(0x6e), 0);
        }
        27 => {
            // C string -> Pascal string (ParamToBool's parameter conversion
            // helper; same frame layout as xreqZeroToPas).
            let bytes = read_c_string(tb, ins[0], 255);
            write_pascal(tb, ins[1], &bytes);
        }
        28 => {
            // Scan a C string forward to its next line delimiter (CR or NUL),
            // storing the delimiter address back through the pointer-to-pointer
            // passed in inArgs[0]. ShowList and NewPalette split multi-line
            // parameters with this callback.
            let slot = ins[0];
            if slot != 0 {
                let mut cur = tb.mem.read_u32(slot);
                if cur != 0 {
                    for _ in 0..1_000_000 {
                        let byte = tb.mem.read_u8(cur);
                        if byte == 0 || byte == 13 {
                            break;
                        }
                        cur = cur.wrapping_add(1);
                    }
                    tb.mem.write_u32(slot, cur);
                }
            }
        }
        26 => {
            // xreqStringEqual(C string, C string)
            let a = read_c_string(tb, ins[0], 4096);
            let b = read_c_string(tb, ins[1], 4096);
            outs[0] = u32::from(a.eq_ignore_ascii_case(&b));
        }
        41 => {
            // Resolve a HyperCard path to an HFS path and fill the caller's
            // Pascal output buffer (inArgs[5]) for FSMakeFSSpec.  Additional
            // arguments are the vRefNum hint, file-type/creator filters and
            // a flag; the host volume is a single flat tree, so only the
            // path resolution and existence check are needed.
            let path = read_pascal(tb, ins[0]);
            let path_text = ad_resource::macroman::decode(&path);
            let out = ins[5];
            if let Some(host) = resolve_volume_path(state, &path_text) {
                if host.is_file() || host.is_dir() {
                    let mut rel = path_text.clone();
                    if let Some(first) = path_text.split(':').next() {
                        if first.eq_ignore_ascii_case(&state.volume_name) {
                            rel = path_text
                                .splitn(2, ':')
                                .nth(1)
                                .unwrap_or("")
                                .to_owned();
                        }
                    }
                    if out != 0 && !rel.is_empty() {
                        write_pascal(tb, out, rel.as_bytes());
                    }
                    result = 0;
                } else {
                    result = 1;
                }
            } else {
                result = 1;
            }
        }
        43 => {
            // xreqPointToStr variant taking a Point* (inArgs[0]) and a
            // destination Pascal string (inArgs[1]). The palette XCMDs call
            // this to store their window location as "left,top".
            let pt = ins[0];
            let v = tb.mem.read_u16(pt) as i16;
            let h = tb.mem.read_u16(pt.wrapping_add(2)) as i16;
            let text = format!("{h},{v}");
            write_pascal(tb, ins[1], text.as_bytes());
        }
        44 => {
            // xreqRectToStr(Rect*, dest Pascal): HyperTalk's left,top,right,bottom.
            let rect = ins[0];
            let top = tb.mem.read_u16(rect) as i16;
            let left = tb.mem.read_u16(rect.wrapping_add(2)) as i16;
            let bottom = tb.mem.read_u16(rect.wrapping_add(4)) as i16;
            let right = tb.mem.read_u16(rect.wrapping_add(6)) as i16;
            let text = format!("{left},{top},{right},{bottom}");
            write_pascal(tb, ins[1], text.as_bytes());
        }
        45 => {
            // xreqStrToPoint(Pascal string, Point*)
            let text = read_number_text(tb, ins[0]);
            let mut parts = text.split(',');
            let h = parts.next().unwrap_or("0").trim().parse::<i16>().unwrap_or(0);
            let v = parts.next().unwrap_or("0").trim().parse::<i16>().unwrap_or(0);
            tb.mem.write_u16(ins[1], v as u16);
            tb.mem.write_u16(ins[1].wrapping_add(2), h as u16);
        }
        46 => {
            // xreqStrToRect(Pascal string, Rect*).  ColorizeHC passes an
            // EvalExpr handle without converting it; accept both encodings.
            let text = read_number_text(tb, ins[0]);
            let mut values = [0i16; 4];
            for (slot, part) in values.iter_mut().zip(text.split(',')) {
                *slot = part.trim().parse::<i16>().unwrap_or(0);
            }
            let rect = ins[1];
            tb.mem.write_u16(rect, values[1] as u16); // top
            tb.mem.write_u16(rect.wrapping_add(2), values[0] as u16); // left
            tb.mem.write_u16(rect.wrapping_add(4), values[3] as u16); // bottom
            tb.mem.write_u16(rect.wrapping_add(6), values[2] as u16); // right
        }
        47 => {
            // xreqPointToStr(Point value, dest Pascal): HyperTalk's order is h,v.
            let h = (ins[0] & 0xFFFF) as i16;
            let v = (ins[0] >> 16) as i16;
            let text = format!("{h},{v}");
            write_pascal(tb, ins[1], text.as_bytes());
        }
        48 => {
            // xreqRectToStr(Rect*, dest Pascal): left,top,right,bottom.
            let rect = ins[0];
            let top = tb.mem.read_u16(rect) as i16;
            let left = tb.mem.read_u16(rect.wrapping_add(2)) as i16;
            let bottom = tb.mem.read_u16(rect.wrapping_add(4)) as i16;
            let right = tb.mem.read_u16(rect.wrapping_add(6)) as i16;
            let text = format!("{left},{top},{right},{bottom}");
            write_pascal(tb, ins[1], text.as_bytes());
        }
        _ => result = 2, // xresNotImp
    }

    if diag {
        eprintln!("[cb]   -> result {result} out={:?}", outs);
    }
    tb.mem
        .write_u16(block.wrapping_add(OFF_RESULT), result);
    for (i, value) in outs.iter().enumerate() {
        tb.mem
            .write_u32(block.wrapping_add(OFF_OUT_ARGS).wrapping_add(i as u32 * 4), *value);
    }
}

/// Evaluate HyperTalk's `item N of It` against the caller's `it` value.
fn eval_item_of_it(text: &str, value: &[u8]) -> Option<Vec<u8>> {
    let number = text.strip_prefix("item ")?.strip_suffix(" of it")?.trim();
    let index: usize = number.parse().ok()?;
    if index == 0 {
        return None;
    }
    let item = value.split(|&b| b == b',').nth(index - 1)?;
    let start = item
        .iter()
        .position(|b| !b.is_ascii_whitespace())
        .unwrap_or(item.len());
    let end = item
        .iter()
        .rposition(|b| !b.is_ascii_whitespace())
        .map_or(start, |i| i + 1);
    Some(item[start..end].to_vec())
}

fn read_c_string(tb: &mut Toolbox, ptr: u32, max: usize) -> Vec<u8> {
    let mut out = Vec::new();
    if ptr == 0 {
        return out;
    }
    for i in 0..max {
        let byte = tb.mem.read_u8(ptr.wrapping_add(i as u32));
        if byte == 0 {
            break;
        }
        out.push(byte);
    }
    out
}

/// Read a numeric argument that may be either a Pascal string or a C string.
/// Some XCMDs pass an EvalExpr handle straight to StrToRect/StrToPoint.
fn read_number_text(tb: &mut Toolbox, ptr: u32) -> String {
    if ptr == 0 {
        return String::new();
    }
    let first = tb.mem.read_u8(ptr);
    let bytes = if first.is_ascii_digit() || matches!(first, b'-' | b'+' | b' ' | b'.') {
        read_c_string(tb, ptr, 4096)
    } else {
        read_pascal(tb, ptr)
    };
    String::from_utf8_lossy(&bytes).into_owned()
}

fn read_pascal(tb: &mut Toolbox, ptr: u32) -> Vec<u8> {
    if ptr == 0 {
        return Vec::new();
    }
    let len = usize::from(tb.mem.read_u8(ptr));
    tb.mem.read_bytes(ptr.wrapping_add(1), len)
}

fn write_pascal(tb: &mut Toolbox, ptr: u32, bytes: &[u8]) {
    if ptr == 0 {
        return;
    }
    let len = bytes.len().min(255);
    tb.mem.write_u8(ptr, len as u8);
    tb.mem.write_bytes(ptr.wrapping_add(1), &bytes[..len]);
}

fn is_file_trap(trap: u16) -> bool {
    matches!(
        trap,
        0xA000 | 0xA001 | 0xA002 | 0xA003 | 0xA00A | 0xA00C | 0xA011 | 0xA014 | 0xA018 | 0xA044 | 0xA045
            | 0xA060 | 0xA200 | 0xA20A | 0xA260
            | 0xA007 | 0xA207 | 0xA407 | 0xA607
    )
}

fn handle_file_trap(
    tb: &mut Toolbox,
    state: &mut XcmdState,
    trap: u16,
    regs: &mut dyn Registers,
) {
    let pb = regs.addr(0);
    if state.diag {
        eprintln!("[file] trap {trap:#06x} pb={pb:#x}");
    }
    let result: i16 = match trap {
        0xA060 => fs_dispatch(tb, state, pb, regs.data(0) as u16),
        0xA260 => hfs_dispatch(tb, state, pb, regs.data(0) as u16),
        0xA000 | 0xA200 => open_param(tb, state, pb, false),
        0xA00A | 0xA20A => open_param(tb, state, pb, true),
        0xA007 | 0xA207 | 0xA407 | 0xA607 => get_vol_info(tb, state, pb),
        0xA001 => close_param(tb, state, pb),
        0xA002 => read_param(tb, state, pb),
        0xA003 => write_param(tb, state, pb),
        0xA00C => get_file_info_param(tb, state, pb),
        0xA011 => get_eof_param(tb, state, pb),
        0xA014 => get_vol_param(tb, state, pb),
        0xA018 => get_fpos_param(tb, state, pb),
        0xA044 => set_fpos_param(tb, state, pb),
        0xA045 => 0, // FlushFile: all reads are already from memory
        _ => -50,
    };
    if state.diag {
        eprintln!("[file]   -> {result}");
    }
    tb.mem.write_u16(pb.wrapping_add(16), result as u16);
    regs.set_data(0, result as u32);
}

fn read_pb_name(tb: &mut Toolbox, pb: u32) -> Option<String> {
    let ptr = tb.mem.read_u32(pb.wrapping_add(18));
    if ptr == 0 {
        return None;
    }
    let len = usize::from(tb.mem.read_u8(ptr));
    let bytes = tb.mem.read_bytes(ptr.wrapping_add(1), len);
    Some(ad_resource::macroman::decode(&bytes))
}

fn resolve_volume_path(state: &XcmdState, mac_path: &str) -> Option<PathBuf> {
    // Bare or relative names resolve against the Mac current directory first,
    // just as OpenResFile/OpenFile do on Mac OS.  Volume-prefixed HFS paths
    // ("Pyramids:Egypt Data:...") still resolve from the volume root.
    let first = mac_path.split(':').next().unwrap_or("");
    let volume_prefixed = first.eq_ignore_ascii_case(&state.volume_name);
    if !volume_prefixed {
        if let Some(dir) = state.working_dir.as_deref() {
            if let Some(found) = resolve_under_dir(dir, mac_path) {
                if found.is_file() {
                    return Some(found);
                }
            }
        }
    }
    resolve_volume_path_in(state.volume_root.as_deref()?, mac_path)
}

fn resolve_volume_path_in(root: &Path, mac_path: &str) -> Option<PathBuf> {
    let parts: Vec<&str> = mac_path.split(':').filter(|part| !part.is_empty()).collect();
    if parts.is_empty() {
        return None;
    }
    let resolve_parts = |parts: &[&str]| -> Option<PathBuf> {
        let mut path = root.to_path_buf();
        for part in parts {
            if *part == "." {
                continue;
            }
            if *part == ".." {
                return None;
            }
            let entries = std::fs::read_dir(&path).ok()?;
            let mut found = None;
            for entry in entries.flatten() {
                if entry
                    .file_name()
                    .to_string_lossy()
                    .eq_ignore_ascii_case(part)
                {
                    found = Some(entry.path());
                    break;
                }
            }
            path = found?;
        }
        path.is_file().then_some(path)
    };
    // HyperCard paths start with the volume name.  If the caller did not
    // know the label (or used a different one), also try treating the first
    // component as the volume and resolving the rest under the mount root.
    if let Some(found) = resolve_parts(&parts) {
        return Some(found);
    }
    if parts.len() > 1 {
        return resolve_parts(&parts[1..]);
    }
    None
}

/// Resolve a colon-separated name below a directory, allowing both files and
/// directories.  Used by the HFS catalogue calls and FSMakeFSSpec.
fn resolve_under_dir(start: &Path, mac_path: &str) -> Option<PathBuf> {
    let mut path = start.to_path_buf();
    let parts: Vec<&str> = mac_path.split(':').filter(|part| !part.is_empty()).collect();
    if parts.is_empty() {
        return None;
    }
    for (idx, part) in parts.iter().enumerate() {
        if *part == "." {
            continue;
        }
        if *part == ".." {
            return None;
        }
        let entries = std::fs::read_dir(&path).ok()?;
        let mut found = None;
        for entry in entries.flatten() {
            if entry
                .file_name()
                .to_string_lossy()
                .eq_ignore_ascii_case(part)
            {
                found = Some(entry.path());
                break;
            }
        }
        path = found?;
        let last = idx + 1 == parts.len();
        if !last && !path.is_dir() {
            return None;
        }
    }
    Some(path)
}

pub(crate) fn resolve_under_dir_public(start: &Path, mac_path: &str) -> Option<PathBuf> {
    resolve_under_dir(start, mac_path)
}

/// Virtual HFS directory IDs.  Root has ID 2 and its parent is ID 1; other
/// host directories are assigned stable IDs on demand so PBGetCatInfo and
/// FSMakeFSSpec can round-trip full paths through FSSpecs.
fn ensure_dir_id(state: &mut XcmdState, path: &Path) -> u32 {
    if let Some(id) = state.dir_ids.get(path) {
        return *id;
    }
    let root = state.volume_root.clone();
    if let Some(root) = root.as_ref() {
        if path == root {
            state.dir_ids.insert(path.to_path_buf(), 2);
            state.dir_paths.insert(2, path.to_path_buf());
            return 2;
        }
        if let Some(parent) = path.parent() {
            let parent_id = ensure_dir_id(state, parent);
            let id = state.next_dir_id;
            state.next_dir_id = state.next_dir_id.wrapping_add(1).max(3);
            state.dir_ids.insert(path.to_path_buf(), id);
            state.dir_paths.insert(id, path.to_path_buf());
            let _ = parent_id;
            return id;
        }
    }
    state.next_dir_id
}

fn dir_path_for_id(state: &XcmdState, id: u32) -> Option<PathBuf> {
    if id == 2 {
        return state.volume_root.clone();
    }
    state.dir_paths.get(&id).cloned()
}

fn parent_dir_id(state: &mut XcmdState, path: &Path) -> u32 {
    if let Some(root) = state.volume_root.clone() {
        if path == root {
            return 1;
        }
        if let Some(parent) = path.parent() {
            return ensure_dir_id(state, parent);
        }
    }
    2
}

fn open_file(state: &mut XcmdState, name: &str) -> Result<i16, i16> {
    let path = resolve_volume_path(state, name).ok_or(-43i16)?; // fnfErr
    let data = std::fs::read(&path).map_err(|_| -36i16)?; // ioErr
    let refnum = state.next_ref;
    state.next_ref = state.next_ref.wrapping_add(1).max(100);
    state.files.insert(refnum, OpenFile { data, pos: 0, path: Some(path) });
    Ok(refnum)
}

fn open_param(tb: &mut Toolbox, state: &mut XcmdState, pb: u32, _resource_fork: bool) -> i16 {
    let Some(name) = read_pb_name(tb, pb) else {
        return -50;
    };
    if state.diag {
        eprintln!("[file] open {name:?} -> {:?}", resolve_volume_path(state, &name));
    }
    match open_file(state, &name) {
        Ok(refnum) => {
            tb.mem.write_u16(pb.wrapping_add(24), refnum as u16);
            0
        }
        Err(err) => err,
    }
}

fn fs_dispatch(tb: &mut Toolbox, state: &mut XcmdState, pb: u32, selector: u16) -> i16 {
    if state.diag {
        eprintln!(
            "[file] FSDispatch selector {selector:#06x} name={:?}",
            read_pb_name(tb, pb)
        );
    }
    match selector {
        // PBHOpenDF / PBHOpenRF
        0x1A => open_param(tb, state, pb, false),
        // PBOpenWD: the handle is not needed; accepting it lets a caller that
        // resolves a directory keep going with the path it already has.
        0x0001 => 0,
        // PBMakeFSSpec: fill vRefNum/parID/name from the path's last component.
        0x001B => {
            let Some(name) = read_pb_name(tb, pb) else {
                return -50;
            };
            let short = name.rsplit(':').next().unwrap_or(&name);
            let out = tb.mem.read_u32(pb.wrapping_add(48)); // ioNamePtr for FSSpec? handled below
            let _ = out;
            let spec = tb.mem.read_u32(pb.wrapping_add(48));
            if spec == 0 {
                return 0;
            }
            let bytes = short.as_bytes();
            let n = bytes.len().min(255);
            tb.mem.write_u32(spec, 0);
            tb.mem.write_u32(spec.wrapping_add(4), 2);
            tb.mem.write_u8(spec.wrapping_add(8), n as u8);
            tb.mem.write_bytes(spec.wrapping_add(9), &bytes[..n]);
            0
        }
        _ => -50,
    }
}

/// `_HighLevelFSDispatch` (`$AA52`): selector in D0.W, arguments on stack,
/// result word left at the new SP.  QuickTime callers use selector 1
/// (`FSMakeFSSpec`).
fn highlevel_fs_dispatch(tb: &mut Toolbox, state: &mut XcmdState, regs: &mut dyn Registers) {
    let selector = (regs.data(0) & 0xFFFF) as u16;
    let sp = regs.sp();
    if state.diag {
        eprintln!("[file] HighLevelFSDispatch selector {selector:#06x} sp={sp:#x}");
    }
    match selector {
        0x0001 => {
            // FSMakeFSSpec(short vRefNum, long dirID, ConstStr255Param name,
            //               FSSpec *spec)
            // Stack at entry (first argument pushed first): spec pointer at
            // SP+0, name pointer at SP+4, dirID at SP+8, vRefNum word at
            // SP+12; arguments total 14 bytes.
            let spec = tb.mem.read_u32(sp);
            let name_ptr = tb.mem.read_u32(sp.wrapping_add(4));
            let _dir_id = tb.mem.read_u32(sp.wrapping_add(8));
            let _vref = tb.mem.read_u16(sp.wrapping_add(12)) as i16;
            let name_bytes = read_pascal(tb, name_ptr);
            let name = ad_resource::macroman::decode(&name_bytes);
            let result: i16 = if spec == 0 {
                -50
            } else {
                let root = state.volume_root.clone();
                let found = root.as_ref().and_then(|root| {
                    let mut rel = name.clone();
                    if let Some(first) = name.split(':').next() {
                        if first.eq_ignore_ascii_case(&state.volume_name) {
                            rel = name.splitn(2, ':').nth(1).unwrap_or(&name).to_owned();
                        }
                    }
                    if let Some(path) = resolve_under_dir(root, &rel) {
                        return Some((path, rel));
                    }
                    // Stacks sometimes carry the original CD volume label
                    // ("GW1:...") while the host volume is mounted under a
                    // different display name.  Try dropping that prefix.
                    if let Some((_, rest)) = name.split_once(':') {
                        if let Some(path) = resolve_under_dir(root, rest) {
                            return Some((path, rest.to_owned()));
                        }
                    }
                    None
                });
                if let Some((path, rel)) = found {
                    let rel_parts: Vec<&str> =
                        rel.split(':').filter(|p| !p.is_empty()).collect();
                    let final_name = rel_parts
                        .last()
                        .copied()
                        .or_else(|| path.file_name().and_then(|s| s.to_str()))
                        .unwrap_or("");
                    let par_id = parent_dir_id(state, &path);
                    for i in 0..70u32 {
                        tb.mem.write_u8(spec.wrapping_add(i), 0);
                    }
                    tb.mem.write_u16(spec, 1); // volume reference number
                    tb.mem.write_u32(spec.wrapping_add(2), par_id);
                    let bytes = final_name.as_bytes();
                    let n = bytes.len().min(63);
                    tb.mem.write_u8(spec.wrapping_add(6), n as u8);
                    tb.mem.write_bytes(spec.wrapping_add(7), &bytes[..n]);
                    0
                } else {
                    -43 // fnfErr
                }
            };
            let new_sp = sp.wrapping_add(14);
            regs.set_sp(new_sp);
            tb.mem.write_u16(new_sp, result as u16);
            if state.diag {
                eprintln!("[file]   FSMakeFSSpec {name:?} -> {result}");
            }
        }
        _ => {
            // Unknown HighLevelFSDispatch selector: nothing sensible to pop.
            if state.diag {
                eprintln!("[file] HighLevelFSDispatch selector {selector:#06x} not implemented");
            }
        }
    }
}

fn hfs_dispatch(tb: &mut Toolbox, state: &mut XcmdState, pb: u32, selector: u16) -> i16 {
    if state.diag {
        eprintln!(
            "[file] HFSDispatch selector {selector:#06x} name={:?}",
            read_pb_name(tb, pb)
        );
    }
    match selector {
        0x0001 => 0, // PBOpenWD
        0x0009 => {
            // PBGetCatInfo.  Supports lookup by name in a directory
            // (ioFDirIndex == 0) and lookup of a directory by ID
            // (ioFDirIndex == -1), which is how QuickTime Tools reconstructs
            // full paths by walking parent directory IDs.
            let index = tb.mem.read_u16(pb.wrapping_add(28)) as i16; // ioFDirIndex
            let dir_id = tb.mem.read_u32(pb.wrapping_add(48)); // ioDirID/ioDrDirID
            let name_ptr = tb.mem.read_u32(pb.wrapping_add(18));
            let mut dir = false;
            let mut found_path: Option<PathBuf> = None;
            if index < 0 {
                if let Some(path) = dir_path_for_id(state, dir_id) {
                    if path.is_dir() {
                        found_path = Some(path);
                        dir = true;
                    }
                }
            } else if index == 0 {
                let Some(name) = read_pb_name(tb, pb) else {
                    return -50;
                };
                let base = dir_path_for_id(state, dir_id).or_else(|| {
                    state.volume_root.clone().and_then(|root| {
                        // Treat dirID 1/0 as volume root as well.
                        if dir_id <= 2 {
                            Some(root)
                        } else {
                            None
                        }
                    })
                });
                if let Some(base) = base {
                    if let Some(path) = resolve_under_dir(&base, &name) {
                        dir = path.is_dir();
                        found_path = Some(path);
                    }
                }
            } else {
                // Enumeration (ioFDirIndex > 0): walk the host directory in
                // sorted order.
                if let Some(base) = dir_path_for_id(state, dir_id)
                    .or_else(|| state.volume_root.clone())
                {
                    if let Ok(entries) = std::fs::read_dir(&base) {
                        let mut items: Vec<PathBuf> = entries
                            .flatten()
                            .map(|e| e.path())
                            .collect();
                        items.sort();
                        if let Some(path) = items.get((index - 1) as usize) {
                            dir = path.is_dir();
                            found_path = Some(path.clone());
                        }
                    }
                }
            }
            let Some(path) = found_path else {
                return -43;
            };
            let name_out = read_pb_name(tb, pb).unwrap_or_default();
            let _ = name_out;
            // Write the canonical name into ioNamePtr when available.  For a
            // directory lookup this is how PBGetCatInfo fills in the next
            // path component during a parent walk.
            if name_ptr != 0 {
                let canonical = if dir_id == 2 && path == state.volume_root.clone().unwrap_or_default() {
                    state.volume_name.clone()
                } else {
                    path.file_name()
                        .map(|s| s.to_string_lossy().into_owned())
                        .unwrap_or_default()
                };
                let bytes = canonical.as_bytes();
                let n = bytes.len().min(255);
                tb.mem.write_u8(name_ptr, n as u8);
                tb.mem
                    .write_bytes(name_ptr.wrapping_add(1), &bytes[..n]);
            }
            let id = if dir {
                ensure_dir_id(state, &path)
            } else {
                parent_dir_id(state, &path)
            };
            let par = parent_dir_id(state, &path);
            tb.mem.write_u8(pb.wrapping_add(30), if dir { 0x10 } else { 0 });
            tb.mem.write_u32(pb.wrapping_add(48), id);
            tb.mem.write_u32(pb.wrapping_add(100), par);
            0
        }
        _ => -50,
    }
}

fn close_param(tb: &mut Toolbox, state: &mut XcmdState, pb: u32) -> i16 {
    let refnum = tb.mem.read_u16(pb.wrapping_add(24)) as i16;
    if state.files.remove(&refnum).is_some() {
        0
    } else {
        -50
    }
}

fn read_param(tb: &mut Toolbox, state: &mut XcmdState, pb: u32) -> i16 {
    let refnum = tb.mem.read_u16(pb.wrapping_add(24)) as i16;
    let buffer = tb.mem.read_u32(pb.wrapping_add(32));
    let requested = tb.mem.read_u32(pb.wrapping_add(36)) as usize;
    let Some(file) = state.files.get_mut(&refnum) else {
        return -50;
    };
    let available = file.data.len().saturating_sub(file.pos);
    let count = requested.min(available);
    if state.diag {
        eprintln!("[file] read ref {refnum} pos {} req {requested} -> {count}", file.pos);
    }
    let slice = &file.data[file.pos..file.pos + count];
    tb.mem.write_bytes(buffer, slice);
    file.pos += count;
    tb.mem.write_u32(pb.wrapping_add(40), count as u32);
    if count == 0 && requested > 0 {
        -39 // eofErr
    } else {
        0
    }
}

fn write_param(_tb: &mut Toolbox, _state: &mut XcmdState, _pb: u32) -> i16 {
    -36 // ioErr: the Mac volume is read-only
}

fn get_eof_param(tb: &mut Toolbox, state: &mut XcmdState, pb: u32) -> i16 {
    let refnum = tb.mem.read_u16(pb.wrapping_add(24)) as i16;
    let Some(file) = state.files.get(&refnum) else {
        return -50;
    };
    let len = file.data.len() as u32;
    if state.diag {
        eprintln!("[file] geteof ref {refnum} -> {len}");
    }
    tb.mem.write_u32(pb.wrapping_add(28), len);
    0
}

fn get_fpos_param(tb: &mut Toolbox, state: &mut XcmdState, pb: u32) -> i16 {
    let refnum = tb.mem.read_u16(pb.wrapping_add(24)) as i16;
    let Some(file) = state.files.get(&refnum) else {
        return -50;
    };
    let pos = file.pos as u32;
    tb.mem.write_u32(pb.wrapping_add(46), pos);
    0
}

fn set_fpos_param(tb: &mut Toolbox, state: &mut XcmdState, pb: u32) -> i16 {
    let refnum = tb.mem.read_u16(pb.wrapping_add(24)) as i16;
    let mode = tb.mem.read_u16(pb.wrapping_add(44));
    let offset = tb.mem.read_u32(pb.wrapping_add(46)) as i32;
    let Some(file) = state.files.get_mut(&refnum) else {
        return -50;
    };
    if state.diag {
        eprintln!("[file] setfpos ref {refnum} mode {mode:#x} off {offset}");
    }
    let new_pos = match mode & 0x0003 {
        0 => file.pos as i64 + i64::from(offset),       // fsAtMark
        1 => i64::from(offset),                          // fsFromStart
        2 => file.data.len() as i64 + i64::from(offset), // fsFromLEOF
        3 => file.pos as i64 + i64::from(offset),        // fsFromMark
        _ => return -50,
    };
    if new_pos < 0 || new_pos > file.data.len() as i64 {
        return -39;
    }
    file.pos = new_pos as usize;
    0
}

fn card_bounds(state: &XcmdState) -> quickdraw::Rect {
    let height = i16::try_from(state.card_height).unwrap_or(i16::MAX);
    let width = i16::try_from(state.card_width).unwrap_or(i16::MAX);
    quickdraw::Rect::new(0, 0, height, width)
}

fn qdoffscreen(tb: &mut Toolbox, state: &mut XcmdState, regs: &mut dyn Registers) {
    let selector = (regs.data(0) & 0xFFFF) as u16;
    let sp = regs.sp();
    let arg = |mem: &mut ad_memory::Memory, n: u32| mem.read_u32(sp.wrapping_add(n));
    match selector {
        0x0000 => {
            // NewGWorld(offscreenGWorld*, depth, bounds*, cTable, aGDevice, flags)
            let flags = arg(&mut tb.mem, 0);
            let a_device = arg(&mut tb.mem, 4);
            let c_table = arg(&mut tb.mem, 8);
            let bounds_ptr = arg(&mut tb.mem, 12);
            let depth = tb.mem.read_u16(sp.wrapping_add(16)) as i16;
            let out_ptr = arg(&mut tb.mem, 18);
            let _ = (flags, a_device);
            let bounds = if bounds_ptr != 0 {
                quickdraw::Rect::read(&mut tb.mem, bounds_ptr)
            } else {
                card_bounds(state)
            };
            let err = new_gworld(tb, state, &bounds, depth.max(8), c_table, out_ptr);
            let new_sp = sp.wrapping_add(22);
            tb.mem.write_u16(new_sp, err as u16);
            regs.set_sp(new_sp);
        }
        0x0001 => {
            // LockPixels(pm) -> BOOLEAN
            let new_sp = sp.wrapping_add(4);
            tb.mem.write_u16(new_sp, 0x0100);
            regs.set_sp(new_sp);
        }
        0x0002 => regs.set_sp(sp.wrapping_add(4)), // UnlockPixels
        0x0004 => {
            // DisposeGWorld(port)
            let port_ptr = arg(&mut tb.mem, 0);
            if let Some(info) = state.gworlds.remove(&port_ptr) {
                if tb.cur_port == info.port {
                    let screen = tb.screen.port;
                    tb.set_port(screen);
                }
                tb.mem.dispose_ptr(info.pixels);
                tb.mem.dispose_handle(info.pixmap);
                tb.mem.dispose_handle(info.device);
                if info.owns_color_table {
                    tb.mem.dispose_handle(info.color_table);
                }
                tb.mem.dispose_ptr(info.port);
            }
            regs.set_sp(sp.wrapping_add(4));
        }
        0x0005 => {
            // GetGWorld(CGrafPtr *port, GDHandle *gdh)
            let gdh_out = arg(&mut tb.mem, 0);
            let port_out = arg(&mut tb.mem, 4);
            if port_out != 0 {
                tb.mem.write_u32(port_out, tb.cur_port);
            }
            if gdh_out != 0 {
                let gd = tb.mem.read_u32(ad_memory::globals::THE_GDEVICE);
                tb.mem.write_u32(gdh_out, if gd != 0 { gd } else { tb.screen.device });
            }
            regs.set_sp(sp.wrapping_add(8));
        }
        0x0006 => {
            // SetGWorld(port, gdh).  Trap arguments are pushed left-to-right:
            // the last-pushed (gdh) is at SP+0, the first (port) at SP+4.
            let gdh = arg(&mut tb.mem, 0);
            let port_ptr = arg(&mut tb.mem, 4);
            if port_ptr != 0 {
                tb.set_port(port_ptr);
            }
            if gdh != 0 {
                tb.mem.write_u32(ad_memory::globals::THE_GDEVICE, gdh);
            }
            regs.set_sp(sp.wrapping_add(8));
        }
        0x0007 | 0x0008 | 0x0009 | 0x000A | 0x000B | 0x000C => {
            // CTabChanged, PixPatChanged, PortChanged, GDeviceChanged,
            // AllowPurgePixels, NoPurgePixels
            regs.set_sp(sp.wrapping_add(4));
        }
        0x000D => {
            // GetPixelsState(pm) -> GWorldFlags
            let new_sp = sp.wrapping_add(4);
            tb.mem.write_u32(new_sp, 0);
            regs.set_sp(new_sp);
        }
        0x000E => regs.set_sp(sp.wrapping_add(8)), // SetPixelsState
        0x000F => {
            // GetPixBaseAddr(pm) -> Ptr
            let pm = arg(&mut tb.mem, 0);
            let base = tb
                .mem
                .deref_handle(pm)
                .map(|p| tb.mem.read_u32(p))
                .unwrap_or(0);
            let new_sp = sp.wrapping_add(4);
            tb.mem.write_u32(new_sp, base);
            regs.set_sp(new_sp);
        }
        0x0012 => {
            // GetGWorldDevice(port) -> GDHandle
            let port_ptr = arg(&mut tb.mem, 0);
            let gd = state
                .gworlds
                .get(&port_ptr)
                .map(|info| info.device)
                .unwrap_or(tb.screen.device);
            let new_sp = sp.wrapping_add(4);
            tb.mem.write_u32(new_sp, gd);
            regs.set_sp(new_sp);
        }
        0x0016 => {
            // PixMap32Bit(pm) -> Boolean
            let new_sp = sp.wrapping_add(4);
            tb.mem.write_u16(new_sp, 0);
            regs.set_sp(new_sp);
        }
        0x0017 => {
            // GetGWorldPixMap(port) -> PixMapHandle
            let port_ptr = arg(&mut tb.mem, 0);
            let pm = if port_ptr == 0 {
                0
            } else {
                tb.mem.read_u32(port_ptr.wrapping_add(port::port::PORT_BITS))
            };
            let new_sp = sp.wrapping_add(4);
            tb.mem.write_u32(new_sp, pm);
            regs.set_sp(new_sp);
        }
        0x0018 => {
            // GetPixRowBytes(pm) -> long
            let pm = arg(&mut tb.mem, 0);
            let row = tb
                .mem
                .deref_handle(pm)
                .map(|p| u32::from(tb.mem.read_u16(p.wrapping_add(port::pixmap::ROW_BYTES)) & 0x3FFF))
                .unwrap_or(0);
            let new_sp = sp.wrapping_add(4);
            tb.mem.write_u32(new_sp, row);
            regs.set_sp(new_sp);
        }
        0x0003 => {
            // UpdateGWorld: the same arguments as NewGWorld.  Reuse the old
            // world's port by allocating a fresh one and writing its pointer.
            let a_device = arg(&mut tb.mem, 4);
            let c_table = arg(&mut tb.mem, 8);
            let bounds_ptr = arg(&mut tb.mem, 12);
            let _ = a_device;
            let depth = tb.mem.read_u16(sp.wrapping_add(16)) as i16;
            let out_ptr = arg(&mut tb.mem, 18);
            let bounds = if bounds_ptr != 0 {
                quickdraw::Rect::read(&mut tb.mem, bounds_ptr)
            } else {
                card_bounds(state)
            };
            if out_ptr != 0 {
                let old = tb.mem.read_u32(out_ptr);
                if let Some(info) = state.gworlds.remove(&old) {
                    if tb.cur_port == info.port {
                        let screen = tb.screen.port;
                        tb.set_port(screen);
                    }
                    tb.mem.dispose_ptr(info.pixels);
                    tb.mem.dispose_handle(info.pixmap);
                    tb.mem.dispose_handle(info.device);
                    if info.owns_color_table {
                        tb.mem.dispose_handle(info.color_table);
                    }
                    tb.mem.dispose_ptr(info.port);
                }
            }
            let err = new_gworld(tb, state, &bounds, depth.max(8), c_table, out_ptr);
            let new_sp = sp.wrapping_add(22);
            tb.mem.write_u32(new_sp, err as u32);
            regs.set_sp(new_sp);
        }
        _ => {
            if state.diag {
                eprintln!("[qd] QDOffscreen selector {selector:#06x} not implemented");
            }
            // Pop the argument bytes from the high word so the caller stays sane.
            let bytes = (regs.data(0) >> 16) as u32;
            regs.set_sp(sp.wrapping_add(bytes));
        }
    }
}

fn new_gworld(
    tb: &mut Toolbox,
    state: &mut XcmdState,
    bounds: &quickdraw::Rect,
    depth: i16,
    c_table: u32,
    out_ptr: u32,
) -> i16 {
    let width = bounds.width().max(1) as u32;
    let height = bounds.height().max(1) as u32;
    let bytes_per_pixel = match depth {
        1 => 0, // handled by bit packing below
        2 => 0,
        4 => 0,
        8 => 1,
        _ => 1,
    };
    let pixels = if depth == 8 || depth > 8 {
        tb.mem.new_ptr(width.saturating_mul(height).saturating_mul(bytes_per_pixel), true)
    } else {
        // 1/2/4-bit: allocate one byte per row, enough for the current PICT
        // decoder's requirements.
        tb.mem.new_ptr(width.saturating_mul(height), true)
    };
    if pixels == 0 {
        return -108;
    }
    let pm = tb.mem.new_handle(port::pixmap::SIZE, true);
    if pm == 0 {
        tb.mem.dispose_ptr(pixels);
        return -108;
    }
    let pmp = tb.mem.deref_handle(pm).unwrap_or(0);
    tb.mem.write_u32(pmp.wrapping_add(port::pixmap::BASE_ADDR), pixels);
    let row_bytes = if depth >= 8 { width } else { (width + 7) / 8 };
    tb.mem.write_u16(
        pmp.wrapping_add(port::pixmap::ROW_BYTES),
        (row_bytes as u16) | 0x8000,
    );
    bounds.write(&mut tb.mem, pmp.wrapping_add(port::pixmap::BOUNDS));
    tb.mem.write_u16(pmp.wrapping_add(port::pixmap::PM_VERSION), 0);
    tb.mem.write_u16(pmp.wrapping_add(port::pixmap::PACK_TYPE), 0);
    tb.mem.write_u32(pmp.wrapping_add(port::pixmap::H_RES), 72 << 16);
    tb.mem.write_u32(pmp.wrapping_add(port::pixmap::V_RES), 72 << 16);
    tb.mem.write_u16(pmp.wrapping_add(port::pixmap::PIXEL_TYPE), 0);
    tb.mem.write_u16(pmp.wrapping_add(port::pixmap::PIXEL_SIZE), depth.max(8) as u16);
    tb.mem.write_u16(pmp.wrapping_add(port::pixmap::CMP_COUNT), 1);
    tb.mem.write_u16(pmp.wrapping_add(port::pixmap::CMP_SIZE), depth.max(8) as u16);

    let (ct, owns) = if c_table != 0 {
        (c_table, false)
    } else {
        let src = tb.screen.color_table;
        let size = tb.mem.handle_size(src).unwrap_or(0);
        let ct = tb.mem.new_handle(size.max(8), true);
        if let (Some(src_data), Some(dst_data)) = (tb.mem.deref_handle(src), tb.mem.deref_handle(ct)) {
            let bytes = tb.mem.read_bytes(src_data, size as usize);
            tb.mem.write_bytes(dst_data, &bytes);
        }
        (ct, true)
    };
    tb.mem.write_u32(pmp.wrapping_add(port::pixmap::PM_TABLE), ct);

    let gd = tb.mem.new_handle(port::gdevice::SIZE, true);
    let gdp = tb.mem.deref_handle(gd).unwrap_or(0);
    tb.mem.write_u16(gdp.wrapping_add(port::gdevice::GD_TYPE), 2);
    tb.mem.write_u16(gdp.wrapping_add(port::gdevice::GD_RES_PREF), 4);
    tb.mem.write_u16(
        gdp.wrapping_add(port::gdevice::GD_FLAGS),
        port::gd_flags::ACTIVE | port::gd_flags::CLUT_TYPE,
    );
    tb.mem.write_u32(gdp.wrapping_add(port::gdevice::GD_PMAP), pm);
    bounds.write(&mut tb.mem, gdp.wrapping_add(port::gdevice::GD_RECT));
    tb.mem.write_u32(gdp.wrapping_add(port::gdevice::GD_MODE), 0);

    let port_ptr = tb.mem.new_ptr(port::port::SIZE.max(256), true);
    if port_ptr == 0 {
        tb.mem.dispose_handle(pm);
        tb.mem.dispose_handle(gd);
        if owns {
            tb.mem.dispose_handle(ct);
        }
        tb.mem.dispose_ptr(pixels);
        return -108;
    }
    // Initialise a colour port with this world's bounds.
    for i in 0..port::port::SIZE {
        tb.mem.write_u8(port_ptr.wrapping_add(i), 0);
    }
    tb
        .mem
        .write_u32(port_ptr.wrapping_add(port::port::PORT_BITS), pm);
    tb.mem.write_u16(port_ptr.wrapping_add(6), 0xC000);
    bounds.write(&mut tb.mem, port_ptr.wrapping_add(port::port::PORT_RECT));
    let vis = quickdraw::QuickDraw::full_screen_region(&mut tb.mem);
    let clip = quickdraw::QuickDraw::full_screen_region(&mut tb.mem);
    tb
        .mem
        .write_u32(port_ptr.wrapping_add(port::port::VIS_RGN), vis);
    tb
        .mem
        .write_u32(port_ptr.wrapping_add(port::port::CLIP_RGN), clip);
    tb.mem.write_u16(port_ptr.wrapping_add(port::port::PN_SIZE), 1);
    tb.mem.write_u16(port_ptr.wrapping_add(port::port::PN_SIZE + 2), 1);
    tb.mem.write_u16(port_ptr.wrapping_add(port::port::PN_MODE), 8);
    tb.mem.write_u16(port_ptr.wrapping_add(port::port::PN_VIS), 0);
    tb.mem.write_u16(port_ptr.wrapping_add(port::port::TX_FONT), 0);
    tb.mem.write_u16(port_ptr.wrapping_add(port::port::TX_MODE), 0);
    tb.mem.write_u16(port_ptr.wrapping_add(port::port::TX_SIZE), 12);
    tb.mem.write_u32(port_ptr.wrapping_add(port::port::FG_COLOR), 33);
    tb.mem.write_u32(port_ptr.wrapping_add(port::port::BK_COLOR), 30);
    tb.mem.write_u32(port_ptr.wrapping_add(port::port::GRAF_PROCS), 0);

    if out_ptr != 0 {
        tb.mem.write_u32(out_ptr, port_ptr);
    }
    state.gworlds.insert(
        port_ptr,
        GWorldInfo {
            port: port_ptr,
            pixmap: pm,
            device: gd,
            pixels,
            color_table: ct,
            owns_color_table: owns,
        },
    );
    0
}

/// `_OpenResFile(fileName: Str255): INTEGER` with host-side resource-fork lookup.
///
/// The Resource Manager in `ad-toolbox` is path-agnostic, so the XCMD host
/// resolves the Mac path against its mounted volume, finds the file's resource
/// fork among the usual sidecar conventions, parses it with `ad-resource`, and
/// hands the store to the Toolbox as a new current resource file.
fn open_res_file(tb: &mut Toolbox, state: &XcmdState, regs: &mut dyn Registers) {
    let sp = regs.sp();
    let name_ptr = tb.mem.read_u32(sp);
    let name_bytes = read_pascal(tb, name_ptr);
    let name = ad_resource::macroman::decode(&name_bytes);
    let mut refnum: i16 = -1;
    if let Some(path) = resolve_volume_path(state, &name) {
        if let Some(fork_bytes) = read_resource_fork(&path, state) {
            if let Ok(fork) = ResourceFork::parse(&fork_bytes) {
                let stored: Vec<StoredResource> = fork
                    .all()
                    .iter()
                    .map(|r| StoredResource {
                        res_type: r.res_type,
                        id: r.id,
                        name: r.name.clone(),
                        name_bytes: r.name_bytes.map(<[u8]>::to_vec),
                        attrs: r.attrs,
                        data: r.data.to_vec(),
                    })
                    .collect();
                refnum = tb.open_resource_store(ResourceStore::new(stored));
            }
        }
    }
    if state.diag {
        eprintln!(
            "[res] OpenResFile {name:?} path={:?} -> {refnum}",
            resolve_volume_path(state, &name)
        );
    }
    let new_sp = sp.wrapping_add(4);
    tb.mem.write_u16(new_sp, refnum as u16);
    regs.set_sp(new_sp);
    regs.set_data(0, 0);
    tb.mem.write_u16(
        ad_memory::globals::RES_ERR,
        if refnum >= 0 { 0 } else { (-192i16) as u16 },
    );
}

/// `_OpenRFPerm(fileName: Str255; vRefNum: Integer; permission: SignedByte): Integer`
/// with the same host-side sidecar lookup as `OpenResFile`.
fn open_rf_perm(tb: &mut Toolbox, state: &XcmdState, regs: &mut dyn Registers) {
    let sp = regs.sp();
    // Stack: permission byte (2-byte slot), vRefNum word, fileName ptr long,
    // result word.
    let _permission = tb.mem.read_u16(sp);
    let _vref = tb.mem.read_u16(sp.wrapping_add(2));
    let name_ptr = tb.mem.read_u32(sp.wrapping_add(4));
    let name_bytes = read_pascal(tb, name_ptr);
    let name = ad_resource::macroman::decode(&name_bytes);
    let mut refnum: i16 = -1;
    let mut res_err: i16 = -43;
    if let Some(path) = resolve_volume_path(state, &name) {
        if let Some(fork_bytes) = read_resource_fork(&path, state) {
            if let Ok(fork) = ResourceFork::parse(&fork_bytes) {
                let stored: Vec<StoredResource> = fork
                    .all()
                    .iter()
                    .map(|r| StoredResource {
                        res_type: r.res_type,
                        id: r.id,
                        name: r.name.clone(),
                        name_bytes: r.name_bytes.map(<[u8]>::to_vec),
                        attrs: r.attrs,
                        data: r.data.to_vec(),
                    })
                    .collect();
                refnum = tb.open_resource_store(ResourceStore::new(stored));
                res_err = 0;
            } else {
                res_err = -192; // mapReadErr
            }
        }
    }
    if state.diag {
        eprintln!(
            "[res] OpenRFPerm {name:?} path={:?} -> {refnum}",
            resolve_volume_path(state, &name)
        );
    }
    let result_slot = sp.wrapping_add(8);
    tb.mem.write_u16(result_slot, refnum as u16);
    regs.set_sp(result_slot);
    regs.set_data(0, 0);
    tb.mem.write_u16(ad_memory::globals::RES_ERR, res_err as u16);
}

fn parse_appledouble_resource(bytes: &[u8]) -> Option<Vec<u8>> {
    if bytes.len() < 26 {
        return None;
    }
    let magic = u32::from_be_bytes(bytes[0..4].try_into().ok()?);
    if magic != 0x0005_1600 && magic != 0x0005_1607 {
        return None;
    }
    let count = u16::from_be_bytes(bytes[24..26].try_into().ok()?) as usize;
    for i in 0..count {
        let at = 26usize.checked_add(i.checked_mul(12)?)?;
        if at.checked_add(12)? > bytes.len() {
            break;
        }
        let id = u32::from_be_bytes(bytes[at..at + 4].try_into().ok()?);
        let offset = u32::from_be_bytes(bytes[at + 4..at + 8].try_into().ok()?) as usize;
        let length = u32::from_be_bytes(bytes[at + 8..at + 12].try_into().ok()?) as usize;
        if id == 2 && offset.checked_add(length)? <= bytes.len() {
            return Some(bytes[offset..offset + length].to_vec());
        }
    }
    None
}

fn read_resource_fork_for(path: &Path) -> Option<Vec<u8>> {
    let dir = path.parent()?;
    let name = path.file_name()?.to_string_lossy().into_owned();
    let stem = path
        .file_stem()
        .map(|s| s.to_string_lossy().into_owned())
        .unwrap_or_else(|| name.clone());
    // AppleDouble `. _name` and `.AppleDouble/name` first.
    for candidate in [
        dir.join(format!("._{name}")),
        dir.join(".AppleDouble").join(&name),
    ] {
        if let Ok(bytes) = std::fs::read(&candidate) {
            if let Some(fork) = parse_appledouble_resource(&bytes) {
                return Some(fork);
            }
        }
    }
    // Raw fork sidecars: SheepShaver's `.rsrc/name` and `stem.rsrc`.
    for candidate in [
        dir.join(".rsrc").join(&name),
        dir.join(format!("{stem}.rsrc")),
        path.join("..namedfork").join("rsrc"),
        path.join("rsrc"),
    ] {
        if candidate.is_file() {
            if let Ok(bytes) = std::fs::read(&candidate) {
                if !bytes.is_empty() {
                    return Some(bytes);
                }
            }
        }
    }
    None
}

/// Resource forks beside the file first, then the backing image of a
/// Linux-mounted HFS volume (whose kernel driver exposes only data forks).
fn read_resource_fork(path: &Path, state: &XcmdState) -> Option<Vec<u8>> {
    read_resource_fork_from(path, state.mounted_hfs.as_ref())
}

pub(crate) fn read_resource_fork_from(
    path: &Path,
    mounted_hfs: Option<&MountedHfs>,
) -> Option<Vec<u8>> {
    read_resource_fork_for(path).or_else(|| {
        mounted_hfs.and_then(|mounted| mounted.read_resource_fork(path))
    })
}

/// `_GetVolInfo` / `_HGetVInfo` subset: enough of `VolumeParam` for
/// XDiskSpace and volume-name walkers.  The host volume is exposed as one
/// volume with a stable 1 GiB / 512 MiB free geometry.



/// Read Finder type/creator from the `.finf` sidecar used by extracted Mac
/// volumes.  The sidecar is `<dir>/.finf/<name>` with `type(4) creator(4)
/// flags(2) ...`.
fn read_finf_sidecar(path: &Path) -> Option<(u32, u32, u16)> {
    let parent = path.parent()?;
    let name = path.file_name()?;
    let finf = parent.join(".finf").join(name);
    let bytes = std::fs::read(finf).ok()?;
    if bytes.len() < 10 {
        return None;
    }
    let ty = u32::from_be_bytes(bytes[0..4].try_into().ok()?);
    let creator = u32::from_be_bytes(bytes[4..8].try_into().ok()?);
    let flags = u16::from_be_bytes(bytes[8..10].try_into().ok()?);
    Some((ty, creator, flags))
}

fn infer_finder_type(path: &Path, state: &XcmdState, rsrc_len: u32) -> (u32, u32, u16) {
    if rsrc_len != 0 {
        if let Some(fork_bytes) = read_resource_fork(path, state) {
            if let Ok(fork) = ResourceFork::parse(&fork_bytes) {
                let types: std::collections::BTreeSet<[u8; 4]> =
                    fork.all().iter().map(|r| r.res_type).collect();
                if types.contains(b"VWCR")
                    || types.contains(b"VWSC")
                    || types.contains(b"VWCF")
                    || types.contains(b"VWCI")
                {
                    return (u32::from_be_bytes(*b"VWMD"), u32::from_be_bytes(*b"MMDR"), 0);
                }
                if types.contains(b"STAK") {
                    return (u32::from_be_bytes(*b"STAK"), u32::from_be_bytes(*b"WILD"), 0);
                }
            }
        }
    }
    (0, 0, 0)
}

/// PBGetFInfo / GetFileInfo: fill the FileParam for a file in the mounted volume.
fn get_file_info_param(tb: &mut Toolbox, state: &XcmdState, pb: u32) -> i16 {
    let fref = tb.mem.read_u16(pb.wrapping_add(24)) as i16;
    let name = read_pb_name(tb, pb);
    let dir_index = tb.mem.read_u16(pb.wrapping_add(28)) as i16;
    let path = name
        .as_deref()
        .and_then(|n| {
            if n.is_empty() {
                None
            } else {
                resolve_volume_path(state, n)
            }
        })
        .or_else(|| {
            // Lookup by fRefNum is only meaningful for a file this XCMD opened.
            if fref > 0 {
                state
                    .files
                    .get(&fref)
                    .and_then(|f| f.path.clone())
            } else {
                None
            }
        });
    if state.diag {
        eprintln!(
            "[file] GetFileInfo name={:?} fref={fref} dirIndex={dir_index} -> {:?}",
            name, path
        );
    }
    let Some(path) = path.filter(|p| p.is_file()) else {
        return -43; // fnfErr
    };
    let len = std::fs::metadata(&path)
        .map(|m| m.len().min(u64::from(u32::MAX)) as u32)
        .unwrap_or(0);
    let rsrc_len = read_resource_fork(&path, state)
        .map(|b| b.len().min(u32::MAX as usize) as u32)
        .unwrap_or(0);
    // Finder type/creator: extracted volumes keep Finder info in a `.finf`
    // sidecar next to the data/resource forks (same convention as the stack
    // extractor).  Fall back to a few resource-fork-derived signatures when
    // the sidecar is absent so Director/VideoWorks movies and HyperCard
    // stacks still present the right file type to XCMDs.
    let finf = read_finf_sidecar(&path);
    let (ftype, creator, fflags) = match finf {
        Some((t, c, f)) => (t, c, f),
        None => infer_finder_type(&path, state, rsrc_len),
    };
    // FileParam layout from Inside Macintosh: Files.
    tb.mem.write_u16(pb.wrapping_add(24), fref.max(0) as u16); // ioFRefNum
    tb.mem.write_u8(pb.wrapping_add(26), 0); // ioFVersNum
    tb.mem.write_u8(pb.wrapping_add(27), 0); // filler
    tb.mem.write_u8(pb.wrapping_add(30), 0); // ioFlAttrib: regular file
    tb.mem.write_u8(pb.wrapping_add(31), 0); // ioFlVersNum
    tb.mem.write_u32(pb.wrapping_add(32), ftype); // fdType
    tb.mem.write_u32(pb.wrapping_add(36), creator); // fdCreator
    tb.mem.write_u16(pb.wrapping_add(40), fflags); // fdFlags
    tb.mem.write_u32(pb.wrapping_add(42), 0); // fdLocation
    tb.mem.write_u16(pb.wrapping_add(46), 0); // fdFldr
    let fname = path
        .file_name()
        .map(|s| s.to_string_lossy().into_owned())
        .unwrap_or_default();
    let mut hash: u32 = 2166136261;
    for b in fname.as_bytes() {
        hash ^= u32::from(*b);
        hash = hash.wrapping_mul(16777619);
    }
    tb.mem.write_u32(pb.wrapping_add(48), hash.max(1)); // ioFlNum
    tb.mem.write_u16(pb.wrapping_add(52), 0); // ioFlStBlk
    tb.mem.write_u32(pb.wrapping_add(54), len); // ioFlLgLen
    tb.mem.write_u32(pb.wrapping_add(58), len); // ioFlPyLen
    tb.mem.write_u16(pb.wrapping_add(62), 0); // ioFlRStBlk
    tb.mem.write_u32(pb.wrapping_add(64), rsrc_len); // ioFlRLgLen
    tb.mem.write_u32(pb.wrapping_add(68), rsrc_len); // ioFlRPyLen
    tb.mem.write_u32(pb.wrapping_add(72), 0); // ioFlCrDat
    tb.mem.write_u32(pb.wrapping_add(76), 0); // ioFlMdDat
    0
}

/// PBGetVol / GetVol: report the default volume's name and reference number.
fn get_vol_param(tb: &mut Toolbox, state: &XcmdState, pb: u32) -> i16 {
    let name = if state.volume_name.is_empty() {
        state
            .volume_root
            .as_ref()
            .and_then(|p| p.file_name())
            .map(|s| s.to_string_lossy().into_owned())
            .unwrap_or_else(|| "ZacOS".to_owned())
    } else {
        state.volume_name.clone()
    };
    let name_ptr = tb.mem.read_u32(pb.wrapping_add(18));
    if name_ptr != 0 {
        let bytes = name.as_bytes();
        let n = bytes.len().min(255);
        tb.mem.write_u8(name_ptr, n as u8);
        tb.mem.write_bytes(name_ptr.wrapping_add(1), &bytes[..n]);
    }
    tb.mem.write_u16(pb.wrapping_add(22), 1); // default volume reference number
    0
}

fn get_vol_info(tb: &mut Toolbox, state: &XcmdState, pb: u32) -> i16 {
    let index = tb.mem.read_u16(pb.wrapping_add(28)) as i16;
    if index > 1 {
        return -35; // nsvErr: no such volume
    }
    let name_ptr = tb.mem.read_u32(pb.wrapping_add(18));
    if name_ptr != 0 {
        let name = if state.volume_name.is_empty() {
            state
                .volume_root
                .as_ref()
                .and_then(|p| p.file_name())
                .map(|s| s.to_string_lossy().into_owned())
                .unwrap_or_else(|| "ZacOS".to_owned())
        } else {
            state.volume_name.clone()
        };
        let bytes = name.as_bytes();
        let n = bytes.len().min(255);
        tb.mem.write_u8(name_ptr, n as u8);
        tb.mem.write_bytes(name_ptr.wrapping_add(1), &bytes[..n]);
    }
    // VolumeParam / HVolumeParam share these offsets.
    let block_size: u32 = 32768;
    let total_blocks: u16 = 32768; // 1 GiB
    let free_blocks: u16 = 16384; // 512 MiB
    tb.mem.write_u16(pb.wrapping_add(22), 1); // ioVRefNum
    tb.mem.write_u16(pb.wrapping_add(28), 1); // ioVolIndex
    tb.mem.write_u32(pb.wrapping_add(30), 0); // ioVCrDate
    tb.mem.write_u32(pb.wrapping_add(34), 0); // ioVLsBkUp / ioVLsMod
    tb.mem.write_u16(pb.wrapping_add(38), 0); // ioVAtrb
    tb.mem.write_u16(pb.wrapping_add(40), 0); // ioVNmFls
    tb.mem.write_u16(pb.wrapping_add(42), 0); // ioVDirSt / ioVBitMap
    tb.mem.write_u16(pb.wrapping_add(44), 0); // ioVBlLn / ioAllocPtr
    tb.mem.write_u16(pb.wrapping_add(46), total_blocks); // ioVNmAlBlks
    tb.mem.write_u32(pb.wrapping_add(48), block_size); // ioVAlBlkSiz
    tb.mem.write_u32(pb.wrapping_add(52), block_size); // ioVClpSiz
    tb.mem.write_u16(pb.wrapping_add(56), 0); // ioAlBlSt
    tb.mem.write_u32(pb.wrapping_add(58), 0); // ioVNxtFNum / ioVNxtCNID
    tb.mem.write_u16(pb.wrapping_add(62), free_blocks); // ioVFrBlk
    0
}


#[cfg(test)]
mod tests {
    use super::*;
    use ad_memory::globals;
    use ad_resource::write::{OwnedResource, write_fork};
    use std::sync::atomic::{AtomicU32, Ordering};

    /// Musashi's CPU state is process-global, so tests that execute 68k code
    /// through `XcmdHost` must not overlap each other in the test harness.
    static CPU_TEST_LOCK: std::sync::Mutex<()> = std::sync::Mutex::new(());

    struct TestRegs {
        d: [u32; 8],
        a: [u32; 8],
        sp: u32,
        resume: Option<u32>,
        ccr: Option<u8>,
    }

    impl TestRegs {
        fn new(sp: u32) -> Self {
            Self {
                d: [0; 8],
                a: [0; 8],
                sp,
                resume: None,
                ccr: None,
            }
        }
    }

    impl Registers for TestRegs {
        fn data(&self, n: u8) -> u32 {
            self.d[usize::from(n.min(7))]
        }
        fn set_data(&mut self, n: u8, v: u32) {
            self.d[usize::from(n.min(7))] = v;
        }
        fn addr(&self, n: u8) -> u32 {
            self.a[usize::from(n.min(7))]
        }
        fn set_addr(&mut self, n: u8, v: u32) {
            self.a[usize::from(n.min(7))] = v;
        }
        fn sp(&self) -> u32 {
            self.sp
        }
        fn set_sp(&mut self, v: u32) {
            self.sp = v;
        }
        fn trap_pc(&self) -> u32 {
            0x1000
        }
        fn set_resume_pc(&mut self, pc: u32) {
            self.resume = Some(pc);
        }
        fn resume_pc(&self) -> Option<u32> {
            self.resume
        }
        fn set_condition_codes(&mut self, c: u8) {
            self.ccr = Some(c);
        }
        fn condition_codes(&self) -> Option<u8> {
            self.ccr
        }
    }

    fn temp_dir(tag: &str) -> PathBuf {
        static NEXT: AtomicU32 = AtomicU32::new(0);
        let n = NEXT.fetch_add(1, Ordering::Relaxed);
        let dir = std::env::temp_dir().join(format!(
            "ad-xcmd-test-{}-{tag}-{n}",
            std::process::id()
        ));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).expect("temp dir");
        dir
    }

    fn test_state(root: PathBuf, name: &str) -> XcmdState {
        XcmdState {
            volume_root: Some(root),
            volume_name: name.to_owned(),
            mounted_hfs: None,
            working_dir: None,
            files: BTreeMap::new(),
            next_ref: 100,
            diag: false,
            gworlds: BTreeMap::new(),
            globals: BTreeMap::new(),
            it_value: Vec::new(),
            card_width: 512,
            card_height: 384,
            windows: BTreeMap::new(),
            quicktime: quicktime::QuickTimeState {
                next_file_ref: 200,
                ..Default::default()
            },
            dir_ids: BTreeMap::new(),
            dir_paths: BTreeMap::new(),
            next_dir_id: 3,
            current_code: Vec::new(),
            pending_messages: Vec::new(),
            control_resume: Vec::new(),
            trap_stub: 0,
            suspended_event: None,
            pending_suspend: None,
            window_event_active: false,
        }
    }

    fn write_pascal_at(tb: &mut Toolbox, ptr: u32, text: &str) {
        let bytes = text.as_bytes();
        tb.mem.write_u8(ptr, bytes.len() as u8);
        tb.mem.write_bytes(ptr.wrapping_add(1), bytes);
    }

    fn wrap_appledouble(fork: &[u8]) -> Vec<u8> {
        let mut bytes = vec![0u8; 26];
        bytes[0..4].copy_from_slice(&0x0005_1607u32.to_be_bytes());
        bytes[24..26].copy_from_slice(&1u16.to_be_bytes());
        bytes.extend_from_slice(&2u32.to_be_bytes());
        bytes.extend_from_slice(&38u32.to_be_bytes());
        bytes.extend_from_slice(&(fork.len() as u32).to_be_bytes());
        bytes.extend_from_slice(fork);
        bytes
    }

    #[test]
    fn parse_appledouble_extracts_the_resource_fork() {
        let mut bytes = vec![0u8; 26];
        bytes[0..4].copy_from_slice(&0x0005_1600u32.to_be_bytes());
        bytes[24..26].copy_from_slice(&1u16.to_be_bytes());
        bytes.extend_from_slice(&2u32.to_be_bytes());
        bytes.extend_from_slice(&38u32.to_be_bytes());
        bytes.extend_from_slice(&4u32.to_be_bytes());
        bytes.extend_from_slice(&[9, 8, 7, 6]);
        assert_eq!(parse_appledouble_resource(&bytes), Some(vec![9, 8, 7, 6]));

        // Wrong magic, missing entries, and out-of-range payloads all fail closed.
        let mut bad = bytes.clone();
        bad[3] = 0x99;
        assert_eq!(parse_appledouble_resource(&bad), None);
        assert_eq!(parse_appledouble_resource(&bytes[..30]), None);
        let mut oob = bytes.clone();
        oob[34..38].copy_from_slice(&99u32.to_be_bytes()); // entry length
        assert_eq!(parse_appledouble_resource(&oob), None);
    }

    #[test]
    fn sidecar_resource_fork_lookup_prefers_appledouble() {
        let dir = temp_dir("sidecar");
        let data = dir.join("Home");
        std::fs::write(&data, b"data only").unwrap();

        let raw_fork = write_fork(&[OwnedResource {
            res_type: *b"XFCN",
            id: 1,
            name_bytes: Some(b"Raw".to_vec()),
            attrs: 0,
            data: vec![1, 2, 3],
        }])
        .unwrap();
        std::fs::create_dir_all(dir.join(".rsrc")).unwrap();
        std::fs::write(dir.join(".rsrc").join("Home"), &raw_fork).unwrap();
        assert_eq!(read_resource_fork_for(&data), Some(raw_fork));

        // An AppleDouble `._Home` sidecar takes priority over `.rsrc/Home`.
        let ad_fork = write_fork(&[OwnedResource {
            res_type: *b"XFCN",
            id: 2,
            name_bytes: Some(b"AppleDouble".to_vec()),
            attrs: 0,
            data: vec![4, 5, 6, 7],
        }])
        .unwrap();
        std::fs::write(dir.join("._Home"), wrap_appledouble(&ad_fork)).unwrap();
        assert_eq!(read_resource_fork_for(&data), Some(ad_fork));

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn open_res_file_loads_a_sidecar_and_switches_resource_files() {
        let dir = temp_dir("openres");
        let data = dir.join("Home");
        std::fs::write(&data, b"data only").unwrap();
        let fork_bytes = write_fork(&[OwnedResource {
            res_type: *b"XFCN",
            id: 7,
            name_bytes: Some(b"ColorizeHC".to_vec()),
            attrs: 0x20,
            data: vec![0xDE, 0xAD, 0xBE, 0xEF],
        }])
        .unwrap();
        std::fs::create_dir_all(dir.join(".rsrc")).unwrap();
        std::fs::write(dir.join(".rsrc").join("Home"), &fork_bytes).unwrap();

        let mut tb = Toolbox::new();
        let state = test_state(dir.clone(), "Test");
        let name_ptr = tb.mem.new_ptr(64, true);
        write_pascal_at(&mut tb, name_ptr, "Test:Home");
        // SP+0 is the name argument, SP+4 the caller's INTEGER result slot.
        let stack = tb.mem.new_ptr(16, true);
        tb.mem.write_u32(stack, name_ptr);
        let mut regs = TestRegs::new(stack);
        open_res_file(&mut tb, &state, &mut regs);
        assert_eq!(regs.sp(), stack + 4);
        assert_eq!(tb.mem.read_u16(stack + 4) as i16, 2);
        assert_eq!(tb.current_resource_file(), 2);
        assert_eq!(tb.mem.read_u16(globals::RES_ERR), 0);
        assert_eq!(
            tb.resources.bytes_of(b"XFCN", 7),
            Some(&[0xDE, 0xAD, 0xBE, 0xEF][..])
        );
        assert_eq!(tb.resources.entries().len(), 1);
        assert_eq!(
            tb.resources.entries()[0].attrs,
            0x20,
            "attributes survive parsing"
        );

        // A missing file reports fnfErr as -1 and leaves the open file active.
        let missing_ptr = tb.mem.new_ptr(64, true);
        write_pascal_at(&mut tb, missing_ptr, "Test:Missing");
        let stack2 = tb.mem.new_ptr(16, true);
        tb.mem.write_u32(stack2, missing_ptr);
        let mut regs = TestRegs::new(stack2);
        open_res_file(&mut tb, &state, &mut regs);
        assert_eq!(tb.mem.read_u16(stack2 + 4) as i16, -1);
        assert_eq!(tb.current_resource_file(), 2);
        assert_eq!(tb.mem.read_u16(globals::RES_ERR), (-192i16) as u16);

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn external_calls_restore_the_stack_resource_file() {
        let _cpu = CPU_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let mut host = XcmdHost::new();
        let refnum = host.tb.open_resource_store(ResourceStore::new(Vec::new()));
        assert_eq!(refnum, 2);
        assert_eq!(host.tb.current_resource_file(), 2);

        // An RTS XCMD/stand-in: the call boundary returns to the stack fork.
        let result = host.call_code(&[0x4E, 0x75], &[]).expect("rts external");
        assert!(!result.pass);
        assert_eq!(
            host.tb.current_resource_file(),
            1,
            "each external runs with the stack resource file current"
        );

        // The file opened by the script is still open for a later CloseResFile.
        assert!(host.tb.use_resource_file(refnum));
        assert_eq!(host.tb.current_resource_file(), refnum);
        host.tb.close_resource_file(refnum);
        assert_eq!(host.tb.current_resource_file(), 1);
    }

    fn callback_call(
        tb: &mut Toolbox,
        state: &mut XcmdState,
        request: i16,
        ins: [u32; 4],
    ) -> (u16, [u32; 4]) {
        callback_call_slice(tb, state, request, &ins)
    }

    fn callback_call_slice(
        tb: &mut Toolbox,
        state: &mut XcmdState,
        request: i16,
        ins: &[u32],
    ) -> (u16, [u32; 4]) {
        let block = tb.mem.new_ptr(128, true);
        tb.mem
            .write_u16(block.wrapping_add(OFF_REQUEST), request as u16);
        for (i, value) in ins.iter().enumerate() {
            tb.mem.write_u32(
                block
                    .wrapping_add(OFF_IN_ARGS)
                    .wrapping_add(i as u32 * 4),
                *value,
            );
        }
        hypercard_callback(tb, state, block, false);
        let result = tb.mem.read_u16(block.wrapping_add(OFF_RESULT));
        let mut outs = [0u32; 4];
        for (i, slot) in outs.iter_mut().enumerate() {
            *slot = tb.mem.read_u32(
                block
                    .wrapping_add(OFF_OUT_ARGS)
                    .wrapping_add(i as u32 * 4),
            );
        }
        (result, outs)
    }

    #[test]
    fn callback_find_string_returns_pointer_to_first_match() {
        let mut tb = Toolbox::new();
        let mut state = test_state(PathBuf::new(), "Test");
        let hay = tb.mem.new_ptr(64, true);
        tb.mem.write_bytes(hay, b"say HELLO agent\0");
        let needle = tb.mem.new_ptr(16, true);

        write_pascal_at(&mut tb, needle, "hello");
        let (res, outs) = callback_call(&mut tb, &mut state, 4, [needle, hay, 0, 0]);
        assert_eq!(res, 0);
        assert_eq!(outs[0], hay + 4, "matching folds ASCII case");

        write_pascal_at(&mut tb, needle, "agent");
        let (_, outs) = callback_call(&mut tb, &mut state, 4, [needle, hay, 0, 0]);
        assert_eq!(outs[0], hay + 10);

        write_pascal_at(&mut tb, needle, "absent");
        let (_, outs) = callback_call(&mut tb, &mut state, 4, [needle, hay, 0, 0]);
        assert_eq!(outs[0], 0);

        write_pascal_at(&mut tb, needle, "");
        let (_, outs) = callback_call(&mut tb, &mut state, 4, [needle, hay, 0, 0]);
        assert_eq!(outs[0], hay);
    }

    #[test]
    fn callback_param_and_point_string_helpers() {
        let mut tb = Toolbox::new();
        let mut state = test_state(PathBuf::new(), "Test");

        // Request 27: C string -> Pascal string (ParamToBool's helper).
        let cstr = tb.mem.new_ptr(16, true);
        tb.mem.write_bytes(cstr, b"false\0");
        let dest = tb.mem.new_ptr(64, true);
        let (res, _) = callback_call(&mut tb, &mut state, 27, [cstr, dest, 0, 0]);
        assert_eq!(res, 0);
        assert_eq!(tb.mem.read_u8(dest), 5);
        assert_eq!(tb.mem.read_bytes(dest + 1, 5), b"false");

        // Request 43: Point* (v then h) -> "h,v" Pascal string.
        let pt = tb.mem.new_ptr(8, true);
        tb.mem.write_u16(pt, 220);
        tb.mem.write_u16(pt + 2, 153);
        let dest = tb.mem.new_ptr(64, true);
        let (res, _) = callback_call(&mut tb, &mut state, 43, [pt, dest, 0, 0]);
        assert_eq!(res, 0);
        assert_eq!(tb.mem.read_u8(dest), 7);
        assert_eq!(tb.mem.read_bytes(dest + 1, 7), b"153,220");
    }

    #[test]
    fn callback_2_reports_long_hypercard_version() {
        let mut tb = Toolbox::new();
        let mut state = test_state(PathBuf::new(), "Test");
        let expr = tb.mem.new_ptr(64, true);
        write_pascal_at(&mut tb, expr, "the long version");
        let (res, outs) = callback_call(&mut tb, &mut state, 2, [expr, 0, 0, 0]);
        assert_eq!(res, 0);
        let data = tb.mem.deref_handle(outs[0]).expect("result handle");
        assert_eq!(
            read_c_string(&mut tb, data, 64),
            b"02418000",
            "movie/QuickTime XCMDs gate on the long version number"
        );
    }

    #[test]
    fn callback_2_reports_the_stack_card_rect() {
        let mut tb = Toolbox::new();
        let mut state = test_state(PathBuf::new(), "Test");
        state.card_width = 640;
        state.card_height = 480;
        for (expr, expected) in [
            ("the rect of this card", b"0,0,640,480".as_slice()),
            ("the rect of card window", b"0,0,640,480"),
            ("the rect of this card window", b"0,0,640,480"),
        ] {
            let ptr = tb.mem.new_ptr(64, true);
            write_pascal_at(&mut tb, ptr, expr);
            let (res, outs) = callback_call(&mut tb, &mut state, 2, [ptr, 0, 0, 0]);
            assert_eq!(res, 0);
            let data = tb.mem.deref_handle(outs[0]).expect("result handle");
            assert_eq!(read_c_string(&mut tb, data, 64), expected);
        }
    }

    #[test]
    fn callback_2_evaluates_items_of_it() {
        let mut tb = Toolbox::new();
        let mut state = test_state(PathBuf::new(), "Test");
        state.it_value = b"42, 277,469,289".to_vec();
        for (expr, expected) in [
            ("item 1 of It", b"42".as_slice()),
            ("item 2 of It", b"277"),
            ("item 4 of it", b"289"),
        ] {
            let ptr = tb.mem.new_ptr(64, true);
            write_pascal_at(&mut tb, ptr, expr);
            let (res, outs) = callback_call(&mut tb, &mut state, 2, [ptr, 0, 0, 0]);
            assert_eq!(res, 0);
            let data = tb.mem.deref_handle(outs[0]).expect("result handle");
            assert_eq!(read_c_string(&mut tb, data, 64), expected);
        }
    }

    #[test]
    fn callback_long_to_hex_and_rect_to_string() {
        let mut tb = Toolbox::new();
        let mut state = test_state(PathBuf::new(), "Test");
        let dest = tb.mem.new_ptr(64, true);
        let (res, _) = callback_call_slice(
            &mut tb,
            &mut state,
            15,
            &[0x0160_0000, 8, dest, 0],
        );
        assert_eq!(res, 0);
        assert_eq!(read_pascal(&mut tb, dest), b"01600000");

        let rect = tb.mem.new_ptr(8, true);
        tb.mem.write_u16(rect, 10);
        tb.mem.write_u16(rect + 2, 20);
        tb.mem.write_u16(rect + 4, 110);
        tb.mem.write_u16(rect + 6, 220);
        let dest = tb.mem.new_ptr(64, true);
        let (res, _) = callback_call(&mut tb, &mut state, 44, [rect, dest, 0, 0]);
        assert_eq!(res, 0);
        assert_eq!(read_pascal(&mut tb, dest), b"20,10,220,110");
    }

    #[test]
    fn callback_41_resolves_and_rewrites_path_for_fsmakefsspec() {
        let dir = temp_dir("callback41");
        std::fs::create_dir_all(dir.join("Folder")).expect("folder");
        std::fs::write(dir.join("Folder").join("File"), b"x").expect("file");
        let mut tb = Toolbox::new();
        let mut state = test_state(dir.clone(), "Test");
        let path = tb.mem.new_ptr(64, true);
        write_pascal_at(&mut tb, path, "Test:Folder:File");
        let out = tb.mem.new_ptr(64, true);
        let type_ptr = tb.mem.new_ptr(4, true);
        tb.mem.write_bytes(type_ptr, b"MooV");
        let (res, _) = callback_call_slice(
            &mut tb,
            &mut state,
            41,
            &[path, u32::MAX, type_ptr, 0, type_ptr, out],
        );
        assert_eq!(res, 0);
        assert_eq!(read_pascal(&mut tb, out), b"Folder:File");

        write_pascal_at(&mut tb, path, "Test:Folder:Missing");
        let (res, _) = callback_call_slice(
            &mut tb,
            &mut state,
            41,
            &[path, u32::MAX, type_ptr, 0, type_ptr, out],
        );
        assert_ne!(res, 0);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn callback_28_scans_to_line_delimiters() {
        let mut tb = Toolbox::new();
        let mut state = test_state(PathBuf::new(), "Test");
        let text = tb.mem.new_ptr(32, true);
        tb.mem.write_bytes(text, b"one\rtwo\0");
        let slot = tb.mem.new_ptr(4, true);
        tb.mem.write_u32(slot, text);
        let (res, _) = callback_call(&mut tb, &mut state, 28, [slot, 0, 0, 0]);
        assert_eq!(res, 0);
        assert_eq!(
            tb.mem.read_u32(slot),
            text + 3,
            "stops on the CR delimiter"
        );
        // Advance past CR as the XCMD does and scan the final line.
        tb.mem.write_u32(slot, text + 4);
        let (res, _) = callback_call(&mut tb, &mut state, 28, [slot, 0, 0, 0]);
        assert_eq!(res, 0);
        assert_eq!(
            tb.mem.read_u32(slot),
            text + 7,
            "stops on the terminating NUL"
        );
    }

    #[test]
    fn track_control_runs_action_proc_synchronously_and_restores_registers() {
        let _cpu = CPU_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let mut host = XcmdHost::new();
        let scratch = host.tb.mem.new_ptr(4, true);
        let seen = host.tb.mem.new_ptr(4, true);
        let d3_out = host.tb.mem.new_ptr(4, true);
        let part_out = host.tb.mem.new_ptr(2, true);
        let control = host.tb.mem.new_handle(64, true);
        let p = host
            .tb
            .mem
            .deref_handle(control)
            .expect("control record");
        ad_toolbox::quickdraw::Rect::new(0, 437, 244, 453)
            .write(&mut host.tb.mem, p.wrapping_add(8));
        host.tb.mem.write_u16(p.wrapping_add(18), 50); // value
        host.tb.mem.write_u16(p.wrapping_add(20), 0); // min
        host.tb.mem.write_u16(p.wrapping_add(22), 502); // max

        let entry = ad_memory::CODE_REGION;
        let action_off = 0x80usize;
        let action = entry + action_off as u32;
        let point = (235u32 << 16) | 445; // down arrow (window-local)
        let push_long = |code: &mut Vec<u8>, value: u32| {
            code.extend_from_slice(&[0x2F, 0x3C]);
            code.extend_from_slice(&value.to_be_bytes());
        };

        let mut main = Vec::new();
        // move.l #0x12345678,d3  (must survive an actionProc that clobbers d3)
        main.extend_from_slice(&[0x26, 0x3C, 0x12, 0x34, 0x56, 0x78]);
        main.extend_from_slice(&[0x55, 0x8F]); // subq.l #2,sp  (result slot)
        push_long(&mut main, control);
        push_long(&mut main, point);
        push_long(&mut main, action);
        main.extend_from_slice(&[0xA9, 0x68]); // _TrackControl
        main.extend_from_slice(&[0x30, 0x1F]); // move.w (sp)+,d0
        main.extend_from_slice(&[0x33, 0xC0]); // move.w d0,(part_out).l
        main.extend_from_slice(&part_out.to_be_bytes());
        main.extend_from_slice(&[0x23, 0xC3]); // move.l d3,(d3_out).l
        main.extend_from_slice(&d3_out.to_be_bytes());
        main.extend_from_slice(&[0x22, 0x39]); // move.l (scratch).l,d1
        main.extend_from_slice(&scratch.to_be_bytes());
        main.extend_from_slice(&[0x23, 0xC1]); // move.l d1,(seen).l
        main.extend_from_slice(&seen.to_be_bytes());
        main.extend_from_slice(&[0x4E, 0x75]); // rts

        let mut action_code = Vec::new();
        action_code.extend_from_slice(&[0x26, 0x3C]); // move.l #deadbeef,d3
        action_code.extend_from_slice(&0xDEAD_BEEFu32.to_be_bytes());
        action_code.extend_from_slice(&[0x52, 0xB9]); // addq.l #1,(scratch).l
        action_code.extend_from_slice(&scratch.to_be_bytes());
        action_code.extend_from_slice(&[0x4E, 0x75]); // rts -> ACTION_RETURN_TRAP

        let mut code = vec![0u8; 0x100];
        code[..main.len()].copy_from_slice(&main);
        code[action_off..action_off + action_code.len()].copy_from_slice(&action_code);

        host.call_code(&code, &[]).expect("XCMD returns");
        assert_eq!(
            host.tb.mem.read_u32(seen),
            1,
            "actionProc must observe/run before the instruction after TrackControl"
        );
        assert_eq!(host.tb.mem.read_u32(scratch), 1);
        assert_eq!(
            host.tb.mem.read_u16(part_out),
            21,
            "TrackControl returns the down-arrow part"
        );
        assert_eq!(
            host.tb.mem.read_u32(d3_out),
            0x1234_5678,
            "caller registers restored after actionProc"
        );
        assert!(host.tb.pending_control_actions.is_empty());
        assert!(host.state.control_resume.is_empty());
        assert_ne!(host.state.trap_stub, 0);
        assert_eq!(
            host.tb.mem.read_u16(host.state.trap_stub),
            ACTION_RETURN_TRAP
        );
    }

    #[test]
    fn track_control_thumb_drag_suspends_handler_until_mouse_up() {
        let _cpu = CPU_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let mut host = XcmdHost::new();
        let done = host.tb.mem.new_ptr(4, true);
        let post_value = host.tb.mem.new_ptr(2, true);
        let part_out = host.tb.mem.new_ptr(2, true);
        let control = host.tb.mem.new_handle(64, true);
        let p = host
            .tb
            .mem
            .deref_handle(control)
            .expect("control record");
        ad_toolbox::quickdraw::Rect::new(0, 437, 244, 453)
            .write(&mut host.tb.mem, p.wrapping_add(8));
        host.tb.mem.write_u16(p.wrapping_add(18), 50); // value
        host.tb.mem.write_u16(p.wrapping_add(20), 0); // min
        host.tb.mem.write_u16(p.wrapping_add(22), 502); // max
        let push_long = |code: &mut Vec<u8>, value: u32| {
            code.extend_from_slice(&[0x2F, 0x3C]);
            code.extend_from_slice(&value.to_be_bytes());
        };
        let mut code = Vec::new();
        code.extend_from_slice(&[0x55, 0x8F]); // subq.l #2,sp (result slot)
        push_long(&mut code, control);
        push_long(&mut code, (40u32 << 16) | 445); // thumb press point
        push_long(&mut code, 0); // actionProc == NULL: thumb drag
        code.extend_from_slice(&[0xA9, 0x68]); // _TrackControl
        code.extend_from_slice(&[0x30, 0x1F]); // move.w (sp)+,d0 (part)
        code.extend_from_slice(&[0x33, 0xC0]); // move.w d0,(part_out).l
        code.extend_from_slice(&part_out.to_be_bytes());
        code.extend_from_slice(&[0x55, 0x8F]); // GetControlValue(control)
        push_long(&mut code, control);
        code.extend_from_slice(&[0xA9, 0x60]);
        code.extend_from_slice(&[0x32, 0x1F]); // move.w (sp)+,d1
        code.extend_from_slice(&[0x33, 0xC1]); // move.w d1,(post_value).l
        code.extend_from_slice(&post_value.to_be_bytes());
        code.extend_from_slice(&[0x23, 0xFC, 0x00, 0x00, 0x00, 0x01]);
        code.extend_from_slice(&done.to_be_bytes());
        code.extend_from_slice(&[0x4E, 0x75]); // rts

        let port = host.tb.screen.port;
        host.state.windows.insert(
            port,
            WindowInfo {
                global: ad_toolbox::quickdraw::Rect::new(0, 0, 384, 512),
                title: "W1".to_owned(),
                owner_code: code,
            },
        );
        let down = WindowEvent {
            what: 1,
            h: 445,
            v: 40,
            ..WindowEvent::default()
        };
        assert_eq!(
            host.dispatch_window_input(Some("W1"), down)
                .expect("mouseDown"),
            Some("W1".to_owned())
        );
        assert!(host.state.suspended_event.is_some());
        assert_eq!(host.tb.mem.read_u32(done), 0, "handler paused in TrackControl");
        assert_eq!(host.tb.mem.read_u16(p.wrapping_add(18)), 50);

        let drag = WindowEvent {
            what: WINDOW_DRAG_MOVE_EVENT,
            h: 445,
            v: 210, // thumb moved to the bottom of the track
            ..WindowEvent::default()
        };
        assert_eq!(
            host.dispatch_window_input(Some("W1"), drag)
                .expect("drag move"),
            Some("W1".to_owned())
        );
        assert!(host.state.suspended_event.is_some());
        assert_eq!(host.tb.mem.read_u16(p.wrapping_add(18)), 502);
        assert_eq!(host.tb.mem.read_u32(done), 0);

        let up = WindowEvent {
            what: 2,
            h: 445,
            v: 210,
            ..WindowEvent::default()
        };
        assert_eq!(
            host.dispatch_window_input(Some("W1"), up)
                .expect("mouseUp"),
            Some("W1".to_owned())
        );
        assert!(host.state.suspended_event.is_none());
        assert_eq!(host.tb.mem.read_u16(part_out), 129);
        assert_eq!(host.tb.mem.read_u16(post_value), 502);
        assert_eq!(host.tb.mem.read_u32(done), 1);
        assert!(host.tb.pending_control_actions.is_empty());
        assert!(host.state.pending_suspend.is_none());
    }

    #[test]
    fn window_snapshot_copies_port_pixels_as_rgb() {
        let _cpu = CPU_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let mut host = XcmdHost::new();
        let out = host.tb.mem.new_ptr(4, true);
        let err = new_gworld(
            &mut host.tb,
            &mut host.state,
            &ad_toolbox::quickdraw::Rect::new(0, 0, 2, 4),
            8,
            0,
            out,
        );
        assert_eq!(err, 0);
        let port = host.tb.mem.read_u32(out);
        let base = host
            .state
            .gworlds
            .get(&port)
            .expect("gworld info")
            .pixels;
        host.tb
            .mem
            .write_bytes(base, &[255, 0, 255, 0, 0, 255, 255, 0]);
        host.state.windows.insert(
            port,
            WindowInfo {
                global: ad_toolbox::quickdraw::Rect::new(0, 0, 2, 4),
                title: "Snap".to_owned(),
                owner_code: Vec::new(),
            },
        );
        let (w, h, rgb) = host
            .window_snapshot("Snap")
            .expect("snapshot")
            .expect("window found");
        assert_eq!((w, h), (4, 2));
        assert_eq!(
            rgb,
            vec![
                0, 0, 0, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255, 255, 0, 0, 0,
                0, 0, 0, 255, 255, 255
            ]
        );
        assert!(host.window_snapshot("Missing").expect("missing").is_none());
    }

    #[test]
    fn hostile_inputs_are_rejected_and_bounded() {
        let _cpu = CPU_TEST_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        // Musashi state is process-global, so this test keeps one host and
        // exercises all the hostile-input paths sequentially.
        let mut host = XcmdHost::new();
        host.set_cycle_budget(100_000);

        // Resource forks come from disk and are untrusted; truncated headers,
        // bogus maps and random noise must all return an error.
        for len in 0..=64usize {
            let noise: Vec<u8> = (0..len)
                .map(|i| u8::try_from((i * 37 + 11) & 0xFF).unwrap_or(0))
                .collect();
            assert!(host.load_fork(&noise).is_err(), "len {len} noise accepted");
        }
        let mut truncated = vec![0u8; 256];
        truncated[0..4].copy_from_slice(&0x100u32.to_be_bytes());
        truncated[4..8].copy_from_slice(&0x1000u32.to_be_bytes());
        assert!(host.load_fork(&truncated).is_err());
        assert!(host.resources().is_empty());

        // `bra.s -2`: an XCMD that never returns must stop at the budget, not
        // hang the helper process.
        host.set_cycle_budget(5_000);
        let err = host
            .call_code(&[0x60, 0xFE], &[])
            .expect_err("infinite loop must be bounded");
        assert!(matches!(err, HostError::Hung { cycles } if cycles >= 5_000));

        // An A-line trap with no Toolbox handler must surface as a structured
        // error naming the trap, not a silent return.
        host.set_cycle_budget(100_000);
        let err = host
            .call_code(&[0xA9, 0xFF, 0x4E, 0x75], &[])
            .expect_err("unknown trap must fail");
        match err {
            HostError::Cpu(ad_m68k::RunError::UnhandledTrap { trap, .. }) => {
                assert_eq!(trap, 0xA9FF);
            }
            other => panic!("unexpected error: {other:?}"),
        }
    }

    #[test]
    fn volume_info_reports_free_space_for_all_variants() {
        for trap in [0xA007u16, 0xA207, 0xA407, 0xA607] {
            let mut tb = Toolbox::new();
            let mut state = test_state(PathBuf::from("/tmp/does-not-matter"), "Pyramids");
            let pb = tb.mem.new_ptr(128, true);
            let name = tb.mem.new_ptr(256, true);
            tb.mem.write_u32(pb.wrapping_add(18), name);
            tb.mem.write_u16(pb.wrapping_add(28), 1);
            let mut regs = TestRegs::new(STACK_TOP);
            regs.a[0] = pb;
            handle_file_trap(&mut tb, &mut state, trap, &mut regs);
            assert_eq!(regs.d[0] as i16, 0, "{trap:#06x}");
            assert_eq!(tb.mem.read_u16(pb.wrapping_add(16)), 0, "ioResult");
            let len = usize::from(tb.mem.read_u8(name));
            assert_eq!(tb.mem.read_bytes(name.wrapping_add(1), len), b"Pyramids");
            assert_eq!(tb.mem.read_u16(pb.wrapping_add(22)), 1, "ioVRefNum");
            assert_eq!(tb.mem.read_u16(pb.wrapping_add(46)), 32768, "total blocks");
            assert_eq!(tb.mem.read_u32(pb.wrapping_add(48)), 32768, "block size");
            assert_eq!(tb.mem.read_u16(pb.wrapping_add(62)), 16384, "free blocks");
            let free = u64::from(tb.mem.read_u16(pb.wrapping_add(62)))
                * u64::from(tb.mem.read_u32(pb.wrapping_add(48)));
            assert_eq!(free, 536_870_912);

            // A second volume index is refused with nsvErr.
            let pb2 = tb.mem.new_ptr(128, true);
            tb.mem.write_u16(pb2.wrapping_add(28), 2);
            let mut regs = TestRegs::new(STACK_TOP);
            regs.a[0] = pb2;
            handle_file_trap(&mut tb, &mut state, trap, &mut regs);
            assert_eq!(regs.d[0] as i16, -35, "{trap:#06x}");
            assert_eq!(tb.mem.read_u16(pb2.wrapping_add(16)) as i16, -35);
        }
    }
}
