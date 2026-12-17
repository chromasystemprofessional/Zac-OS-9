//! Host-side process hardening for the XCMD helper.
//!
//! The emulated 68k XCMD runs in a separate process, but the helper itself is
//! still a native process executing Rust code and Toolbox emulation on behalf
//! of untrusted stack code.  This module narrows the kernel surface it can
//! reach:
//!
//! * Landlock grants read-only access beneath the mounted Mac volume (and any
//!   explicit probe output directory) and denies all other filesystem access.
//! * `no_new_privs` prevents privilege escalation; seccomp denies networking,
//!   process creation, execution, mount/namespace, ptrace and kernel-control
//!   syscalls.
//! * `rlimit`s cap CPU, address space, open files, core dumps and file sizes.
//!
//! On systems without Landlock the filesystem rules are skipped, but limits and
//! seccomp still apply; callers can inspect [`SandboxReport`] for diagnostics.

use std::ffi::CString;
use std::os::raw::{c_char, c_int, c_long, c_ulong, c_void};
use std::os::unix::ffi::OsStrExt;
use std::path::{Path, PathBuf};
use std::ptr;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SandboxReport {
    pub landlock_abi: Option<i64>,
    pub landlock: bool,
    pub seccomp: bool,
    pub limits: bool,
}

impl std::fmt::Display for SandboxReport {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(
            f,
            "landlock_abi={} landlock={} seccomp={} limits={}",
            self.landlock_abi
                .map_or_else(|| "none".to_owned(), |v| v.to_string()),
            self.landlock,
            self.seccomp,
            self.limits,
        )
    }
}

#[cfg(target_arch = "x86_64")]
mod nr {
    use std::os::raw::c_long;
    pub const LANDLOCK_CREATE_RULESET: c_long = 444;
    pub const LANDLOCK_ADD_RULE: c_long = 445;
    pub const LANDLOCK_RESTRICT_SELF: c_long = 446;
    pub const CLOSE_RANGE: c_long = 436;
}

#[cfg(target_arch = "aarch64")]
mod nr {
    use std::os::raw::c_long;
    pub const LANDLOCK_CREATE_RULESET: c_long = 444;
    pub const LANDLOCK_ADD_RULE: c_long = 445;
    pub const LANDLOCK_RESTRICT_SELF: c_long = 446;
    pub const CLOSE_RANGE: c_long = 436;
}

#[cfg(not(any(target_arch = "x86_64", target_arch = "aarch64")))]
compile_error!("sandbox syscall numbers are only defined for x86_64 and aarch64");

unsafe extern "C" {
    fn syscall(number: c_long, ...) -> c_long;
    fn open(path: *const c_char, flags: c_int, ...) -> c_int;
    fn close(fd: c_int) -> c_int;
    fn prctl(option: c_int, arg2: c_ulong, arg3: c_ulong, arg4: c_ulong, arg5: c_ulong) -> c_int;
    fn setrlimit(resource: c_int, limit: *const RLimit) -> c_int;
    fn getrlimit(resource: c_int, limit: *mut RLimit) -> c_int;
}

const O_CLOEXEC: c_int = 0x80000;
const O_PATH: c_int = 0x200000;

const PR_SET_DUMPABLE: c_int = 4;
const PR_SET_SECCOMP: c_int = 22;
const PR_SET_NO_NEW_PRIVS: c_int = 38;
const SECCOMP_MODE_FILTER: c_ulong = 2;

const LANDLOCK_CREATE_RULESET_VERSION: c_long = 1;
const LANDLOCK_RULE_PATH_BENEATH: c_long = 1;

const LANDLOCK_ACCESS_FS_EXECUTE: u64 = 1 << 0;
const LANDLOCK_ACCESS_FS_WRITE_FILE: u64 = 1 << 1;
const LANDLOCK_ACCESS_FS_READ_FILE: u64 = 1 << 2;
const LANDLOCK_ACCESS_FS_READ_DIR: u64 = 1 << 3;
const LANDLOCK_ACCESS_FS_REMOVE_DIR: u64 = 1 << 4;
const LANDLOCK_ACCESS_FS_REMOVE_FILE: u64 = 1 << 5;
const LANDLOCK_ACCESS_FS_MAKE_CHAR: u64 = 1 << 6;
const LANDLOCK_ACCESS_FS_MAKE_DIR: u64 = 1 << 7;
const LANDLOCK_ACCESS_FS_MAKE_REG: u64 = 1 << 8;
const LANDLOCK_ACCESS_FS_MAKE_SOCK: u64 = 1 << 9;
const LANDLOCK_ACCESS_FS_MAKE_FIFO: u64 = 1 << 10;
const LANDLOCK_ACCESS_FS_MAKE_BLOCK: u64 = 1 << 11;
const LANDLOCK_ACCESS_FS_MAKE_SYM: u64 = 1 << 12;
const LANDLOCK_ACCESS_FS_REFER: u64 = 1 << 13;
const LANDLOCK_ACCESS_FS_TRUNCATE: u64 = 1 << 14;
const LANDLOCK_ACCESS_FS_IOCTL_DEV: u64 = 1 << 15;

#[repr(C)]
struct LandlockRulesetAttr {
    handled_access_fs: u64,
    handled_access_net: u64,
    scoped: u64,
}

#[repr(C)]
struct LandlockPathBeneathAttr {
    allowed_access: u64,
    parent_fd: c_int,
}

#[repr(C)]
struct RLimit {
    rlim_cur: u64,
    rlim_max: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
struct SockFilter {
    code: u16,
    jt: u8,
    jf: u8,
    k: u32,
}

#[repr(C)]
struct SockFprog {
    len: u16,
    filter: *const SockFilter,
}

const BPF_LD_W_ABS: u16 = 0x20;
const BPF_JEQ_K: u16 = 0x15;
const BPF_RET_K: u16 = 0x06;
const SECCOMP_RET_ALLOW: u32 = 0x7fff_0000;
const SECCOMP_RET_ERRNO_EPERM: u32 = 0x0005_0001;

const RLIMIT_CPU: c_int = 0;
const RLIMIT_FSIZE: c_int = 1;
const RLIMIT_CORE: c_int = 4;
const RLIMIT_NOFILE: c_int = 7;
const RLIMIT_AS: c_int = 9;

/// Close inherited descriptors above stderr.  The helper only needs the three
/// standard descriptors; closing the rest removes ambient access to parent
/// sockets/files before the sandbox is installed.
pub fn close_extra_fds() {
    for fd in 3..4096 {
        // SAFETY: closing an unopened descriptor is a harmless EBADF.
        unsafe {
            close(fd);
        }
    }
    // Prefer the kernel's close_range when available (also covers fds above
    // the fallback loop without racing).
    // SAFETY: a raw close_range syscall with valid integer arguments.
    unsafe {
        let _ = syscall(nr::CLOSE_RANGE, 3 as c_long, !0u32 as c_long, 0 as c_long);
    }
}

fn landlock_abi() -> Option<i64> {
    // SAFETY: querying the Landlock ABI version with a null attr pointer is the
    // documented probe call.
    let rc = unsafe {
        syscall(
            nr::LANDLOCK_CREATE_RULESET,
            ptr::null::<c_void>(),
            0usize,
            LANDLOCK_CREATE_RULESET_VERSION,
        )
    };
    (rc >= 0).then_some(rc as i64)
}

fn apply_limits() -> Result<(), String> {
    let limits = [
        (RLIMIT_CORE, 0u64, 0u64),
        // Probe mode can still write a bounded PPM screenshot; Landlock is the
        // primary write restriction and this caps accidental large output.
        (RLIMIT_FSIZE, 16u64 << 20, 16u64 << 20),
        (RLIMIT_NOFILE, 128, 128),
        // 1 GiB virtual address space; the emulated Mac heap is a small part
        // of this and keeps accidental allocator growth bounded.
        (RLIMIT_AS, 1u64 << 30, 1u64 << 30),
        // CPU-time backstop in addition to the host's cycle budget.
        (RLIMIT_CPU, 300, 300),
    ];
    for (resource, soft, hard) in limits {
        let mut current = RLimit {
            rlim_cur: 0,
            rlim_max: 0,
        };
        // SAFETY: current points at a valid RLimit.
        let got = unsafe { getrlimit(resource, &mut current) };
        if got != 0 {
            return Err(format!("getrlimit({resource}) failed"));
        }
        let soft = soft.min(current.rlim_max);
        let hard = hard.min(current.rlim_max).max(soft);
        let next = RLimit {
            rlim_cur: soft,
            rlim_max: hard,
        };
        // SAFETY: next points at a valid RLimit.
        let rc = unsafe { setrlimit(resource, &next) };
        if rc != 0 {
            return Err(format!("setrlimit({resource}) failed"));
        }
    }
    Ok(())
}

fn open_path(path: &Path) -> Result<c_int, String> {
    let encoded = CString::new(path.as_os_str().as_bytes())
        .map_err(|_| format!("path contains NUL: {}", path.display()))?;
    // SAFETY: encoded is a valid C string and the flags are plain integers.
    let fd = unsafe { open(encoded.as_ptr(), O_PATH | O_CLOEXEC) };
    if fd < 0 {
        Err(format!("cannot open {} for Landlock", path.display()))
    } else {
        Ok(fd)
    }
}

fn add_path_rule(
    ruleset_fd: c_int,
    path: &Path,
    allowed_access: u64,
) -> Result<(), String> {
    let fd = open_path(path)?;
    let attr = LandlockPathBeneathAttr {
        allowed_access,
        parent_fd: fd,
    };
    // SAFETY: attr is a valid Landlock path-beneath rule with an open parent.
    let rc = unsafe {
        syscall(
            nr::LANDLOCK_ADD_RULE,
            ruleset_fd as c_long,
            LANDLOCK_RULE_PATH_BENEATH,
            &attr as *const LandlockPathBeneathAttr,
            0 as c_long,
        )
    };
    // SAFETY: fd was opened by open_path and is no longer needed.
    unsafe {
        close(fd);
    }
    if rc != 0 {
        Err(format!("Landlock rule for {} failed", path.display()))
    } else {
        Ok(())
    }
}

fn apply_landlock(read_only: &[PathBuf], writable: &[PathBuf]) -> Result<Option<i64>, String> {
    let Some(abi) = landlock_abi() else {
        return Ok(None);
    };
    let mut handled = LANDLOCK_ACCESS_FS_EXECUTE
        | LANDLOCK_ACCESS_FS_WRITE_FILE
        | LANDLOCK_ACCESS_FS_READ_FILE
        | LANDLOCK_ACCESS_FS_READ_DIR
        | LANDLOCK_ACCESS_FS_REMOVE_DIR
        | LANDLOCK_ACCESS_FS_REMOVE_FILE
        | LANDLOCK_ACCESS_FS_MAKE_CHAR
        | LANDLOCK_ACCESS_FS_MAKE_DIR
        | LANDLOCK_ACCESS_FS_MAKE_REG
        | LANDLOCK_ACCESS_FS_MAKE_SOCK
        | LANDLOCK_ACCESS_FS_MAKE_FIFO
        | LANDLOCK_ACCESS_FS_MAKE_BLOCK
        | LANDLOCK_ACCESS_FS_MAKE_SYM;
    if abi >= 2 {
        handled |= LANDLOCK_ACCESS_FS_REFER;
    }
    if abi >= 3 {
        handled |= LANDLOCK_ACCESS_FS_TRUNCATE;
    }
    if abi >= 5 {
        handled |= LANDLOCK_ACCESS_FS_IOCTL_DEV;
    }
    let attr = LandlockRulesetAttr {
        handled_access_fs: handled,
        handled_access_net: 0,
        scoped: 0,
    };
    // SAFETY: attr is a valid ruleset attribute for the current ABI.
    let mut fd = unsafe {
        syscall(
            nr::LANDLOCK_CREATE_RULESET,
            &attr as *const LandlockRulesetAttr,
            std::mem::size_of::<LandlockRulesetAttr>(),
            0 as c_long,
        )
    };
    if fd < 0 {
        // Older kernels may not know the extended attribute size; retry with
        // the original 8-byte filesystem-only structure.
        let short = LandlockRulesetAttr {
            handled_access_fs: handled,
            handled_access_net: 0,
            scoped: 0,
        };
        // SAFETY: same as above, passing only the first 8 bytes.
        fd = unsafe {
            syscall(
                nr::LANDLOCK_CREATE_RULESET,
                &short as *const LandlockRulesetAttr,
                std::mem::size_of::<u64>(),
                0 as c_long,
            )
        };
    }
    if fd < 0 {
        return Err("landlock_create_ruleset failed".to_owned());
    }

    let mut rule_error = None;
    for path in read_only {
        if !path.exists() {
            continue;
        }
        let is_dir = path.is_dir();
        let access = if is_dir {
            LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR
        } else {
            LANDLOCK_ACCESS_FS_READ_FILE
        };
        if let Err(e) = add_path_rule(fd as c_int, path, access) {
            rule_error = Some(e);
            break;
        }
    }
    if rule_error.is_none() {
        for path in writable {
            if !path.exists() {
                continue;
            }
            if let Err(e) = add_path_rule(fd as c_int, path, handled) {
                rule_error = Some(e);
                break;
            }
        }
    }
    if let Some(e) = rule_error {
        // SAFETY: fd is a valid ruleset descriptor.
        unsafe {
            close(fd as c_int);
        }
        return Err(e);
    }

    // SAFETY: prctl(PR_SET_NO_NEW_PRIVS) takes plain integer arguments.
    let rc = unsafe { prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) };
    if rc != 0 {
        // SAFETY: fd is valid.
        unsafe {
            close(fd as c_int);
        }
        return Err("prctl(PR_SET_NO_NEW_PRIVS) failed".to_owned());
    }
    // SAFETY: fd is a valid Landlock ruleset.
    let rc = unsafe { syscall(nr::LANDLOCK_RESTRICT_SELF, fd as c_long, 0 as c_long) };
    // SAFETY: ruleset fd can be closed after restrict_self.
    unsafe {
        close(fd as c_int);
    }
    if rc != 0 {
        return Err("landlock_restrict_self failed".to_owned());
    }
    Ok(Some(abi))
}

#[cfg(target_arch = "x86_64")]
fn denied_syscalls() -> &'static [u32] {
    &[
        // networking
        41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 53, 288, 299, 307,
        // process creation / execution
        56, 57, 58, 59, 322, 435,
        // ptrace / cross-process memory
        101, 310, 311,
        // mount, namespaces and privilege changes
        105, 106, 113, 114, 116, 117, 119, 126, 155, 161, 165, 166, 272, 308,
        // kernel / system administration
        163, 167, 168, 169, 172, 173, 175, 176, 179, 246, 248, 249, 250, 298,
        303, 304, 313, 319, 320, 321, 323, 425, 426, 427,
    ]
}

#[cfg(target_arch = "aarch64")]
fn denied_syscalls() -> &'static [u32] {
    &[
        // networking
        198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 242, 243,
        // process creation / execution
        221, 281, 220, 435,
        // ptrace / cross-process memory
        117, 270, 271,
        // mount, namespaces and privilege changes
        146, 144, 145, 147, 148, 149, 150, 151, 152, 154, 159, 160, 165, 166,
        // kernel / system administration
        162, 164, 167, 168, 170, 171, 172, 173, 174, 175, 176, 177, 178, 179,
        180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192, 193,
        194, 195, 196, 197, 240, 241, 264, 265, 266, 267, 268, 269, 424, 425,
        426, 427, 428,
    ]
}

fn apply_seccomp() -> Result<(), String> {
    let denied = denied_syscalls();
    let mut filters: Vec<SockFilter> = Vec::with_capacity(2 * denied.len() + 2);
    // seccomp_data.nr is the first u32 in the structure.
    filters.push(SockFilter {
        code: BPF_LD_W_ABS,
        jt: 0,
        jf: 0,
        k: 0,
    });
    for &number in denied {
        filters.push(SockFilter {
            code: BPF_JEQ_K,
            jt: 0,
            jf: 1,
            k: number,
        });
        filters.push(SockFilter {
            code: BPF_RET_K,
            jt: 0,
            jf: 0,
            k: SECCOMP_RET_ERRNO_EPERM,
        });
    }
    filters.push(SockFilter {
        code: BPF_RET_K,
        jt: 0,
        jf: 0,
        k: SECCOMP_RET_ALLOW,
    });
    let program = SockFprog {
        len: u16::try_from(filters.len()).map_err(|_| "seccomp program too long".to_owned())?,
        filter: filters.as_ptr(),
    };
    // SAFETY: no_new_privs is required before installing a seccomp filter.
    let rc = unsafe { prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) };
    if rc != 0 {
        return Err("prctl(PR_SET_NO_NEW_PRIVS) failed".to_owned());
    }
    // SAFETY: program points at a valid, live BPF instruction array.
    let rc = unsafe {
        prctl(
            PR_SET_SECCOMP,
            SECCOMP_MODE_FILTER,
            &program as *const SockFprog as c_ulong,
            0,
            0,
        )
    };
    if rc != 0 {
        return Err("prctl(PR_SET_SECCOMP) failed".to_owned());
    }
    Ok(())
}

/// Install the helper sandbox.  `read_only` paths (normally the mounted Mac
/// volume) remain readable; `writable` paths are allowed for probe output
/// files.  Everything else on the filesystem is denied by Landlock.
pub fn harden(read_only: &[PathBuf], writable: &[PathBuf]) -> Result<SandboxReport, String> {
    // SAFETY: disabling core dumps via PR_SET_DUMPABLE is a plain prctl call.
    unsafe {
        prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    }
    apply_limits()?;
    let abi = apply_landlock(read_only, writable)?;
    apply_seccomp()?;
    Ok(SandboxReport {
        landlock_abi: abi,
        landlock: abi.is_some(),
        seccomp: true,
        limits: true,
    })
}
