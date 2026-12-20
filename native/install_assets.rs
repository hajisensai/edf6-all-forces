//! RT_RCDATA in the running installer. Windows owns this read-only view
//! until process exit. Only the archive directory and requested members
//! need to be paged in, even in a spawned worker.
use std::ffi::c_void;
type Handle = *mut c_void;

#[link(name = "kernel32")]
extern "system" {
    fn FindResourceW(module: Handle, name: *const u16, kind: *const u16) -> Handle;
    fn SizeofResource(module: Handle, info: Handle) -> u32;
    fn LoadResource(module: Handle, info: Handle) -> Handle;
    fn LockResource(resource: Handle) -> *const u8;
}

#[no_mangle]
pub unsafe extern "C" fn edf_assets_v1(size: *mut u32) -> *const u8 {
    let exe = std::ptr::null_mut();
    let info = FindResourceW(exe, 601usize as *const u16, 10usize as *const u16);
    if info.is_null() {
        return std::ptr::null();
    }
    let data = LoadResource(exe, info);
    if data.is_null() {
        return std::ptr::null();
    }
    *size = SizeofResource(exe, info);
    LockResource(data)
}
