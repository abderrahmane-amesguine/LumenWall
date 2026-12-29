use windows::core::{w, BOOL};
use windows::Win32::Foundation::{HWND, LPARAM};
use windows::Win32::UI::WindowsAndMessaging::*;

const SPAWN_WORKER_MESSAGE: u32 = 0x052C;

struct WorkerSearch {
    worker: Option<HWND>,
}

unsafe extern "system" fn enum_windows_proc(top_level: HWND, parameter: LPARAM) -> BOOL {
    let search = &mut *(parameter.0 as *mut WorkerSearch);
    let shell_view = FindWindowExW(
        Some(top_level),
        None,
        w!("SHELLDLL_DefView"),
        None,
    );
    if shell_view.is_err() {
        return BOOL(1);
    }

    let mut candidate = FindWindowExW(None, Some(top_level), w!("WorkerW"), None).ok();
    while let Some(window) = candidate {
        if IsWindow(Some(window)).as_bool() && IsWindowVisible(window).as_bool() {
            search.worker = Some(window);
            return BOOL(0);
        }
        candidate = FindWindowExW(None, Some(window), w!("WorkerW"), None).ok();
    }
    BOOL(1)
}

fn search_for_wallpaper_worker() -> Option<HWND> {
    let mut search = WorkerSearch { worker: None };
    unsafe {
        let _ = EnumWindows(Some(enum_windows_proc), LPARAM(&mut search as *mut _ as isize));
    }
    search.worker
}

fn find_progman_worker(program_manager: HWND) -> Option<HWND> {
    unsafe {
        let mut child = FindWindowExW(Some(program_manager), None, w!("WorkerW"), None).ok();
        while let Some(window) = child {
            if IsWindow(Some(window)).as_bool() && IsWindowVisible(window).as_bool() {
                return Some(window);
            }
            child = FindWindowExW(Some(program_manager), Some(window), w!("WorkerW"), None).ok();
        }
    }
    None
}

pub fn find_desktop_worker_w() -> Option<HWND> {
    unsafe {
        let mut program_manager = match FindWindowW(w!("Progman"), None) {
            Ok(window) => window,
            Err(_) => return None,
        };

        // Windows 11 keeps the wallpaper WorkerW directly under Progman.
        if let Some(child_worker) = find_progman_worker(program_manager) {
            return Some(child_worker);
        }

        // Classic Windows 10 layout: ask Explorer to spawn the wallpaper WorkerW.
        for request in [0isize, 0xD] {
            let mut ignored: usize = 0;
            let _ = SendMessageTimeoutW(
                program_manager,
                SPAWN_WORKER_MESSAGE,
                windows::Win32::Foundation::WPARAM(0),
                LPARAM(request),
                SMTO_ABORTIFHUNG,
                1500,
                Some(&mut ignored as *mut usize),
            );
            std::thread::sleep(std::time::Duration::from_millis(100));
            if let Some(worker) = find_progman_worker(program_manager) {
                return Some(worker);
            }
            if let Some(worker) = search_for_wallpaper_worker() {
                return Some(worker);
            }
            program_manager = match FindWindowW(w!("Progman"), None) {
                Ok(window) => window,
                Err(_) => return None,
            };
        }

        if let Some(worker) = find_progman_worker(program_manager) {
            return Some(worker);
        }
        if IsWindow(Some(program_manager)).as_bool() {
            return FindWindowExW(Some(program_manager), None, w!("WorkerW"), None).ok();
        }
        None
    }
}
