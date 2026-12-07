//! Windows platform integration: DPAPI-protected master key, login autostart (HKCU Run),
//! single-instance guard, toast-notification identity (AppUserModelID), console attach
//! for `--version`, and native window show/hide/flash helpers.
//!
//! Non-Windows builds get inert stubs so the crate still type-checks on Linux (where the
//! Windows-only constants below are legitimately unused).
#![cfg_attr(not(windows), allow(dead_code))]

use std::path::{Path, PathBuf};

use zeroize::{Zeroize, Zeroizing};

#[cfg(windows)]
use librelinkup_core::event_log::log_error;

/// Matches the Linux app id and the AppUserModelID set on the installer's Start Menu shortcut.
pub const APP_USER_MODEL_ID: &str = "io.github.russellmilliner.LibreLinkUpDesktop";
pub const APP_DISPLAY_NAME: &str = "LibreLinkUp Rust Desktop";
pub const MAIN_WINDOW_TITLE: &str = "LibreLinkUp Rust Desktop";
const RUN_VALUE_NAME: &str = "LibreLinkUpDesktop";
const SINGLE_INSTANCE_MUTEX: &str =
    "Local\\io.github.russellmilliner.LibreLinkUpDesktop.SingleInstance";

#[cfg(windows)]
fn wide(s: &str) -> Vec<u16> {
    use std::os::windows::ffi::OsStrExt;
    std::ffi::OsStr::new(s)
        .encode_wide()
        .chain(std::iter::once(0))
        .collect()
}

/// Hardens DLL search order (`LOAD_LIBRARY_SEARCH_SYSTEM32`) and registers with Windows
/// Restart Manager so silent installer upgrades can restart the application cleanly.
#[cfg(windows)]
pub fn harden_process_startup() {
    use windows_sys::Win32::System::LibraryLoader::{
        LOAD_LIBRARY_SEARCH_SYSTEM32, SetDefaultDllDirectories,
    };
    use windows_sys::Win32::System::Recovery::RegisterApplicationRestart;

    unsafe {
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
        let cmdline = wide("--minimized");
        RegisterApplicationRestart(cmdline.as_ptr(), 0);
    }
}

#[cfg(not(windows))]
pub fn harden_process_startup() {}

/// File holding the DPAPI-protected random master key used to encrypt credentials.
pub fn dpapi_master_key_path() -> PathBuf {
    librelinkup_core::paths::config_dir().join("master.dpapi")
}

const MAX_DPAPI_KEY_FILE_BYTES: u64 = 64 * 1024;

/// Returns the credential/PHI-encryption master secret at `key_path`, creating and
/// DPAPI-protecting a new random key on first use while refusing to rotate if any path in
/// `guarded_vaults` already exists (Invariant I-5).
pub fn load_or_create_master_secret_at(
    key_path: &Path,
    guarded_vaults: &[&Path],
) -> Result<Zeroizing<Vec<u8>>, String> {
    if key_path.exists() {
        let meta = std::fs::metadata(key_path)
            .map_err(|e| format!("Failed to inspect DPAPI master key: {e}"))?;
        if meta.len() > MAX_DPAPI_KEY_FILE_BYTES {
            return Err(format!(
                "DPAPI master key file exceeds {} byte safety limit",
                MAX_DPAPI_KEY_FILE_BYTES
            ));
        }
        let mut blob =
            std::fs::read(key_path).map_err(|e| format!("Failed to read DPAPI master key: {e}"))?;
        if blob.len() as u64 > MAX_DPAPI_KEY_FILE_BYTES {
            blob.zeroize();
            return Err(format!(
                "DPAPI master key file exceeds {} byte safety limit",
                MAX_DPAPI_KEY_FILE_BYTES
            ));
        }
        let res = dpapi_unprotect(&blob).map(Zeroizing::new);
        blob.zeroize();
        return res;
    }
    // Fail closed (Invariant I-5): never rotate the master key when any encrypted
    // vault (credentials, medications, or 90-day glucose history) already exists.
    if guarded_vaults.iter().any(|p| p.exists()) {
        return Err(
            "An encrypted vault exists (credentials, medications, or glucose history) \
             but its DPAPI master key is missing (was the profile copied from another \
             machine or user account?). Refusing to create a new key, which would make \
             existing encrypted health data permanently unreadable."
                .to_string(),
        );
    }
    let mut key = librelinkup_core::crypto::generate_random_key()?;
    let protect_res = dpapi_protect(&key);
    let out = Zeroizing::new(key.to_vec());
    key.zeroize();
    let blob = protect_res?;
    librelinkup_core::paths::write_file_atomic_0600(key_path, &blob)
        .map_err(|e| format!("Failed to write master key: {e}"))?;
    Ok(out)
}

/// Returns the credential-encryption master secret, creating and DPAPI-protecting a new
/// random key on first use. DPAPI binds the key to the current Windows user account, so the
/// vault cannot be decrypted by other users or after copying it to another machine.
pub fn load_or_create_master_secret() -> Result<Zeroizing<Vec<u8>>, String> {
    let key_path = dpapi_master_key_path();
    let creds = librelinkup_core::paths::credentials_file_path();
    let meds = librelinkup_core::paths::medications_file_path();
    let hist = librelinkup_core::paths::glucose_history_file_path();
    load_or_create_master_secret_at(&key_path, &[&creds, &meds, &hist])
}

#[cfg(windows)]
pub fn dpapi_protect(data: &[u8]) -> Result<Vec<u8>, String> {
    use windows_sys::Win32::Security::Cryptography::{
        CRYPT_INTEGER_BLOB, CRYPTPROTECT_UI_FORBIDDEN, CryptProtectData,
    };
    let cb_data = u32::try_from(data.len())
        .map_err(|_| "DPAPI input exceeds maximum u32 length".to_string())?;
    let input = CRYPT_INTEGER_BLOB {
        cbData: cb_data,
        pbData: data.as_ptr() as *mut u8,
    };
    let mut output = CRYPT_INTEGER_BLOB {
        cbData: 0,
        pbData: std::ptr::null_mut(),
    };
    let description = wide("LibreLinkUp credential key");
    let ok = unsafe {
        CryptProtectData(
            &input,
            description.as_ptr(),
            std::ptr::null(),
            std::ptr::null(),
            std::ptr::null(),
            CRYPTPROTECT_UI_FORBIDDEN,
            &mut output,
        )
    };
    if ok == 0 {
        return Err("CryptProtectData failed".into());
    }
    Ok(take_blob(output))
}

#[cfg(windows)]
pub fn dpapi_unprotect(data: &[u8]) -> Result<Vec<u8>, String> {
    use windows_sys::Win32::Security::Cryptography::{
        CRYPT_INTEGER_BLOB, CRYPTPROTECT_UI_FORBIDDEN, CryptUnprotectData,
    };
    let cb_data = u32::try_from(data.len())
        .map_err(|_| "DPAPI ciphertext exceeds maximum u32 length".to_string())?;
    let input = CRYPT_INTEGER_BLOB {
        cbData: cb_data,
        pbData: data.as_ptr() as *mut u8,
    };
    let mut output = CRYPT_INTEGER_BLOB {
        cbData: 0,
        pbData: std::ptr::null_mut(),
    };
    let ok = unsafe {
        CryptUnprotectData(
            &input,
            std::ptr::null_mut(),
            std::ptr::null(),
            std::ptr::null(),
            std::ptr::null(),
            CRYPTPROTECT_UI_FORBIDDEN,
            &mut output,
        )
    };
    if ok == 0 {
        return Err(
            "CryptUnprotectData failed (vault belongs to another user or is corrupt)".into(),
        );
    }
    Ok(take_blob(output))
}

#[cfg(windows)]
fn take_blob(blob: windows_sys::Win32::Security::Cryptography::CRYPT_INTEGER_BLOB) -> Vec<u8> {
    use std::mem::DropGuard;
    use windows_sys::Win32::Foundation::LocalFree;
    let guard = DropGuard::new(blob, |b| {
        if !b.pbData.is_null() {
            if b.cbData > 0 {
                let s = unsafe { std::slice::from_raw_parts_mut(b.pbData, b.cbData as usize) };
                s.zeroize();
            }
            unsafe { LocalFree(b.pbData as _) };
        }
    });
    if guard.pbData.is_null() || guard.cbData == 0 {
        return Vec::new();
    }
    let slice = unsafe { std::slice::from_raw_parts(guard.pbData, guard.cbData as usize) };
    slice.to_vec()
}

#[cfg(not(windows))]
pub fn dpapi_protect(data: &[u8]) -> Result<Vec<u8>, String> {
    Ok(data.to_vec())
}

#[cfg(not(windows))]
pub fn dpapi_unprotect(data: &[u8]) -> Result<Vec<u8>, String> {
    Ok(data.to_vec())
}

// ----------------------------------------------------------------------------------------
// Autostart (HKCU\Software\Microsoft\Windows\CurrentVersion\Run)
// ----------------------------------------------------------------------------------------

#[cfg(windows)]
const RUN_KEY: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";

#[cfg(windows)]
pub fn set_autostart(enabled: bool, start_minimized: bool) -> Result<(), String> {
    use windows_sys::Win32::System::Registry::{
        HKEY_CURRENT_USER, REG_SZ, RegDeleteKeyValueW, RegSetKeyValueW,
    };
    let key = wide(RUN_KEY);
    let name = wide(RUN_VALUE_NAME);
    if !enabled {
        let rc = unsafe { RegDeleteKeyValueW(HKEY_CURRENT_USER, key.as_ptr(), name.as_ptr()) };
        // ERROR_FILE_NOT_FOUND (2) just means it was already disabled.
        return if rc == 0 || rc == 2 {
            Ok(())
        } else {
            Err(format!("RegDeleteKeyValueW failed ({rc})"))
        };
    }
    let exe = std::env::current_exe().map_err(|e| e.to_string())?;
    let mut command = format!("\"{}\"", exe.display());
    if start_minimized {
        command.push_str(" --minimized");
    }
    let data = wide(&command);
    let rc = unsafe {
        RegSetKeyValueW(
            HKEY_CURRENT_USER,
            key.as_ptr(),
            name.as_ptr(),
            REG_SZ,
            data.as_ptr() as *const _,
            (data.len() * 2) as u32,
        )
    };
    if rc == 0 {
        Ok(())
    } else {
        Err(format!("RegSetKeyValueW failed ({rc})"))
    }
}

#[cfg(windows)]
pub fn is_autostart_registered() -> bool {
    use windows_sys::Win32::System::Registry::{HKEY_CURRENT_USER, RRF_RT_REG_SZ, RegGetValueW};
    let key = wide(RUN_KEY);
    let name = wide(RUN_VALUE_NAME);
    let mut size: u32 = 0;
    let rc = unsafe {
        RegGetValueW(
            HKEY_CURRENT_USER,
            key.as_ptr(),
            name.as_ptr(),
            RRF_RT_REG_SZ,
            std::ptr::null_mut(),
            std::ptr::null_mut(),
            &mut size,
        )
    };
    rc == 0
}

#[cfg(not(windows))]
pub fn set_autostart(_enabled: bool, _start_minimized: bool) -> Result<(), String> {
    Ok(())
}

#[cfg(not(windows))]
pub fn is_autostart_registered() -> bool {
    false
}

// ----------------------------------------------------------------------------------------
// Toast notification identity
// ----------------------------------------------------------------------------------------

/// Registers the AppUserModelID for this process and under
/// `HKCU\Software\Classes\AppUserModelId\<id>` (DisplayName + IconUri) so Windows toast
/// notifications show "LibreLinkUp Rust Desktop" with our icon, even for the portable exe.
#[cfg(windows)]
pub fn register_notification_identity(icon_png: &[u8]) {
    use windows_sys::Win32::System::Registry::{HKEY_CURRENT_USER, REG_SZ, RegSetKeyValueW};
    use windows_sys::Win32::UI::Shell::SetCurrentProcessExplicitAppUserModelID;

    let id = wide(APP_USER_MODEL_ID);
    unsafe { SetCurrentProcessExplicitAppUserModelID(id.as_ptr()) };

    let icon_path = librelinkup_core::paths::data_dir().join("notification-icon.png");
    let _ = std::fs::write(&icon_path, icon_png);

    let key = wide(&format!(
        "Software\\Classes\\AppUserModelId\\{APP_USER_MODEL_ID}"
    ));
    for (name, value) in [
        ("DisplayName", APP_DISPLAY_NAME.to_string()),
        ("IconUri", icon_path.display().to_string()),
    ] {
        let n = wide(name);
        let v = wide(&value);
        unsafe {
            RegSetKeyValueW(
                HKEY_CURRENT_USER,
                key.as_ptr(),
                n.as_ptr(),
                REG_SZ,
                v.as_ptr() as *const _,
                (v.len() * 2) as u32,
            );
        }
    }
}

#[cfg(not(windows))]
pub fn register_notification_identity(_icon_png: &[u8]) {}

// ----------------------------------------------------------------------------------------
// Single instance
// ----------------------------------------------------------------------------------------

/// Holds the named mutex for the lifetime of the process.
pub struct SingleInstance {
    #[cfg(windows)]
    _handle: windows_sys::Win32::Foundation::HANDLE,
}

#[cfg(windows)]
impl Drop for SingleInstance {
    fn drop(&mut self) {
        if !self._handle.is_null() {
            unsafe {
                windows_sys::Win32::Foundation::CloseHandle(self._handle);
            }
            self._handle = std::ptr::null_mut();
        }
    }
}

/// Returns `None` if another instance is already running (and brings it to the front).
#[cfg(windows)]
pub fn acquire_single_instance() -> Option<SingleInstance> {
    use windows_sys::Win32::Foundation::{CloseHandle, ERROR_ALREADY_EXISTS, GetLastError};
    use windows_sys::Win32::System::Threading::CreateMutexW;
    let name = wide(SINGLE_INSTANCE_MUTEX);
    let handle = unsafe { CreateMutexW(std::ptr::null(), 0, name.as_ptr()) };
    if handle.is_null() {
        // Mutex creation failed (e.g. a restricted desktop): do not silently claim that this
        // is the only instance. Log and continue - a duplicate window is far less harmful
        // than an app that refuses to start.
        log_error(
            "SYSTEM",
            "CreateMutexW failed; single-instance guard is disabled for this process.",
        );
        return Some(SingleInstance { _handle: handle });
    }
    if unsafe { GetLastError() } == ERROR_ALREADY_EXISTS {
        unsafe { CloseHandle(handle) };
        activate_existing_instance();
        return None;
    }
    Some(SingleInstance { _handle: handle })
}

#[cfg(not(windows))]
pub fn acquire_single_instance() -> Option<SingleInstance> {
    Some(SingleInstance {})
}

#[cfg(windows)]
fn activate_existing_instance() {
    use windows_sys::Win32::UI::WindowsAndMessaging::FindWindowW;
    let title = wide(MAIN_WINDOW_TITLE);
    let hwnd = unsafe { FindWindowW(std::ptr::null(), title.as_ptr()) };
    if !hwnd.is_null() {
        show_window(hwnd as isize, true);
    }
}

// ----------------------------------------------------------------------------------------
// Native window helpers (HWND stored as isize so it can cross threads)
// ----------------------------------------------------------------------------------------

#[cfg(windows)]
pub fn show_window(hwnd: isize, visible: bool) {
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        SW_HIDE, SW_RESTORE, SW_SHOW, SetForegroundWindow, ShowWindow,
    };
    if hwnd == 0 {
        return;
    }
    let h = hwnd as windows_sys::Win32::Foundation::HWND;
    unsafe {
        if visible {
            ShowWindow(h, SW_SHOW);
            ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
        } else {
            ShowWindow(h, SW_HIDE);
        }
    }
}

#[cfg(not(windows))]
pub fn show_window(_hwnd: isize, _visible: bool) {}

/// Flashes the taskbar button / window caption until the window is focused.
#[cfg(windows)]
pub fn flash_window(hwnd: isize) {
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        FLASHW_ALL, FLASHW_TIMERNOFG, FLASHWINFO, FlashWindowEx,
    };
    if hwnd == 0 {
        return;
    }
    let info = FLASHWINFO {
        cbSize: std::mem::size_of::<FLASHWINFO>() as u32,
        hwnd: hwnd as windows_sys::Win32::Foundation::HWND,
        dwFlags: FLASHW_ALL | FLASHW_TIMERNOFG,
        uCount: 0,
        dwTimeout: 0,
    };
    unsafe { FlashWindowEx(&info) };
}

#[cfg(not(windows))]
pub fn flash_window(_hwnd: isize) {}

/// Configures whether the `"LibreLinkUp Overlay"` window appears on all Windows 10/11
/// Virtual Desktops (`WS_EX_TOOLWINDOW` set) or only the current Virtual Desktop.
#[cfg(windows)]
pub fn set_overlay_all_desktops(on_all_desktops: bool) {
    use windows_sys::Win32::System::Threading::GetCurrentProcessId;
    use windows_sys::Win32::UI::WindowsAndMessaging::{
        FindWindowW, GWL_EXSTYLE, GetWindowLongPtrW, GetWindowThreadProcessId, SWP_FRAMECHANGED,
        SWP_NOACTIVATE, SWP_NOMOVE, SWP_NOSIZE, SWP_NOZORDER, SetWindowLongPtrW, SetWindowPos,
        WS_EX_TOOLWINDOW,
    };
    let title = wide("LibreLinkUp Overlay");
    let hwnd = unsafe { FindWindowW(std::ptr::null(), title.as_ptr()) };
    if hwnd.is_null() {
        return;
    }
    let mut owner_pid = 0u32;
    unsafe {
        GetWindowThreadProcessId(hwnd, &mut owner_pid);
        if owner_pid != GetCurrentProcessId() {
            return;
        }
    }
    unsafe {
        let cur = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        let want = if on_all_desktops {
            cur | (WS_EX_TOOLWINDOW as isize)
        } else {
            cur & !(WS_EX_TOOLWINDOW as isize)
        };
        if want != cur {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want);
            SetWindowPos(
                hwnd,
                std::ptr::null_mut(),
                0,
                0,
                0,
                0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED,
            );
        }
    }
}

#[cfg(not(windows))]
pub fn set_overlay_all_desktops(_on_all_desktops: bool) {}

// ----------------------------------------------------------------------------------------
// Console output for --version / --help (GUI-subsystem exe has no console by default)
// ----------------------------------------------------------------------------------------

#[cfg(windows)]
pub fn attach_parent_console() {
    use windows_sys::Win32::System::Console::{ATTACH_PARENT_PROCESS, AttachConsole};
    // SAFETY: Attaching to a parent console if one exists is process-global and idempotent.
    unsafe { AttachConsole(ATTACH_PARENT_PROCESS) };
}

#[cfg(not(windows))]
pub fn attach_parent_console() {}

// ----------------------------------------------------------------------------------------
// Desktop activity / lock / idle detection
// ----------------------------------------------------------------------------------------

/// Returns `true` when `idle_ms` meets or exceeds a positive `idle_timeout_minutes`.
/// `idle_timeout_minutes == 0` disables idle-time expiration (locked/inactive desktop only).
pub fn is_idle_exceeded(idle_ms: u32, idle_timeout_minutes: u32) -> bool {
    idle_timeout_minutes > 0 && u64::from(idle_ms) >= u64::from(idle_timeout_minutes) * 60_000
}

/// Returns `true` when the interactive Windows desktop session is unlocked, active on the default
/// input desktop, and has seen user input more recently than `idle_timeout_minutes` (if > 0).
#[cfg(windows)]
pub fn is_desktop_active(idle_timeout_minutes: u32) -> bool {
    use windows_sys::Win32::System::StationsAndDesktops::{
        CloseDesktop, DESKTOP_READOBJECTS, GetUserObjectInformationW, OpenInputDesktop, UOI_NAME,
    };
    use windows_sys::Win32::System::SystemInformation::GetTickCount;
    use windows_sys::Win32::UI::Input::KeyboardAndMouse::{GetLastInputInfo, LASTINPUTINFO};
    use windows_sys::Win32::UI::Shell::{QUNS_NOT_PRESENT, SHQueryUserNotificationState};

    let mut quns = 0i32;
    // SAFETY: `quns` is a valid out-pointer to `QUERY_USER_NOTIFICATION_STATE`.
    let hr = unsafe { SHQueryUserNotificationState(&mut quns) };
    if hr == 0 && quns == QUNS_NOT_PRESENT {
        return false;
    }

    // SAFETY: Queries the current input desktop handle for read-only name inspection and closes it.
    let hdesk = unsafe { OpenInputDesktop(0, 0, DESKTOP_READOBJECTS) };
    if hdesk.is_null() {
        return false;
    }
    let mut name_buf = [0u16; 64];
    let mut needed: u32 = 0;
    // SAFETY: `name_buf` is a stack UTF-16 buffer of exact byte length passed in `nLength`.
    let ok = unsafe {
        GetUserObjectInformationW(
            hdesk,
            UOI_NAME,
            name_buf.as_mut_ptr() as *mut _,
            std::mem::size_of_val(&name_buf) as u32,
            &mut needed,
        )
    };
    // SAFETY: `hdesk` is a valid non-null HDESK returned by `OpenInputDesktop`.
    unsafe { CloseDesktop(hdesk) };
    if ok == 0 {
        return false;
    }
    let u16_len = (needed as usize / 2).min(name_buf.len());
    let desktop_name = String::from_utf16_lossy(&name_buf[..u16_len]);
    if !desktop_name
        .trim_end_matches('\0')
        .eq_ignore_ascii_case("Default")
    {
        return false;
    }

    if idle_timeout_minutes > 0 {
        let mut lii = LASTINPUTINFO {
            cbSize: std::mem::size_of::<LASTINPUTINFO>() as u32,
            dwTime: 0,
        };
        // SAFETY: `lii.cbSize` is initialized to the exact struct size per Win32 contract.
        if unsafe { GetLastInputInfo(&mut lii) } != 0 {
            // SAFETY: `GetTickCount()` has no preconditions and matches `LASTINPUTINFO::dwTime`.
            let now_ms = unsafe { GetTickCount() };
            let idle_ms = now_ms.wrapping_sub(lii.dwTime);
            if is_idle_exceeded(idle_ms, idle_timeout_minutes) {
                return false;
            }
        }
    }

    true
}

#[cfg(not(windows))]
pub fn is_desktop_active(_idle_timeout_minutes: u32) -> bool {
    true
}

#[cfg(test)]
mod tests {
    use super::is_idle_exceeded;

    #[test]
    fn idle_threshold_checks_minutes_cleanly() {
        assert!(!is_idle_exceeded(u32::MAX, 0));
        assert!(!is_idle_exceeded(59_999, 1));
        assert!(is_idle_exceeded(60_000, 1));
        assert!(!is_idle_exceeded(599_999, 10));
        assert!(is_idle_exceeded(600_000, 10));
    }
}
