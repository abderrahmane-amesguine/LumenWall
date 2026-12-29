use crate::d3d_renderer::{D3DRenderer, FitMode, MonitorSurface};
use crate::util::wide;
use windows::core::{w, PCWSTR};
use windows::Win32::Foundation::{HINSTANCE, HWND, LPARAM, LRESULT, POINT, RECT, WPARAM};
use windows::Win32::Graphics::Gdi::{
    BeginPaint, EndPaint, EnumDisplayMonitors, GetMonitorInfoW, MonitorFromWindow,
    ScreenToClient, HDC, HMONITOR, MONITORINFOEXW, PAINTSTRUCT,
};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::UI::WindowsAndMessaging::*;

const WALLPAPER_WINDOW_CLASS: PCWSTR = w!("LumenWallWallpaperHost");
const ANIMATION_TIMER_ID: usize = 1;
const ANIMATION_TIMER_INTERVAL_MS: u32 = 8;

#[derive(Clone, Copy)]
struct MonitorWindow {
    monitor: HMONITOR,
    window: Option<HWND>,
    x: i32,
    y: i32,
    width: u32,
    height: u32,
}

struct MonitorEnumContext {
    rects: Vec<RECT>,
    handles: Vec<HMONITOR>,
}

unsafe extern "system" fn enum_monitors_callback(
    monitor: HMONITOR,
    _hdc: HDC,
    rect: *mut RECT,
    lparam: LPARAM,
) -> windows::core::BOOL {
    let context = &mut *(lparam.0 as *mut MonitorEnumContext);
    let mut info = MONITORINFOEXW::default();
    info.monitorInfo.cbSize = std::mem::size_of::<MONITORINFOEXW>() as u32;
    let monitor_rect = if GetMonitorInfoW(monitor, &mut info.monitorInfo as *mut _).as_bool() {
        info.monitorInfo.rcMonitor
    } else if !rect.is_null() {
        *rect
    } else {
        RECT::default()
    };
    context.handles.push(monitor);
    context.rects.push(monitor_rect);
    windows::core::BOOL(1)
}

pub struct WallpaperHost {
    instance: HINSTANCE,
    worker_w: Option<HWND>,
    timer_window: Option<HWND>,
    monitors: Vec<MonitorWindow>,
    renderer: Option<Box<D3DRenderer>>,
    paused: bool,
}

impl Default for WallpaperHost {
    fn default() -> Self {
        Self {
            instance: HINSTANCE::default(),
            worker_w: None,
            timer_window: None,
            monitors: Vec::new(),
            renderer: None,
            paused: false,
        }
    }
}

impl WallpaperHost {
    fn enumerate_monitor_windows(&self) -> Vec<MonitorWindow> {
        let mut context = MonitorEnumContext {
            rects: Vec::new(),
            handles: Vec::new(),
        };
        unsafe {
            let _ = EnumDisplayMonitors(
                None,
                None,
                Some(enum_monitors_callback),
                LPARAM(&mut context as *mut _ as isize),
            );
        }

        if context.rects.is_empty() {
            let mut rect = RECT::default();
            if let Some(worker) = self.worker_w {
                unsafe {
                    let _ = GetClientRect(worker, &mut rect);
                }
            }
            let mut width = rect.right - rect.left;
            let mut height = rect.bottom - rect.top;
            if width <= 0 {
                width = unsafe { GetSystemMetrics(SM_CXSCREEN) };
            }
            if height <= 0 {
                height = unsafe { GetSystemMetrics(SM_CYSCREEN) };
            }
            return vec![MonitorWindow {
                monitor: HMONITOR::default(),
                window: None,
                x: 0,
                y: 0,
                width: width.max(1) as u32,
                height: height.max(1) as u32,
            }];
        }

        let mut result = Vec::new();
        for (index, rect) in context.rects.iter().enumerate() {
            let mut top_left = POINT {
                x: rect.left,
                y: rect.top,
            };
            if let Some(worker) = self.worker_w {
                unsafe {
                    let _ = ScreenToClient(worker, &mut top_left);
                }
            }
            result.push(MonitorWindow {
                monitor: context.handles[index],
                window: None,
                x: top_left.x,
                y: top_left.y,
                width: (rect.right - rect.left).max(1) as u32,
                height: (rect.bottom - rect.top).max(1) as u32,
            });
        }
        result
    }

    fn register_class(instance: HINSTANCE) -> bool {
        let window_class = WNDCLASSEXW {
            cbSize: std::mem::size_of::<WNDCLASSEXW>() as u32,
            style: WNDCLASS_STYLES(0),
            lpfnWndProc: Some(Self::window_proc),
            cbClsExtra: 0,
            cbWndExtra: 0,
            hInstance: instance,
            hIcon: windows::Win32::UI::WindowsAndMessaging::HICON::default(),
            hCursor: unsafe {
                LoadCursorW(None, IDC_ARROW).unwrap_or_default()
            },
            hbrBackground: windows::Win32::Graphics::Gdi::HBRUSH::default(),
            lpszMenuName: PCWSTR::null(),
            lpszClassName: WALLPAPER_WINDOW_CLASS,
            hIconSm: windows::Win32::UI::WindowsAndMessaging::HICON::default(),
        };
        let atom = unsafe { RegisterClassExW(&window_class) };
        atom != 0 || unsafe { windows::Win32::Foundation::GetLastError() }
            == windows::Win32::Foundation::ERROR_CLASS_ALREADY_EXISTS
    }

    fn create_surface_window(&self, mon: &MonitorWindow, self_ptr: *const WallpaperHost) -> Option<HWND> {
        let title = wide("LumenWall wallpaper surface");
        let window = unsafe {
            CreateWindowExW(
                WS_EX_NOACTIVATE,
                WALLPAPER_WINDOW_CLASS,
                crate::util::pcwstr(&title),
                WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                mon.x,
                mon.y,
                mon.width as i32,
                mon.height as i32,
                self.worker_w,
                None,
                Some(self.instance),
                Some(self_ptr as *const core::ffi::c_void),
            )
        }
        .ok()?;
        unsafe {
            let _ = SetWindowPos(
                window,
                Some(HWND_BOTTOM),
                mon.x,
                mon.y,
                mon.width as i32,
                mon.height as i32,
                SWP_NOACTIVATE | SWP_SHOWWINDOW,
            );
        }
        Some(window)
    }

    pub fn create(&mut self, instance: HINSTANCE, worker_w: HWND) -> Result<(), String> {
        self.instance = instance;
        self.worker_w = Some(worker_w);
        self.paused = false;

        if !Self::register_class(instance) {
            return Err("Could not register the wallpaper window class.".into());
        }

        self.monitors = self.enumerate_monitor_windows();
        let self_ptr: *const WallpaperHost = self;
        let mut surfaces = Vec::with_capacity(self.monitors.len());
        for index in 0..self.monitors.len() {
            let mon = self.monitors[index];
            let Some(window) = self.create_surface_window(&mon, self_ptr) else {
                let error = unsafe { windows::Win32::Foundation::GetLastError().0 };
                self.destroy();
                return Err(format!(
                    "Could not create the wallpaper surface window. Windows error: {}",
                    error
                ));
            };
            self.monitors[index].window = Some(window);
            surfaces.push(MonitorSurface {
                monitor: mon.monitor,
                window,
                width: mon.width,
                height: mon.height,
            });
        }
        self.timer_window = self.monitors.first().and_then(|mon| mon.window);

        let mut renderer = Box::new(D3DRenderer::default());
        if let Err(error) = renderer.initialize(&surfaces) {
            self.destroy();
            return Err(error);
        }
        self.renderer = Some(renderer);
        Ok(())
    }

    pub fn destroy(&mut self) {
        if let Some(timer_window) = self.timer_window {
            if unsafe { IsWindow(Some(timer_window)).as_bool() } {
                unsafe {
                    let _ = KillTimer(Some(timer_window), ANIMATION_TIMER_ID);
                }
            }
        }
        self.timer_window = None;

        for mon in &mut self.monitors {
            if let Some(window) = mon.window {
                if unsafe { IsWindow(Some(window)).as_bool() } {
                    unsafe {
                        let _ = DestroyWindow(window);
                    }
                }
            }
            mon.window = None;
        }
        self.monitors.clear();
        self.renderer = None;
        self.worker_w = None;
        self.paused = false;
    }

    fn update_animation_timer(&self) {
        let Some(timer_window) = self.timer_window else {
            return;
        };
        if !unsafe { IsWindow(Some(timer_window)).as_bool() } {
            return;
        }
        let animated = self.renderer.as_ref().map_or(false, |renderer| renderer.is_animated());
        unsafe {
            if animated {
                SetTimer(
                    Some(timer_window),
                    ANIMATION_TIMER_ID,
                    ANIMATION_TIMER_INTERVAL_MS,
                    None,
                );
            } else {
                let _ = KillTimer(Some(timer_window), ANIMATION_TIMER_ID);
            }
        }
    }

    pub fn load_wallpaper(&mut self, path: &str) -> Result<(), String> {
        let Some(renderer) = self.renderer.as_mut() else {
            return Err("The wallpaper renderer is not initialized.".into());
        };
        renderer.load_media(path)?;
        self.paused = false;
        renderer.set_paused(false);
        self.update_animation_timer();
        Ok(())
    }

    pub fn clear_wallpaper(&mut self) {
        if let Some(timer_window) = self.timer_window {
            if unsafe { IsWindow(Some(timer_window)).as_bool() } {
                unsafe {
                    let _ = KillTimer(Some(timer_window), ANIMATION_TIMER_ID);
                }
            }
        }
        self.paused = false;
        if let Some(renderer) = self.renderer.as_mut() {
            renderer.set_paused(false);
            renderer.clear_media();
        }
    }

    pub fn set_fit_mode(&mut self, mode: FitMode) {
        if let Some(renderer) = self.renderer.as_mut() {
            renderer.set_fit_mode(mode);
        }
    }

    pub fn set_paused(&mut self, paused: bool) {
        self.paused = paused;
        if let Some(renderer) = self.renderer.as_mut() {
            renderer.set_paused(paused);
        }
    }

    pub fn set_volume(&mut self, volume: f32) {
        if let Some(renderer) = self.renderer.as_mut() {
            renderer.set_volume(volume);
        }
    }

    pub fn set_muted(&mut self, muted: bool) {
        if let Some(renderer) = self.renderer.as_mut() {
            renderer.set_muted(muted);
        }
    }

    pub fn is_attached(&self) -> bool {
        let Some(worker_w) = self.worker_w else {
            return false;
        };
        if !unsafe { IsWindow(Some(worker_w)).as_bool() } || self.monitors.is_empty() {
            return false;
        }
        for mon in &self.monitors {
            match mon.window {
                Some(window) if unsafe { IsWindow(Some(window)).as_bool() } => {}
                _ => return false,
            }
        }
        true
    }

    pub fn is_video(&self) -> bool {
        self.renderer.as_ref().map_or(false, |renderer| renderer.is_video())
    }

    pub fn is_animated(&self) -> bool {
        self.renderer.as_ref().map_or(false, |renderer| renderer.is_animated())
    }

    pub fn has_audio(&self) -> bool {
        self.renderer.as_ref().map_or(false, |renderer| renderer.has_audio())
    }

    pub fn monitor_count(&self) -> usize {
        self.renderer
            .as_ref()
            .map_or(self.monitors.len(), |renderer| renderer.monitor_count())
    }

    pub fn hdr_monitor_count(&self) -> usize {
        self.renderer
            .as_ref()
            .map_or(0, |renderer| renderer.hdr_monitor_count())
    }

    pub fn window(&self) -> Option<HWND> {
        self.monitors.first().and_then(|mon| mon.window)
    }

    pub fn sync_bounds(&mut self) {
        let Some(worker_w) = self.worker_w else {
            return;
        };
        if !unsafe { IsWindow(Some(worker_w)).as_bool() } {
            return;
        }

        let desired = self.enumerate_monitor_windows();
        let mut old_monitors = std::mem::take(&mut self.monitors);
        let mut updated: Vec<MonitorWindow> = Vec::new();
        let self_ptr: *const WallpaperHost = self;

        for mut next in desired {
            let mut reused_window: Option<HWND> = None;
            if let Some(index) = old_monitors.iter().position(|mon| {
                mon.monitor == next.monitor
                    && mon.window.map_or(false, |window| unsafe { IsWindow(Some(window)).as_bool() })
            }) {
                reused_window = old_monitors.remove(index).window;
            }
            if reused_window.is_none() {
                if let Some(index) = old_monitors.iter().position(|mon| {
                    mon.window.map_or(false, |window| unsafe { IsWindow(Some(window)).as_bool() })
                }) {
                    reused_window = old_monitors.remove(index).window;
                }
            }

            if let Some(window) = reused_window {
                next.window = Some(window);
                unsafe {
                    let _ = SetWindowPos(
                        window,
                        Some(HWND_BOTTOM),
                        next.x,
                        next.y,
                        next.width as i32,
                        next.height as i32,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW,
                    );
                }
            } else {
                next.window = self.create_surface_window(&next, self_ptr);
            }

            if next.window.is_some() {
                updated.push(next);
            }
        }

        for leftover in &old_monitors {
            if let Some(window) = leftover.window {
                if unsafe { IsWindow(Some(window)).as_bool() } {
                    if Some(window) == self.timer_window {
                        unsafe {
                            let _ = KillTimer(Some(window), ANIMATION_TIMER_ID);
                        }
                        self.timer_window = None;
                    }
                    unsafe {
                        let _ = DestroyWindow(window);
                    }
                }
            }
        }

        self.monitors = updated;
        let new_timer_window = self.monitors.first().and_then(|mon| mon.window);
        if self.timer_window != new_timer_window {
            if let Some(old_timer) = self.timer_window {
                if unsafe { IsWindow(Some(old_timer)).as_bool() } {
                    unsafe {
                        let _ = KillTimer(Some(old_timer), ANIMATION_TIMER_ID);
                    }
                }
            }
            self.timer_window = new_timer_window;
            self.update_animation_timer();
        }

        if let Some(renderer) = self.renderer.as_mut() {
            let surfaces: Vec<MonitorSurface> = self
                .monitors
                .iter()
                .filter_map(|mon| {
                    mon.window.map(|window| MonitorSurface {
                        monitor: mon.monitor,
                        window,
                        width: mon.width,
                        height: mon.height,
                    })
                })
                .collect();
            renderer.sync_surfaces(&surfaces);
        }
    }

    unsafe extern "system" fn window_proc(
        window: HWND,
        message: u32,
        wparam: WPARAM,
        lparam: LPARAM,
    ) -> LRESULT {
        let mut self_ptr = {
            let raw = GetWindowLongPtrW(window, GWLP_USERDATA) as *mut WallpaperHost;
            if raw.is_null() {
                None
            } else {
                Some(raw)
            }
        };
        if message == WM_NCCREATE {
            let create = &*(lparam.0 as *const CREATESTRUCTW);
            let raw = create.lpCreateParams as *mut WallpaperHost;
            if !raw.is_null() {
                SetWindowLongPtrW(window, GWLP_USERDATA, raw as isize);
                self_ptr = Some(raw);
            }
        }
        if let Some(ptr) = self_ptr {
            return (*ptr).handle_message(window, message, wparam, lparam);
        }
        DefWindowProcW(window, message, wparam, lparam)
    }

    fn handle_message(&mut self, window: HWND, message: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
        match message {
            WM_SIZE => {
                if let Some(renderer) = self.renderer.as_mut() {
                    let width = (lparam.0 & 0xFFFF) as u32;
                    let height = ((lparam.0 >> 16) & 0xFFFF) as u32;
                    renderer.resize(window, width, height);
                }
                LRESULT(0)
            }
            WM_TIMER => {
                if wparam.0 == ANIMATION_TIMER_ID
                    && Some(window) == self.timer_window
                    && !self.paused
                {
                    if let Some(renderer) = self.renderer.as_mut() {
                        renderer.tick();
                    }
                }
                LRESULT(0)
            }
            WM_PAINT => {
                unsafe {
                    let mut paint = PAINTSTRUCT::default();
                    let _hdc = BeginPaint(window, &mut paint);
                    if let Some(renderer) = self.renderer.as_mut() {
                        renderer.render();
                    }
                    let _ = EndPaint(window, &paint);
                }
                LRESULT(0)
            }
            WM_ERASEBKGND => LRESULT(1),
            WM_DISPLAYCHANGE => {
                if Some(window) == self.timer_window {
                    self.sync_bounds();
                }
                LRESULT(0)
            }
            _ => unsafe { DefWindowProcW(window, message, wparam, lparam) },
        }
    }
}
