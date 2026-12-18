//! Resource-fork lookup for files on a Linux-mounted HFS volume.
//!
//! The kernel's HFS driver exposes only data forks.  A stack opened straight
//! from a mounted CD therefore loses its `STAK` resources, XCMDs and PICTs:
//! the launcher card runs script commands that no longer exist and the window
//! stays blank.  The backing loop image still contains every resource fork,
//! so when a path lives on an `hfs` mount we read the fork from that image.
//! Only the specific image file is opened, read-only; the sandbox grants
//! access to it alongside the mounted volume root.

use ad_resource::resource_forks_with_paths;
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex};

const MAX_IMAGE_SIZE: u64 = 512 * 1024 * 1024;

/// A mounted HFS volume and its backing image file.
#[derive(Debug)]
pub struct MountedHfs {
    mount_point: PathBuf,
    mount_root: Vec<String>,
    image_path: PathBuf,
    base_offset: u64,
    /// Catalog path (lower-cased, `/`-joined) -> resource fork bytes.
    cache: Mutex<Option<HashMap<String, Arc<Vec<u8>>>>>,
}

impl MountedHfs {
    /// Inspect `/proc/self/mountinfo` and sysfs to find the HFS backing image
    /// for `path`.  Must run before installing the helper sandbox, because
    /// both `/proc` and `/sys` are outside the allowed volume paths.
    pub fn detect(path: &Path) -> Option<Self> {
        let host = fs::canonicalize(path).unwrap_or_else(|_| path.to_path_buf());
        let host_text = host.to_str()?;
        let mounts = fs::read_to_string("/proc/self/mountinfo").ok()?;
        let mut best: Option<(usize, PathBuf, PathBuf, String, String, String)> = None;
        for line in mounts.lines() {
            let fields: Vec<&str> = line.split_whitespace().collect();
            let Some(sep) = fields.iter().position(|field| *field == "-") else {
                continue;
            };
            if fields.len() <= sep + 2 || sep < 5 {
                continue;
            }
            let fstype = fields[sep + 1];
            if fstype != "hfs" && fstype != "hfsplus" {
                continue;
            }
            let mount_point = PathBuf::from(unescape_mount(fields[4]));
            let mount_point = fs::canonicalize(&mount_point).unwrap_or(mount_point);
            let Some(mount_text) = mount_point.to_str() else {
                continue;
            };
            let under = if mount_text == "/" {
                host_text.starts_with('/')
            } else {
                host_text == mount_text
                    || host_text
                        .strip_prefix(mount_text)
                        .is_some_and(|rest| rest.starts_with('/'))
            };
            if !under {
                continue;
            }
            let score = mount_text.len();
            if best.as_ref().is_some_and(|(length, ..)| *length >= score) {
                continue;
            }
            best = Some((
                score,
                mount_point,
                PathBuf::from(unescape_mount(fields[3])),
                fields[2].to_owned(),
                fstype.to_owned(),
                fields[sep + 2].to_owned(),
            ));
        }
        let (_, mount_point, mount_root, major_minor, fstype, _source) = best?;
        let (image_path, base_offset) = backing_image(&major_minor)?;
        // Validate that the image really carries the filesystem the mount
        // claims; otherwise leave the normal sidecar path in charge.
        let signature = read_at(&image_path, base_offset.saturating_add(1024), 2).ok()?;
        let expected: &[u8] = if fstype == "hfs" { b"BD" } else { b"H+" };
        if signature.len() != 2
            || signature.as_slice() != expected
                && !(fstype == "hfsplus" && signature.as_slice() == b"HX")
        {
            return None;
        }
        let mount_root = mount_root
            .to_str()?
            .split('/')
            .filter(|part| !part.is_empty())
            .map(str::to_owned)
            .collect();
        Some(Self {
            mount_point,
            mount_root,
            image_path,
            base_offset,
            cache: Mutex::new(None),
        })
    }

    /// Backing image path, so the helper sandbox can allow reading it.
    #[must_use]
    pub fn image_path(&self) -> &Path {
        &self.image_path
    }

    /// Return the resource fork of the file at host `path`, if it is under
    /// this mounted volume and has a resource fork in the image.
    pub fn read_resource_fork(&self, path: &Path) -> Option<Vec<u8>> {
        let relative = path.strip_prefix(&self.mount_point).ok()?;
        let mut components = self.mount_root.clone();
        for part in relative.components() {
            let text = part.as_os_str().to_str()?;
            if text.is_empty() || text == "." {
                continue;
            }
            components.push(text.to_owned());
        }
        let key = path_key(&components);
        let mut guard = self.cache.lock().unwrap_or_else(|e| e.into_inner());
        if guard.is_none() {
            *guard = Some(load_image_forks(&self.image_path, self.base_offset));
        }
        guard
            .as_ref()
            .and_then(|files| files.get(&key))
            .map(|fork| fork.as_ref().clone())
    }
}

fn path_key(components: &[String]) -> String {
    components
        .iter()
        .map(|part| part.to_ascii_lowercase())
        .collect::<Vec<_>>()
        .join("/")
}

fn load_image_forks(image_path: &Path, base_offset: u64) -> HashMap<String, Arc<Vec<u8>>> {
    let mut files = HashMap::new();
    let Ok(meta) = fs::metadata(image_path) else {
        return files;
    };
    if meta.len() > MAX_IMAGE_SIZE || base_offset >= meta.len() {
        return files;
    }
    let Ok(bytes) = fs::read(image_path) else {
        return files;
    };
    let slice = match usize::try_from(base_offset)
        .ok()
        .and_then(|offset| bytes.get(offset..))
    {
        Some(slice) => slice,
        None => return files,
    };
    let Ok(forks) = resource_forks_with_paths(slice) else {
        return files;
    };
    for entry in forks {
        let key = path_key(&entry.components);
        files.insert(key, Arc::new(entry.file.data));
    }
    files
}

/// Resolve the backing image of a loop partition/device from sysfs.
fn backing_image(major_minor: &str) -> Option<(PathBuf, u64)> {
    let block = fs::canonicalize(format!("/sys/dev/block/{major_minor}")).ok()?;
    let mut dir = Some(block.as_path());
    let mut loop_dir = None;
    while let Some(current) = dir {
        let backing = current.join("loop").join("backing_file");
        if backing.is_file() {
            loop_dir = Some(current.to_path_buf());
            break;
        }
        if current == Path::new("/sys") {
            break;
        }
        dir = current.parent();
    }
    let loop_dir = loop_dir?;
    let backing = fs::read_to_string(loop_dir.join("loop").join("backing_file")).ok()?;
    let text = backing.trim();
    if text.is_empty() {
        return None;
    }
    let image_path = if text.starts_with('/') {
        PathBuf::from(text)
    } else {
        PathBuf::from("/").join(text)
    };
    if !image_path.is_file() {
        return None;
    }
    let loop_offset = fs::read_to_string(loop_dir.join("loop").join("offset"))
        .ok()
        .and_then(|v| v.trim().parse::<u64>().ok())
        .unwrap_or(0);
    let partition_start = fs::read_to_string(block.join("start"))
        .ok()
        .and_then(|v| v.trim().parse::<u64>().ok())
        .map(|sectors| sectors.saturating_mul(512))
        .unwrap_or(0);
    Some((image_path, loop_offset.saturating_add(partition_start)))
}

fn read_at(path: &Path, offset: u64, length: usize) -> std::io::Result<Vec<u8>> {
    use std::io::{Read, Seek, SeekFrom};
    let mut file = fs::File::open(path)?;
    file.seek(SeekFrom::Start(offset))?;
    let mut bytes = vec![0u8; length];
    file.read_exact(&mut bytes)?;
    Ok(bytes)
}

/// mountinfo escapes space, tab, newline and backslash as `\ooo` octal.
fn unescape_mount(text: &str) -> String {
    let bytes = text.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'\\' && i + 3 < bytes.len() {
            let oct = &bytes[i + 1..i + 4];
            if oct.iter().all(|b| (b'0'..=b'7').contains(b)) {
                let value = (oct[0] - b'0') * 64 + (oct[1] - b'0') * 8 + (oct[2] - b'0');
                out.push(value);
                i += 4;
                continue;
            }
        }
        out.push(bytes[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mountinfo_octal_escapes_decode() {
        assert_eq!(unescape_mount("/run/media/a\\040b"), "/run/media/a b");
        assert_eq!(unescape_mount("no escapes"), "no escapes");
    }

    #[test]
    fn mounted_hfs_reads_a_resource_fork_from_the_backing_image() {
        let Ok(path) = std::env::var("ZACCARD_TEST_HFS_RESOURCE_FILE") else {
            return;
        };
        let path = Path::new(&path);
        let mounted = MountedHfs::detect(path).expect("detect mounted HFS");
        assert!(mounted.image_path().is_file());
        let fork = mounted.read_resource_fork(path).expect("resource fork");
        assert!(!fork.is_empty());
    }
}
