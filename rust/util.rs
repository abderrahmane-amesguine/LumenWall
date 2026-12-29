use windows::core::{PCWSTR, PWSTR};
use windows::Win32::Foundation::{LocalFree, HLOCAL};

/// Encode a Rust string as a NUL-terminated UTF-16 buffer for Win32 calls.
pub fn wide(text: &str) -> Vec<u16> {
    text.encode_utf16().chain(std::iter::once(0)).collect()
}

/// Read a UTF-16 buffer, stopping at the first NUL, into a Rust string.
pub fn from_wide(buffer: &[u16]) -> String {
    let len = buffer.iter().position(|&c| c == 0).unwrap_or(buffer.len());
    String::from_utf16_lossy(&buffer[..len])
}

/// Create a PCWSTR from a UTF-16 buffer. The buffer must outlive the PCWSTR use.
pub fn pcwstr(buffer: &[u16]) -> PCWSTR {
    PCWSTR(buffer.as_ptr())
}

pub fn hresult_message(operation: &str, hr: windows::core::HRESULT) -> String {
    format!("{} failed (HRESULT 0x{:08X}).", operation, hr.0 as u32)
}

pub fn windows_error_message(code: u32) -> String {
    use windows::Win32::System::Diagnostics::Debug::FormatMessageW;
    use windows::Win32::System::Diagnostics::Debug::{
        FORMAT_MESSAGE_ALLOCATE_BUFFER, FORMAT_MESSAGE_FROM_SYSTEM, FORMAT_MESSAGE_IGNORE_INSERTS,
    };
    unsafe {
        let mut buffer: *mut u16 = std::ptr::null_mut();
        let length = FormatMessageW(
            FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
            None,
            code,
            0,
            PWSTR(buffer),
            0,
            None,
        );
        let mut message = String::new();
        if length > 0 && !buffer.is_null() {
            message = from_wide(std::slice::from_raw_parts(buffer, length as usize));
            while message.ends_with(['\r', '\n', ' ', '.']) {
                message.pop();
            }
        }
        if !buffer.is_null() {
            let _ = LocalFree(Some(HLOCAL(buffer as *mut core::ffi::c_void)));
        }
        if message.is_empty() {
            message = format!("Windows error {}", code);
        }
        message
    }
}

/// Case-insensitive comparison used throughout the app for paths and names.
pub fn ieq(a: &str, b: &str) -> bool {
    a.to_lowercase() == b.to_lowercase()
}

pub fn trim_whitespace(value: &str) -> &str {
    value.trim_matches(|c: char| c == ' ' || c == '\t' || c == '\r' || c == '\n')
}

pub fn file_name_from_path(path: &str) -> &str {
    match path.rfind(['\\', '/']) {
        Some(index) => &path[index + 1..],
        None => path,
    }
}

pub fn directory_from_path(path: &str) -> &str {
    match path.rfind(['\\', '/']) {
        Some(index) => &path[..index],
        None => "",
    }
}

pub fn split_file_name(file_name: &str) -> (&str, &str) {
    match file_name.rfind('.') {
        Some(dot) if dot > 0 => (&file_name[..dot], &file_name[dot..]),
        _ => (file_name, ""),
    }
}

pub fn parse_bool_text(value: &str, fallback: bool) -> bool {
    if value.is_empty() {
        return fallback;
    }
    !(ieq(value, "0") || ieq(value, "false") || ieq(value, "no") || ieq(value, "off"))
}

pub fn tick_count64() -> u64 {
    unsafe { windows::Win32::System::SystemInformation::GetTickCount64() }
}
