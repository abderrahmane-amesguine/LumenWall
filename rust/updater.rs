use crate::util::{pcwstr, wide, windows_error_message};
use std::ffi::c_void;
use std::io::{Read, Write};
use std::os::windows::process::CommandExt;
use std::process::Command;
use windows::core::{w, PCWSTR};
use windows::Win32::Foundation::GetLastError;
use windows::Win32::Networking::WinHttp::*;
use windows::Win32::UI::Shell::ShellExecuteW;
use windows::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;

const REPO_OWNER: &str = "abderrahmane-amesguine";
const REPO_NAME: &str = "LumenWall";

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
pub struct SemanticVersion {
    pub major: i32,
    pub minor: i32,
    pub patch: i32,
}

#[derive(Clone, Default, Debug)]
pub struct UpdateInfo {
    pub check_succeeded: bool,
    pub update_available: bool,
    pub current_version: String,
    pub latest_version: String,
    pub release_url: String,
    pub exe_url: String,
    pub sha256_url: String,
    pub setup_url: String,
    pub status_message: String,
}

#[derive(Clone, Default, Debug)]
pub struct UpdateInstallResult {
    pub success: bool,
    pub restart_pending: bool,
    pub message: String,
}

fn strip_version_prefix(version: &str) -> &str {
    version
        .strip_prefix('v')
        .or_else(|| version.strip_prefix('V'))
        .unwrap_or(version)
}

struct HttpResponse {
    status_code: u32,
    body: Vec<u8>,
    error_message: String,
}

fn crack_https_url(url: &str) -> Option<(String, u16, String)> {
    let rest = url.strip_prefix("https://")?;
    let (authority, path_part) = match rest.find('/') {
        Some(index) => (&rest[..index], &rest[index..]),
        None => (rest, ""),
    };
    let (host, port) = match authority.rfind(':') {
        Some(index) => {
            let port = authority[index + 1..].parse::<u16>().ok()?;
            (&authority[..index], port)
        }
        None => (authority, 443u16),
    };
    if host.is_empty() {
        return None;
    }
    let path_and_query = if path_part.is_empty() {
        "/".to_string()
    } else {
        path_part.to_string()
    };
    Some((host.to_string(), port, path_and_query))
}

fn winhttp_get_bytes(
    url: &str,
    accept_header: &str,
    user_agent: &str,
    mut output_file: Option<&mut std::fs::File>,
    max_memory_bytes: usize,
) -> HttpResponse {
    let mut response = HttpResponse {
        status_code: 0,
        body: Vec::new(),
        error_message: String::new(),
    };
    let Some((host, port, path_and_query)) = crack_https_url(url) else {
        response.error_message = "Invalid HTTPS URL.".into();
        return response;
    };

    unsafe {
        let agent_w = wide(user_agent);
        let session = WinHttpOpen(
            pcwstr(&agent_w),
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            PCWSTR::null(),
            PCWSTR::null(),
            0,
        );
        if session.is_null() {
            response.error_message = format!(
                "WinHttpOpen failed: {}",
                windows_error_message(GetLastError().0)
            );
            return response;
        }

        let _ = WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
        let redirect_policy: u32 = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        let _ = WinHttpSetOption(
            Some(session as *const c_void),
            WINHTTP_OPTION_REDIRECT_POLICY,
            Some(std::slice::from_raw_parts(
                &redirect_policy as *const u32 as *const u8,
                4,
            )),
        );

        let host_w = wide(&host);
        let connection = WinHttpConnect(session, pcwstr(&host_w), port, 0);
        if connection.is_null() {
            response.error_message = format!(
                "Could not connect to server: {}",
                windows_error_message(GetLastError().0)
            );
            let _ = WinHttpCloseHandle(session);
            return response;
        }

        let path_w = wide(&path_and_query);
        let request = WinHttpOpenRequest(
            connection,
            w!("GET"),
            pcwstr(&path_w),
            PCWSTR::null(),
            PCWSTR::null(),
            std::ptr::null(),
            WINHTTP_FLAG_SECURE,
        );
        if request.is_null() {
            response.error_message = format!(
                "WinHttpOpenRequest failed: {}",
                windows_error_message(GetLastError().0)
            );
            let _ = WinHttpCloseHandle(connection);
            let _ = WinHttpCloseHandle(session);
            return response;
        }

        let _ = WinHttpSetOption(
            Some(request as *const c_void),
            WINHTTP_OPTION_REDIRECT_POLICY,
            Some(std::slice::from_raw_parts(
                &redirect_policy as *const u32 as *const u8,
                4,
            )),
        );

        if !accept_header.is_empty() {
            let header = wide(&format!("Accept: {}\r\n", accept_header));
            let _ = WinHttpAddRequestHeaders(
                request,
                &header[..header.len() - 1],
                WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE,
            );
        }

        let sent = WinHttpSendRequest(request, None, None, 0, 0, 0).is_ok();
        let received = sent && WinHttpReceiveResponse(request, std::ptr::null_mut()).is_ok();
        if !received {
            response.error_message = format!(
                "Network request failed: {}",
                windows_error_message(GetLastError().0)
            );
            let _ = WinHttpCloseHandle(request);
            let _ = WinHttpCloseHandle(connection);
            let _ = WinHttpCloseHandle(session);
            return response;
        }

        let mut status_size = std::mem::size_of::<u32>() as u32;
        let _ = WinHttpQueryHeaders(
            request,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            PCWSTR::null(),
            Some(&mut response.status_code as *mut u32 as *mut c_void),
            &mut status_size,
            std::ptr::null_mut(),
        );

        let mut buffer = vec![0u8; 32768];
        loop {
            let mut available: u32 = 0;
            if WinHttpQueryDataAvailable(request, &mut available).is_err() {
                response.error_message = format!(
                    "Failed while reading server response: {}",
                    windows_error_message(GetLastError().0)
                );
                break;
            }
            if available == 0 {
                break;
            }
            while available > 0 {
                let chunk = available.min(buffer.len() as u32);
                let mut read: u32 = 0;
                if WinHttpReadData(
                    request,
                    buffer.as_mut_ptr() as *mut c_void,
                    chunk,
                    &mut read,
                )
                .is_err()
                {
                    response.error_message = format!(
                        "Failed while downloading data: {}",
                        windows_error_message(GetLastError().0)
                    );
                    available = 0;
                    break;
                }
                if read == 0 {
                    available = 0;
                    break;
                }
                let bytes = &buffer[..read as usize];
                if let Some(file) = output_file.as_deref_mut() {
                    if (200..300).contains(&response.status_code) {
                        if let Err(error) = file.write_all(bytes) {
                            response.error_message =
                                format!("Could not write downloaded file: {}", error);
                            available = 0;
                            break;
                        }
                    }
                } else if response.body.len() + bytes.len() <= max_memory_bytes {
                    response.body.extend_from_slice(bytes);
                }
                available -= read;
            }
            if !response.error_message.is_empty() {
                break;
            }
        }

        let _ = WinHttpCloseHandle(request);
        let _ = WinHttpCloseHandle(connection);
        let _ = WinHttpCloseHandle(session);
    }
    response
}

fn parse_json_string_at(json: &[u8], pos: &mut usize) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    if *pos >= json.len() || json[*pos] != b'"' {
        return None;
    }
    *pos += 1;
    while *pos < json.len() {
        let ch = json[*pos];
        *pos += 1;
        if ch == b'"' {
            return Some(out);
        }
        if ch == b'\\' {
            if *pos >= json.len() {
                return None;
            }
            let esc = json[*pos];
            *pos += 1;
            match esc {
                b'"' => out.push(b'"'),
                b'\\' => out.push(b'\\'),
                b'/' => out.push(b'/'),
                b'b' => out.push(8),
                b'f' => out.push(12),
                b'n' => out.push(b'\n'),
                b'r' => out.push(b'\r'),
                b't' => out.push(b'\t'),
                b'u' => {
                    if *pos + 4 <= json.len() {
                        *pos += 4;
                        out.push(b'?');
                    }
                }
                other => out.push(other),
            }
        } else {
            out.push(ch);
        }
    }
    None
}

fn skip_whitespace(json: &[u8], mut pos: usize) -> usize {
    while pos < json.len() && matches!(json[pos], b' ' | b'\t' | b'\r' | b'\n') {
        pos += 1;
    }
    pos
}

fn find_json_string_property(
    json: &[u8],
    start_pos: usize,
    end_pos: usize,
    key: &str,
    value: &mut Vec<u8>,
) -> bool {
    let mut pos = start_pos;
    while pos < end_pos {
        if json[pos] == b'"' {
            let mut after = pos;
            let Some(parsed_key) = parse_json_string_at(json, &mut after) else {
                return false;
            };
            let after_key = skip_whitespace(json, after);
            if after_key < end_pos && json[after_key] == b':' {
                let val_pos = skip_whitespace(json, after_key + 1);
                if parsed_key == key.as_bytes() && val_pos < end_pos && json[val_pos] == b'"' {
                    let mut value_pos = val_pos;
                    return match parse_json_string_at(json, &mut value_pos) {
                        Some(bytes) => {
                            *value = bytes;
                            true
                        }
                        None => false,
                    };
                }
            }
            pos = after.max(pos + 1);
        } else {
            pos += 1;
        }
    }
    false
}

fn parse_release_assets(json: &[u8], info: &mut UpdateInfo) {
    let Some(assets_key) = find_subslice(json, b"\"assets\"") else {
        return;
    };
    let Some(array_start_rel) = json[assets_key..].iter().position(|&c| c == b'[') else {
        return;
    };
    let array_start = assets_key + array_start_rel;

    let mut depth = 0i32;
    let mut in_string = false;
    let mut escaped = false;
    let mut array_end = None;
    for (i, &ch) in json.iter().enumerate().skip(array_start) {
        if in_string {
            if escaped {
                escaped = false;
            } else if ch == b'\\' {
                escaped = true;
            } else if ch == b'"' {
                in_string = false;
            }
            continue;
        }
        if ch == b'"' {
            in_string = true;
        } else if ch == b'[' {
            depth += 1;
        } else if ch == b']' {
            depth -= 1;
            if depth == 0 {
                array_end = Some(i);
                break;
            }
        }
    }
    let Some(array_end) = array_end else {
        return;
    };

    let mut pos = array_start + 1;
    while pos < array_end {
        let Some(rel) = find_subslice(&json[pos..array_end], b"\"browser_download_url\"") else {
            break;
        };
        let url_key_pos = pos + rel;
        if url_key_pos >= array_end {
            break;
        }

        let mut obj_start = url_key_pos;
        let mut brace_balance = 0i32;
        let mut found_start = false;
        while obj_start > array_start {
            obj_start -= 1;
            if json[obj_start] == b'}' {
                brace_balance += 1;
            } else if json[obj_start] == b'{' {
                if brace_balance == 0 {
                    found_start = true;
                    break;
                }
                brace_balance -= 1;
            }
        }
        if !found_start {
            break;
        }

        let mut obj_end = obj_start + 1;
        brace_balance = 1;
        in_string = false;
        escaped = false;
        while obj_end < array_end && brace_balance > 0 {
            let ch = json[obj_end];
            obj_end += 1;
            if in_string {
                if escaped {
                    escaped = false;
                } else if ch == b'\\' {
                    escaped = true;
                } else if ch == b'"' {
                    in_string = false;
                }
                continue;
            }
            if ch == b'"' {
                in_string = true;
            } else if ch == b'{' {
                brace_balance += 1;
            } else if ch == b'}' {
                brace_balance -= 1;
            }
        }

        let mut asset_name = Vec::new();
        let mut download_url = Vec::new();
        if find_json_string_property(json, obj_start, obj_end, "name", &mut asset_name)
            && find_json_string_property(json, obj_start, obj_end, "browser_download_url", &mut download_url)
        {
            let w_name = String::from_utf8_lossy(&asset_name).into_owned();
            let w_url = String::from_utf8_lossy(&download_url).into_owned();
            if crate::util::ieq(&w_name, "LumenWall.exe") {
                info.exe_url = w_url;
            } else if crate::util::ieq(&w_name, "LumenWall.exe.sha256") {
                info.sha256_url = w_url;
            } else if w_name.len() > 16
                && w_name[..16].eq_ignore_ascii_case("LumenWall-Setup-")
                && crate::util::ieq(&w_name[w_name.len() - 4..], ".exe")
            {
                info.setup_url = w_url;
            }
        }
        pos = obj_end;
    }
}

fn find_subslice(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    haystack.windows(needle.len()).position(|window| window == needle)
}

// Compact FIPS 180-4 SHA-256 implementation (no external dependency).
fn sha256(data: &[u8]) -> [u8; 32] {
    const K: [u32; 64] = [
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
    ];
    let mut h: [u32; 8] = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
        0x5be0cd19,
    ];
    let mut message = data.to_vec();
    let bit_len = (data.len() as u64).wrapping_mul(8);
    message.push(0x80);
    while message.len() % 64 != 56 {
        message.push(0);
    }
    message.extend_from_slice(&bit_len.to_be_bytes());
    for chunk in message.chunks_exact(64) {
        let mut w = [0u32; 64];
        for (i, word) in chunk.chunks_exact(4).enumerate() {
            w[i] = u32::from_be_bytes([word[0], word[1], word[2], word[3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }
        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut hh] = h;
        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ (!e & g);
            let temp1 = hh
                .wrapping_add(s1)
                .wrapping_add(ch)
                .wrapping_add(K[i])
                .wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let temp2 = s0.wrapping_add(maj);
            hh = g;
            g = f;
            f = e;
            e = d.wrapping_add(temp1);
            d = c;
            c = b;
            b = a;
            a = temp1.wrapping_add(temp2);
        }
        h[0] = h[0].wrapping_add(a);
        h[1] = h[1].wrapping_add(b);
        h[2] = h[2].wrapping_add(c);
        h[3] = h[3].wrapping_add(d);
        h[4] = h[4].wrapping_add(e);
        h[5] = h[5].wrapping_add(f);
        h[6] = h[6].wrapping_add(g);
        h[7] = h[7].wrapping_add(hh);
    }
    let mut digest = [0u8; 32];
    for (i, word) in h.iter().enumerate() {
        digest[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
    }
    digest
}

fn compute_file_sha256_hex(file_path: &str) -> Option<String> {
    let mut file = std::fs::File::open(file_path).ok()?;
    let mut data = Vec::new();
    file.read_to_end(&mut data).ok()?;
    let digest = sha256(&data);
    let mut hex = String::with_capacity(64);
    for byte in digest {
        hex.push_str(&format!("{:02x}", byte));
    }
    Some(hex)
}

fn parse_sha256_token(text: &[u8]) -> Option<String> {
    let mut hex = String::new();
    for &ch in text {
        if (ch as char).is_ascii_hexdigit() {
            hex.push((ch as char).to_ascii_lowercase());
            if hex.len() == 64 {
                return Some(hex);
            }
        } else if !hex.is_empty() {
            break;
        }
    }
    None
}

fn is_portable_exe_header(file_path: &str) -> bool {
    let Ok(metadata) = std::fs::metadata(file_path) else {
        return false;
    };
    if metadata.len() <= 65536 {
        return false;
    }
    let Ok(mut file) = std::fs::File::open(file_path) else {
        return false;
    };
    let mut magic = [0u8; 2];
    file.read_exact(&mut magic).is_ok() && magic == *b"MZ"
}

fn can_write_to_directory(exe_path: &str) -> bool {
    let Some(separator) = exe_path.rfind(['\\', '/']) else {
        return false;
    };
    let dir = &exe_path[..separator];
    let probe = format!(
        "{}\\.lumenwall-write-test-{}.tmp",
        dir,
        std::process::id()
    );
    match std::fs::OpenOptions::new()
        .write(true)
        .create(true)
        .truncate(true)
        .open(&probe)
    {
        Ok(_) => {
            let _ = std::fs::remove_file(&probe);
            true
        }
        Err(_) => false,
    }
}

fn download_url_to_file(
    url: &str,
    dest_path: &str,
    user_agent: &str,
) -> Result<(), String> {
    let mut file = std::fs::File::create(dest_path)
        .map_err(|error| format!("Could not create temporary file: {}", error))?;
    let response = winhttp_get_bytes(
        url,
        "application/octet-stream",
        user_agent,
        Some(&mut file),
        0,
    );
    drop(file);
    if !response.error_message.is_empty() {
        let _ = std::fs::remove_file(dest_path);
        return Err(response.error_message);
    }
    if !(200..300).contains(&response.status_code) {
        let _ = std::fs::remove_file(dest_path);
        return Err(format!(
            "Download failed with HTTP {}.",
            response.status_code
        ));
    }
    Ok(())
}

pub fn parse_semantic_version(text: &str) -> Option<SemanticVersion> {
    let clean = strip_version_prefix(text);
    let clean = match clean.find(['-', '+', ' ']) {
        Some(index) => &clean[..index],
        None => clean,
    };
    let mut parts = [0i32; 3];
    let mut part_index = 0usize;
    let bytes = clean.as_bytes();
    let mut pos = 0usize;
    while pos < bytes.len() && part_index < 3 {
        if !bytes[pos].is_ascii_digit() {
            return None;
        }
        let mut value: i64 = 0;
        while pos < bytes.len() && bytes[pos].is_ascii_digit() {
            value = value * 10 + (bytes[pos] - b'0') as i64;
            if value > 999999 {
                return None;
            }
            pos += 1;
        }
        parts[part_index] = value as i32;
        part_index += 1;
        if pos < bytes.len() {
            if bytes[pos] != b'.' {
                return None;
            }
            pos += 1;
            if pos >= bytes.len() {
                return None;
            }
        }
    }
    if part_index == 0 || pos != bytes.len() {
        return None;
    }
    Some(SemanticVersion {
        major: parts[0],
        minor: parts[1],
        patch: parts[2],
    })
}

pub fn compare_semantic_version(a: &SemanticVersion, b: &SemanticVersion) -> i32 {
    if a.major != b.major {
        return if a.major < b.major { -1 } else { 1 };
    }
    if a.minor != b.minor {
        return if a.minor < b.minor { -1 } else { 1 };
    }
    if a.patch != b.patch {
        return if a.patch < b.patch { -1 } else { 1 };
    }
    0
}

pub fn check_for_updates(current_version: &str) -> UpdateInfo {
    let mut info = UpdateInfo {
        current_version: strip_version_prefix(current_version).to_string(),
        ..Default::default()
    };
    let user_agent = format!("LumenWall/{}", info.current_version);
    let url = format!(
        "https://api.github.com/repos/{}/{}/releases/latest",
        REPO_OWNER, REPO_NAME
    );
    let response = winhttp_get_bytes(
        &url,
        "application/vnd.github+json",
        &user_agent,
        None,
        1024 * 1024,
    );
    if !response.error_message.is_empty() {
        info.status_message = response.error_message;
        return info;
    }
    if response.status_code == 404 {
        info.status_message = "No public GitHub release found yet.".into();
        return info;
    }
    if response.status_code == 403 || response.status_code == 429 {
        info.status_message = "GitHub API rate limit reached. Try again later.".into();
        return info;
    }
    if !(200..300).contains(&response.status_code) {
        info.status_message = format!("GitHub returned HTTP {}.", response.status_code);
        return info;
    }

    let mut tag_utf8 = Vec::new();
    let mut html_url_utf8 = Vec::new();
    if !find_json_string_property(
        &response.body,
        0,
        response.body.len(),
        "tag_name",
        &mut tag_utf8,
    ) {
        info.status_message = "Could not read release version from GitHub response.".into();
        return info;
    }
    let _ = find_json_string_property(
        &response.body,
        0,
        response.body.len(),
        "html_url",
        &mut html_url_utf8,
    );
    info.latest_version = strip_version_prefix(&String::from_utf8_lossy(&tag_utf8)).to_string();
    info.release_url = String::from_utf8_lossy(&html_url_utf8).into_owned();
    parse_release_assets(&response.body, &mut info);

    let (Some(current_sem), Some(latest_sem)) = (
        parse_semantic_version(&info.current_version),
        parse_semantic_version(&info.latest_version),
    ) else {
        info.status_message = format!(
            "Could not compare versions ({} vs {}).",
            info.current_version, info.latest_version
        );
        return info;
    };

    info.check_succeeded = true;
    info.update_available = compare_semantic_version(&current_sem, &latest_sem) < 0;
    if info.update_available {
        info.status_message = format!("Update v{} is available.", info.latest_version);
    } else {
        info.status_message = format!("Up to date (v{}).", info.current_version);
    }
    info
}

pub fn download_and_apply_update(
    info: &UpdateInfo,
    current_pid: u32,
    current_exe_path: &str,
) -> UpdateInstallResult {
    let mut result = UpdateInstallResult::default();
    if !info.update_available {
        result.message = "No newer update is available.".into();
        return result;
    }
    let temp_dir = std::env::temp_dir();
    if !temp_dir.exists() {
        result.message = "Could not locate Windows temporary directory.".into();
        return result;
    }
    let temp_dir = temp_dir.to_string_lossy().into_owned();
    let user_agent = format!(
        "LumenWall/{}",
        strip_version_prefix(&info.current_version)
    );
    let writable_target = !current_exe_path.is_empty() && can_write_to_directory(current_exe_path);

    if !info.exe_url.is_empty() && writable_target {
        let staged_exe = format!("{}\\LumenWall-update-{}.exe", temp_dir, current_pid);
        if let Err(download_error) =
            download_url_to_file(&info.exe_url, &staged_exe, &user_agent)
        {
            result.message = download_error;
            return result;
        }
        if !is_portable_exe_header(&staged_exe) {
            let _ = std::fs::remove_file(&staged_exe);
            result.message =
                "Downloaded update did not look like a valid Windows executable.".into();
            return result;
        }
        if !info.sha256_url.is_empty() {
            let sha_resp = winhttp_get_bytes(
                &info.sha256_url,
                "text/plain",
                &user_agent,
                None,
                16 * 1024,
            );
            if !sha_resp.error_message.is_empty() || !(200..300).contains(&sha_resp.status_code) {
                let _ = std::fs::remove_file(&staged_exe);
                result.message = "Could not download SHA-256 verification file.".into();
                return result;
            }
            let expected = parse_sha256_token(&sha_resp.body);
            let actual = compute_file_sha256_hex(&staged_exe);
            let valid = match (expected, actual) {
                (Some(expected), Some(actual)) => crate::util::ieq(&expected, &actual),
                _ => false,
            };
            if !valid {
                let _ = std::fs::remove_file(&staged_exe);
                result.message = "Update integrity check (SHA-256) failed.".into();
                return result;
            }
        }

        let script_path = format!("{}\\LumenWall-apply-{}.cmd", temp_dir, current_pid);
        let script = format!(
            "@echo off\r\nsetlocal\r\nchcp 65001 >nul\r\nset \"SRC={}\"\r\nset \"DST={}\"\r\nfor /L %%I in (1,1,30) do (\r\n  move /y \"%SRC%\" \"%DST%\" >nul 2>&1\r\n  if not errorlevel 1 goto launched\r\n  ping -n 2 127.0.0.1 >nul\r\n)\r\nexit /b 1\r\n:launched\r\nstart \"\" \"%DST%\"\r\ndel \"%~f0\" >nul 2>&1\r\n",
            staged_exe, current_exe_path
        );
        if std::fs::write(&script_path, script.as_bytes()).is_err() {
            let _ = std::fs::remove_file(&staged_exe);
            result.message = "Could not write update helper script.".into();
            return result;
        }

        let spawn = Command::new("cmd.exe")
            .arg("/c")
            .raw_arg(format!("\"{}\"", script_path))
            .current_dir(&temp_dir)
            .creation_flags(0x0800_0000 | 0x0000_0008) // CREATE_NO_WINDOW | DETACHED_PROCESS
            .spawn();
        if spawn.is_err() {
            let _ = std::fs::remove_file(&script_path);
            let _ = std::fs::remove_file(&staged_exe);
            result.message = format!(
                "Could not launch update helper: {}",
                std::io::Error::last_os_error()
            );
            return result;
        }

        result.success = true;
        result.restart_pending = true;
        result.message = format!(
            "Update v{} verified. Restarting LumenWall...",
            info.latest_version
        );
        return result;
    }

    if !info.setup_url.is_empty() {
        let setup_path = format!(
            "{}\\LumenWall-Setup-v{}-win64.exe",
            temp_dir, info.latest_version
        );
        if let Err(download_error) =
            download_url_to_file(&info.setup_url, &setup_path, &user_agent)
        {
            result.message = download_error;
            return result;
        }
        if !is_portable_exe_header(&setup_path) {
            let _ = std::fs::remove_file(&setup_path);
            result.message = "Downloaded installer is not a valid Windows executable.".into();
            return result;
        }
        let setup_w = wide(&setup_path);
        let params_w = wide("/SILENT /CLOSEAPPLICATIONS /RESTARTAPPLICATIONS");
        let exec_result = unsafe {
            ShellExecuteW(
                None,
                w!("open"),
                pcwstr(&setup_w),
                pcwstr(&params_w),
                None,
                SW_SHOWNORMAL,
            )
        };
        if exec_result.0 as isize <= 32 {
            let _ = std::fs::remove_file(&setup_path);
            result.message = "Could not launch the LumenWall installer.".into();
            return result;
        }
        result.success = true;
        result.restart_pending = true;
        result.message = format!("Installer launched for v{}.", info.latest_version);
        return result;
    }

    if !info.release_url.is_empty() {
        let url_w = wide(&info.release_url);
        unsafe {
            ShellExecuteW(None, w!("open"), pcwstr(&url_w), PCWSTR::null(), None, SW_SHOWNORMAL);
        }
        result.success = true;
        result.restart_pending = false;
        result.message = "Opened the GitHub release page in your browser.".into();
        return result;
    }

    result.message = "No downloadable update asset was found for this release.".into();
    result
}
