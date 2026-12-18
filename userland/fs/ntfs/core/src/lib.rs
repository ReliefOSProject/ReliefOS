// SPDX-License-Identifier: MIT
//! Userspace ownership of the pinned SlateNTFS C ABI and its sized workspaces.

include!(concat!(env!("OUT_DIR"), "/parser.rs"));
mod recovery;
use parser::format::{batch, identity::CompiledSidMap, resident_writer, security};
use std::ffi::c_void;

/// @brief Return the complete metadata workspace size, including the MFT map.
/// @return Required writable bytes for each writer call.
#[no_mangle]
pub extern "C" fn relief_ntfs_metadata_size() -> usize {
    resident_writer::METADATA_SCRATCH_BYTES
}

/// @brief Return the mount-lifetime transaction arena size.
/// @return Required writable bytes passed to writer initialization.
#[no_mangle]
pub extern "C" fn relief_ntfs_batch_size() -> usize {
    batch::BATCH_BYTES
}

/// @brief Return the maximum supported stream write request.
/// @return Maximum number of bytes accepted by one writer call.
#[no_mangle]
pub extern "C" fn relief_ntfs_max_write() -> usize {
    resident_writer::MAX_WRITE
}

/// @brief Encode Linux IDs using the interoperable Unix SID authority.
/// @param group Select the group authority when true.
/// @param id Linux UID or GID.
/// @return Textual SID, with the root identities used by native recovery.
fn sid(group: bool, id: u32) -> String {
    match (group, id) {
        (false, 0) => "S-1-5-32-544".into(),
        (true, 0) => "S-1-5-18".into(),
        _ => format!("S-1-22-{}-{id}", if group { 2 } else { 1 }),
    }
}

/// @brief Initialize a short-lived map for creation and privileged ownership edits.
/// @param output Aligned storage of ntfs_rs_sidmap_size bytes, exclusively borrowed.
/// @param uid Owner UID to include alongside root.
/// @param gid Group GID to include alongside root.
/// @return Zero on success or negative errno for invalid identities.
#[no_mangle]
pub unsafe extern "C" fn relief_ntfs_mapping(output: *mut c_void, uid: u32, gid: u32) -> i32 {
    if output.is_null() || uid == u32::MAX || gid == u32::MAX {
        return -22;
    }
    let mut text = "u:0:S-1-5-32-544:security+restore+take-ownership;g:0:S-1-5-18".to_string();
    if uid != 0 {
        text.push_str(&format!(";u:{uid}:{}", sid(false, uid)));
    }
    if gid != 0 {
        text.push_str(&format!(";g:{gid}:{}", sid(true, gid)));
    }
    // SAFETY: C lends suitably aligned, exclusively accessible map storage.
    unsafe { std::ptr::write(output.cast::<CompiledSidMap>(), CompiledSidMap::empty()) };
    let map = unsafe { &mut *output.cast::<CompiledSidMap>() };
    match map.initialize(&text) {
        Ok(()) => 0,
        Err(_) => -22,
    }
}

/// @brief Translate an interoperable Unix SID or a native root SID.
/// @param raw Validated binary SID, or no SID.
/// @param group Select GID interpretation.
/// @return Linux ID, using overflow ID 65534 for unmapped Windows principals.
fn linux_id(raw: Option<&[u8]>, group: bool) -> u32 {
    let Some(raw) = raw else { return 65534 };
    if (!group && raw == security::ADMINISTRATORS_SID) || (group && raw == security::SYSTEM_SID) {
        return 0;
    }
    if raw.len() == 16 && raw[..8] == [1, 2, 0, 0, 0, 0, 0, 22]
        && raw[8..12] == (if group { 2_u32 } else { 1 }).to_le_bytes()
    {
        return u32::from_le_bytes(raw[12..16].try_into().unwrap());
    }
    65534
}

/// @brief Decode ownership and legacy rwx permissions from a native descriptor.
/// @param data Readable validated descriptor bytes.
/// @param length Number of descriptor bytes.
/// @param owners Writable pair receiving UID and GID.
/// @param mode Writable legacy permission bits, used when $LXMOD is absent.
/// @return Zero or negative errno. Unsupported policy is propagated.
#[no_mangle]
pub unsafe extern "C" fn relief_ntfs_security(
    data: *const u8, length: usize, owners: *mut u32, mode: *mut u32,
) -> i32 {
    if data.is_null() || owners.is_null() || mode.is_null() || length < 20 || length > 0x20000 {
        return -22;
    }
    let descriptor = match security::SecurityDescriptor::parse(unsafe { std::slice::from_raw_parts(data, length) }) {
        Ok(descriptor) => descriptor,
        Err(_) => return -22,
    };
    let owner = descriptor.owner.map(|sid| sid.raw());
    let group = descriptor.group.map(|sid| sid.raw());
    const EVERYONE: [u8; 12] = [1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0];
    const AUTHENTICATED: [u8; 12] = [1, 1, 0, 0, 0, 0, 0, 5, 11, 0, 0, 0];
    const NOBODY: [u8; 12] = [1, 1, 0, 0, 0, 0, 0, 5, 7, 0, 0, 0];
    let mut permissions = 0;
    for class in 0..3 {
        let mut groups = vec![security::TokenSid { sid: &EVERYONE, deny_only: false },
                              security::TokenSid { sid: &AUTHENTICATED, deny_only: false }];
        if class != 2 {
            if let Some(sid) = group {
                groups.push(security::TokenSid { sid, deny_only: false });
            }
        }
        let token = security::FileAccessToken {
            user: if class == 0 { owner.unwrap_or(&NOBODY) } else { &NOBODY },
            groups: &groups,
        };
        for (right, bit) in [(1, 4), (2, 2), (0x20, 1)] {
            match descriptor.check_file_access(&token, right) {
                Ok(true) => permissions |= bit << ((2 - class) * 3),
                Ok(false) => (),
                Err(_) => return -95,
            }
        }
    }
    unsafe {
        owners.write(linux_id(owner, false));
        owners.add(1).write(linux_id(group, true));
        mode.write(permissions);
    }
    0
}

/// @brief Check a legacy Windows descriptor against current Unix credentials.
/// @param data Readable self-relative security descriptor.
/// @param length Descriptor byte count.
/// @param uid Requesting Linux UID.
/// @param gids Readable Linux primary and supplementary groups.
/// @param count Number of group IDs.
/// @param requested Native FILE_READ_DATA, FILE_WRITE_DATA and FILE_EXECUTE bits.
/// @return Zero when allowed or negative errno for denial or unsupported policy.
#[no_mangle]
pub unsafe extern "C" fn relief_ntfs_access(
    data: *const u8, length: usize, uid: u32, gids: *const u32, count: usize, requested: u32,
) -> i32 {
    if data.is_null() || gids.is_null() || !(20..=0x20000).contains(&length) || count > 65537 {
        return -22;
    }
    let descriptor = match security::SecurityDescriptor::parse(unsafe { std::slice::from_raw_parts(data, length) }) {
        Ok(descriptor) => descriptor,
        Err(_) => return -22,
    };
    // The Unix SID authority has two subauthorities, the identity class and ID.
    let encode = |group: bool, id: u32| -> Vec<u8> {
        if id == 0 {
            return if group { security::SYSTEM_SID.as_slice() } else { security::ADMINISTRATORS_SID.as_slice() }.to_vec();
        }
        let mut sid = vec![1, 2, 0, 0, 0, 0, 0, 22];
        sid.extend_from_slice(&(if group { 2_u32 } else { 1 }).to_le_bytes());
        sid.extend_from_slice(&id.to_le_bytes());
        sid
    };
    let user = encode(false, uid);
    let mut identities: Vec<Vec<u8>> = unsafe { std::slice::from_raw_parts(gids, count) }
        .iter().map(|&gid| encode(true, gid)).collect();
    identities.push(vec![1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0]);
    identities.push(vec![1, 1, 0, 0, 0, 0, 0, 5, 11, 0, 0, 0]);
    let groups: Vec<_> = identities.iter()
        .map(|sid| security::TokenSid { sid, deny_only: false }).collect();
    match descriptor.check_file_access(&security::FileAccessToken { user: &user, groups: &groups }, requested) {
        Ok(true) => 0,
        Ok(false) => -13,
        Err(_) => -95,
    }
}
