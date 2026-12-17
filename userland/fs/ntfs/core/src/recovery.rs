// SPDX-License-Identifier: MIT
//! Mount recovery retains the device claim and a private external journal lease.

use crate::parser::format::boot::BootSector;
use slate_ntfs_tools::{linux, recovery_io};
use std::ffi::c_void;
use std::fs::{self, DirBuilder, File, OpenOptions};
use std::io;
use std::os::fd::{AsRawFd, BorrowedFd};
use std::os::unix::fs::{DirBuilderExt, FileExt, FileTypeExt, MetadataExt, OpenOptionsExt};
use std::path::{Component, Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

/// The original C descriptor and these owned duplicates share the device claim.
struct RecoveryLease {
    _device: File,
    _lock: File,
}

/// @brief Create protected journal directories and durably publish each new entry.
/// @param root Absolute private recovery storage outside the target block device.
/// @param serial Serial number read through the held target descriptor.
/// @param length Target byte length included in the journal directory identity.
/// @param target Block device number, or zero for a dedicated regular image.
/// @return Open private per-volume directory and its stable absolute path.
fn journal_directory(root: &Path, serial: u64, length: u64, target: u64) -> io::Result<(File, PathBuf)> {
    if !root.is_absolute() || root.components().any(|part| !matches!(part, Component::RootDir | Component::Normal(_))) {
        return Err(io::Error::other("recovery storage requires an absolute directory without parent components"));
    }
    let directory = root.join(format!("volume-{serial:016x}-{length:016x}"));
    let mut path = PathBuf::from("/");
    let uid = linux::effective_uid();
    for part in directory.components().skip(1) {
        path.push(part);
        match DirBuilder::new().mode(0o700).create(&path) {
            Ok(()) => File::open(path.parent().unwrap())?.sync_all()?,
            Err(error) if error.kind() == io::ErrorKind::AlreadyExists => (),
            Err(error) => return Err(error),
        }
        let file = OpenOptions::new().read(true).custom_flags(libc::O_NOFOLLOW | libc::O_DIRECTORY).open(&path)?;
        let metadata = file.metadata()?;
        let private = path == root || path == directory;
        let forbidden = if private { 0o077 } else { 0o022 };
        if (metadata.uid() != uid && (private || metadata.uid() != 0)) || metadata.mode() & forbidden != 0 {
            return Err(io::Error::other("unsafe recovery directory ownership or permissions"));
        }
    }
    let file = OpenOptions::new().read(true).custom_flags(libc::O_NOFOLLOW | libc::O_DIRECTORY).open(&directory)?;
    if target != 0 && file.metadata()?.dev() == target {
        return Err(io::Error::other("recovery journal storage resides on the target volume"));
    }
    Ok((file, directory))
}

/// @brief Recover a writable target while retaining its device and journal locks.
/// @param fd Borrowed descriptor already opened O_EXCL and locked by the C session.
/// @return Owned lease after complete replay and candidate validation, or an I/O error.
unsafe fn prepare(fd: i32) -> io::Result<RecoveryLease> {
    if fd < 0 {
        return Err(io::Error::from_raw_os_error(libc::EBADF));
    }
    // SAFETY: C lends a valid descriptor for this call and keeps its original open.
    let device = File::from(unsafe { BorrowedFd::borrow_raw(fd) }.try_clone_to_owned()?);
    let identity = device.metadata()?;
    if !identity.is_file() && !identity.file_type().is_block_device() {
        return Err(io::Error::from_raw_os_error(libc::ENOTBLK));
    }
    let mut raw = [0; 512];
    device.read_exact_at(&mut raw, 0)?;
    let boot = BootSector::parse(&raw).map_err(|_| io::Error::from_raw_os_error(libc::EINVAL))?;
    let length = linux::image_length(&device)?;
    let root = std::env::var_os("RELIEFOS_NTFS_RECOVERY_ROOT")
        .map(PathBuf::from).unwrap_or_else(|| PathBuf::from("/var/lib/reliefos/ntfs"));
    let (directory, path) = journal_directory(&root, boot.serial_number, length, identity.rdev())?;
    let lock = OpenOptions::new().read(true).write(true).create(true).truncate(false).mode(0o600)
        .custom_flags(libc::O_NOFOLLOW | libc::O_NONBLOCK).open(path.join("lock"))?;
    let metadata = lock.metadata()?;
    if !metadata.is_file() || metadata.uid() != linux::effective_uid() || metadata.mode() & 0o077 != 0 {
        return Err(io::Error::other("unsafe recovery lock ownership or permissions"));
    }
    // SAFETY: flock uses a valid owned descriptor and has no pointer arguments.
    if unsafe { libc::flock(lock.as_raw_fd(), libc::LOCK_EX | libc::LOCK_NB) } != 0 {
        return Err(io::Error::last_os_error());
    }
    directory.sync_all()?;
    let mut pending = None;
    let mut retired = Vec::new();
    for entry in fs::read_dir(&path)? {
        let entry = entry?;
        let name = entry.file_name();
        let Some(name) = name.to_str().filter(|name| name.starts_with("recovery-")) else { continue };
        if name.ends_with(".journal") {
            if !entry.file_type()?.is_file() || pending.replace(entry.path()).is_some() {
                return Err(io::Error::other("invalid or ambiguous pending mount recovery"));
            }
        } else if (name.ends_with(".journal.completed") || name.contains(".journal.staging-"))
            && entry.file_type()?.is_file() {
            retired.push(entry.path());
        }
    }
    let resume = pending.is_some();
    let journal = match pending {
        Some(path) => path,
        None => {
            let nonce = SystemTime::now().duration_since(UNIX_EPOCH).map_err(io::Error::other)?.as_nanos();
            path.join(format!("recovery-{nonce}-{}.journal", std::process::id()))
        }
    };
    let recovered = recovery_io::replay_claimed_for_mount(device.try_clone()?, &journal, resume, boot.serial_number,
        &mut |_| ())?;
    if recovered {
        let mut completed = journal.as_os_str().to_owned();
        completed.push(".completed");
        retired.push(PathBuf::from(completed));
        eprintln!("[reliefos-ntfs] mount recovery complete resumed={} volume={:016x}", u8::from(resume), boot.serial_number);
    }
    // The tool flushes the final target flags and retires the active name before
    // returning. Discard earlier completions and unpublished staging copies.
    if !retired.is_empty() {
        for entry in retired {
            match fs::remove_file(entry) {
                Ok(()) => (),
                Err(error) if error.kind() == io::ErrorKind::NotFound => (),
                Err(error) => return Err(error),
            }
        }
        directory.sync_all()?;
    }
    Ok(RecoveryLease { _device: device, _lock: lock })
}

/// @brief Complete supported journal recovery before initializing the writer.
/// @param fd Borrowed writable device descriptor, continuously held by the caller.
/// @param lease Writable result receiving an owned opaque recovery lease on success.
/// @return Zero or negative errno with stage diagnostics and pending journal retained.
#[no_mangle]
pub unsafe extern "C" fn relief_ntfs_recovery_prepare(fd: i32, lease: *mut *mut c_void) -> i32 {
    if lease.is_null() {
        return -libc::EINVAL;
    }
    unsafe { lease.write(std::ptr::null_mut()) };
    match unsafe { prepare(fd) } {
        Ok(state) => {
            unsafe { lease.write(Box::into_raw(Box::new(state)).cast()) };
            0
        }
        Err(error) => {
            eprintln!("[reliefos-ntfs] mount recovery failed error={error}");
            -error.raw_os_error().unwrap_or(libc::EIO)
        }
    }
}

/// @brief Release the recovery lease after every writer callback has stopped.
/// @param lease Owned successful prepare result, or NULL, consumed exactly once.
#[no_mangle]
pub unsafe extern "C" fn relief_ntfs_recovery_release(lease: *mut c_void) {
    if !lease.is_null() {
        drop(unsafe { Box::from_raw(lease.cast::<RecoveryLease>()) });
    }
}
