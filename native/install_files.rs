// Stage independent files concurrently. Publish one at a time so a failed
// journal append never leaves later files installed without a writer record.
use std::fs::{self, File, OpenOptions};
use std::io::{self, Read, Write};
use std::os::windows::ffi::OsStringExt;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

static SEQ: AtomicU64 = AtomicU64::new(0);

fn same_file(path: &Path, data: &[u8]) -> io::Result<bool> {
    let mut f = match File::open(path) {
        Ok(file) => file,
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(false),
        Err(e) => return Err(e),
    };
    if f.metadata()?.len() != data.len() as u64 {
        return Ok(false);
    }
    let mut buf = vec![0; data.len().clamp(1, 256 * 1024)];
    let mut off = 0;
    loop {
        match f.read(&mut buf) {
            Ok(0) => return Ok(off == data.len()),
            Ok(n) => {
                if data.get(off..off + n) != Some(&buf[..n]) {
                    return Ok(false);
                }
                off += n;
            }
            Err(e) if e.kind() == io::ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
        }
    }
}

struct Temp(PathBuf);
impl Drop for Temp {
    fn drop(&mut self) {
        if !self.0.as_os_str().is_empty() {
            let _ = fs::remove_file(&self.0);
        }
    }
}

fn stage(path: &Path, data: &[u8]) -> io::Result<Option<Temp>> {
    if same_file(path, data)? {
        return Ok(None);
    }
    let dir = path.parent().ok_or(io::ErrorKind::InvalidInput)?;
    fs::create_dir_all(dir)?;
    let pid = std::process::id();
    loop {
        let seq = SEQ.fetch_add(1, Ordering::Relaxed);
        let tmp = dir.join(format!(".edf6-stage-{pid}-{seq}.tmp"));
        let file = match OpenOptions::new().write(true).create_new(true).open(&tmp) {
            Ok(f) => f,
            Err(e) if e.kind() == io::ErrorKind::AlreadyExists => continue,
            Err(e) => return Err(e),
        };
        let guard = Temp(tmp);
        let mut file = file;
        file.write_all(data)?;
        file.sync_all()?;
        return Ok(Some(guard));
    }
}

#[repr(C)]
pub struct Item {
    path: *const u16,
    units: usize,
    data: *const u8,
    len: usize,
}

// The caller pins UTF-16 paths and immutable byte buffers for the whole
// call. Only borrowed slices cross thread boundaries. The callback runs
// synchronously on the caller thread and returns false to stop the batch.
#[no_mangle]
pub unsafe extern "C" fn edf_deploy_v1(
    items: *const Item,
    n: usize,
    record: extern "C" fn(usize, bool) -> bool,
    failed: *mut usize,
) -> i32 {
    std::panic::catch_unwind(|| {
        let jobs: Vec<_> = std::slice::from_raw_parts(items, n)
            .iter()
            .map(|item| {
                let path = std::ffi::OsString::from_wide(std::slice::from_raw_parts(
                    item.path, item.units,
                ));
                (
                    PathBuf::from(path),
                    std::slice::from_raw_parts(item.data, item.len),
                )
            })
            .collect();
        for (block, window) in jobs.chunks(16).enumerate() {
            let mut prepared: Vec<_> = (0..window.len()).map(|_| Ok(None)).collect();
            std::thread::scope(|scope| {
                let per = window.len().div_ceil(4);
                for (chunk, results) in window.chunks(per).zip(prepared.chunks_mut(per)) {
                    scope.spawn(move || {
                        for ((path, data), result) in chunk.iter().zip(results) {
                            *result = stage(path, data);
                        }
                    });
                }
            });
            for (offset, result) in prepared.into_iter().enumerate() {
                let index = block * 16 + offset;
                *failed = index;
                let changed = match result {
                    Ok(Some(mut tmp)) => {
                        if let Err(e) = fs::rename(&tmp.0, &window[offset].0) {
                            return e.raw_os_error().unwrap_or(1);
                        }
                        tmp.0.clear();
                        true
                    }
                    Ok(None) => false,
                    Err(e) => return e.raw_os_error().unwrap_or(1),
                };
                if !record(index, changed) {
                    return -1;
                }
            }
        }
        0
    })
    .unwrap_or(-2)
}
