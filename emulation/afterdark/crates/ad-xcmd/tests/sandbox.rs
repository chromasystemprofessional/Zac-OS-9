//! Verify the helper's OS sandbox actually enforces read-only volume access,
//! blocks ambient file reads and denies network sockets.

use std::fs;
use std::process::Command;

#[test]
fn helper_sandbox_enforces_read_only_volume_and_denies_network() {
    let dir = std::env::temp_dir().join(format!("zacos9-xcmd-sandbox-{}", std::process::id()));
    let _ = fs::remove_dir_all(&dir);
    fs::create_dir_all(&dir).expect("temp sandbox dir");
    let allowed = dir.join("allowed.txt");
    let denied = dir.join("denied.txt");
    fs::write(&allowed, b"volume data").expect("allowed fixture");
    fs::write(&denied, b"ambient secret").expect("denied fixture");

    let exe = env!("CARGO_BIN_EXE_zacos9-zaccard-xcmd");
    let output = Command::new(exe)
        .arg("--sandbox-check")
        .arg(&allowed)
        .arg(&denied)
        .output()
        .expect("run helper sandbox check");
    let stdout = String::from_utf8_lossy(&output.stdout);
    let stderr = String::from_utf8_lossy(&output.stderr);
    let _ = fs::remove_dir_all(&dir);
    assert!(
        output.status.success(),
        "sandbox check failed\nstdout: {stdout}\nstderr: {stderr}"
    );
    for expected in [
        "landlock=true",
        "seccomp=true",
        "limits=true",
        "allowed_read=1",
        "read_only=1",
        "denied_read=1",
        "network_blocked=1",
    ] {
        assert!(stdout.contains(expected), "missing {expected:?} in {stdout:?}");
    }
}
