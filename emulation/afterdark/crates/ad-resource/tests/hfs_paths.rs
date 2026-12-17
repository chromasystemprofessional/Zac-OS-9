//! Optional real-image check for catalog path reconstruction.

use ad_resource::resource_forks_with_paths;

#[test]
fn hfs_resource_forks_keep_their_catalog_paths() {
    let Ok(image) = std::env::var("ZACCARD_TEST_HFS_IMAGE") else {
        return;
    };
    let bytes = std::fs::read(image).expect("read HFS image");
    // Apple partition-map images carry the HFS volume inside a partition.
    let mut offset = 0usize;
    if bytes.starts_with(b"ER") {
        for index in 1..64usize {
            let entry = &bytes[index * 512..(index + 1) * 512];
            if &entry[0..2] != b"PM" {
                break;
            }
            let kind = entry[48..].split(|b| *b == 0).next().unwrap_or(&[]);
            if kind.starts_with(b"Apple_HFS") {
                offset = u32::from_be_bytes(entry[8..12].try_into().unwrap()) as usize * 512;
                break;
            }
        }
    }
    let forks = resource_forks_with_paths(&bytes[offset..]).expect("parse HFS volume");
    assert!(!forks.is_empty());
    assert!(forks
        .iter()
        .any(|entry| entry.components.len() >= 2 && entry.file.data.len() > 1000));
    if let Ok(wanted) = std::env::var("ZACCARD_TEST_HFS_PATH") {
        let wanted = wanted.to_ascii_lowercase();
        assert!(forks.iter().any(|entry| {
            entry.components.join("/").to_ascii_lowercase() == wanted
        }));
    }
}
