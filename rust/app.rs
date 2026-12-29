use crate::dialogs;
use crate::d3d_renderer::FitMode;
use crate::image_loader::load_bitmap_from_bytes_wic;
use crate::library::{
    create_shell_thumbnail, delete_library_item, get_library_directory, import_into_library,
    refresh_library, rename_library_item, LibraryItem,
};
use crate::media_file::{is_supported_media_path, is_video_file_path};
use crate::playlist::{
    adjust_minutes_of_day, clamp_rotation_interval, generate_playlist_id, is_within_schedule,
    load_playlists, minute_of_day_from_system_time, parse_time_of_day, save_playlists,
    step_rotation_interval, Playlist, RotationSettings,
};
use crate::ui::*;
use crate::updater::{
    check_for_updates, download_and_apply_update, UpdateInfo, UpdateInstallResult,
};
use crate::util::{
    directory_from_path, file_name_from_path, from_wide, ieq, parse_bool_text, pcwstr,
    tick_count64, trim_whitespace, wide,
};
use crate::wallpaper_host::WallpaperHost;
use crate::workerw::find_desktop_worker_w;
use std::ffi::c_void;
use windows::core::{w, PCWSTR, PWSTR};
use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Dwm::{DwmSetWindowAttribute, DWMWINDOWATTRIBUTE};
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::Media::{timeBeginPeriod, timeEndPeriod};
use windows::Win32::Storage::FileSystem::{
    GetFileAttributesW, FILE_ATTRIBUTE_DIRECTORY, INVALID_FILE_ATTRIBUTES,
};
use windows::Win32::System::Com::{CoInitializeEx, CoUninitialize, COINIT_APARTMENTTHREADED};
use windows::Win32::System::LibraryLoader::{GetModuleFileNameW, GetModuleHandleW};
use windows::Win32::System::Registry::*;
use windows::Win32::System::SystemInformation::GetLocalTime;
use windows::Win32::System::Threading::CreateMutexW;
use windows::Win32::System::WindowsProgramming::*;
use windows::Win32::UI::Controls::Dialogs::*;
use windows::Win32::UI::Controls::{DRAWITEMSTRUCT, ODT_BUTTON};
use windows::Win32::UI::HiDpi::{SetProcessDpiAwarenessContext, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2};
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::Shell::*;
use windows::Win32::UI::WindowsAndMessaging::*;

pub const APP_VERSION: &str = env!("CARGO_PKG_VERSION");
const SINGLE_INSTANCE_MUTEX_NAME: &str = "Local\\LumenWallSingleInstanceMutex";
const CONTROL_WINDOW_CLASS: PCWSTR = w!("LumenWallControlWindow");
const MAIN_WINDOW_CLASS: PCWSTR = w!("LumenWallMainWindow");

pub const K_TRAY_MESSAGE: u32 = WM_APP + 10;
pub const K_APP_UPDATE_CHECKED_MESSAGE: u32 = WM_APP + 20;
pub const K_APP_UPDATE_INSTALLED_MESSAGE: u32 = WM_APP + 21;

pub const K_COMMAND_OPEN: u32 = 1000;
pub const K_COMMAND_CHOOSE_IMAGE: u32 = 1001;
pub const K_COMMAND_OPEN_SETTINGS: u32 = 1002;
pub const K_COMMAND_EXIT: u32 = 1003;
pub const K_COMMAND_OPEN_LIBRARY: u32 = 1004;
pub const K_COMMAND_CHECK_UPDATES: u32 = 1005;

pub const K_BUTTON_CHOOSE_IMAGE: u32 = 2001;
pub const K_BUTTON_OPEN_SETTINGS: u32 = 2002;
pub const K_BUTTON_OPEN_LIBRARY: u32 = 2003;
pub const K_BUTTON_FILL: u32 = 2004;
pub const K_BUTTON_FIT: u32 = 2005;
pub const K_BUTTON_STARTUP: u32 = 2006;
pub const K_BUTTON_OPEN_LIBRARY_FOLDER: u32 = 2007;
pub const K_BUTTON_PLAYLIST_NEW: u32 = 2008;
pub const K_BUTTON_PLAYLIST_RENAME: u32 = 2009;
pub const K_BUTTON_PLAYLIST_DELETE: u32 = 2010;
pub const K_BUTTON_PLAYLIST_ADD: u32 = 2011;
pub const K_BUTTON_PLAYLIST_ACTIVE: u32 = 2012;
pub const K_BUTTON_ROTATION_ENABLED: u32 = 2013;
pub const K_BUTTON_ROTATION_SHUFFLE: u32 = 2014;
pub const K_BUTTON_SCHEDULE_ENABLED: u32 = 2015;
pub const K_BUTTON_ROTATION_NEXT: u32 = 2016;
pub const K_BUTTON_INTERVAL_DOWN: u32 = 2017;
pub const K_BUTTON_INTERVAL_UP: u32 = 2018;
pub const K_BUTTON_START_DOWN: u32 = 2019;
pub const K_BUTTON_START_UP: u32 = 2020;
pub const K_BUTTON_END_DOWN: u32 = 2021;
pub const K_BUTTON_END_UP: u32 = 2022;
pub const K_BUTTON_DAY_MON: u32 = 2023;
pub const K_BUTTON_DAY_SUN: u32 = 2029;
pub const K_BUTTON_UPDATE_CHECK: u32 = 2030;
pub const K_BUTTON_UPDATE_INSTALL: u32 = 2031;
pub const K_BUTTON_UPDATE_AUTO: u32 = 2032;
pub const K_BUTTON_MUTE_AUDIO: u32 = 2033;

const K_TRAY_ICON_ID: u32 = 1;
const K_WATCHDOG_TIMER: usize = 1;
const K_STARTUP_UPDATE_TIMER: usize = 2;
const K_WATCHDOG_INTERVAL_MS: u32 = 900;

const DAY_LABELS: [&str; 7] = ["Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"];

pub fn local_system_time() -> SYSTEMTIME {
    unsafe { GetLocalTime() }
}

pub struct Rng {
    state: u64,
}

impl Rng {
    fn new(seed: u64) -> Self {
        Self {
            state: seed | 1,
        }
    }
    fn next(&mut self) -> u64 {
        let mut x = self.state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        self.state = x;
        x.wrapping_mul(0x2545F4914F6CDD1D)
    }
    fn below(&mut self, bound: usize) -> usize {
        if bound == 0 {
            0
        } else {
            (self.next() % bound as u64) as usize
        }
    }
}

pub fn shuffle<T>(items: &mut [T], rng: &mut Rng) {
    for i in (1..items.len()).rev() {
        let j = rng.below(i + 1);
        items.swap(i, j);
    }
}

static mut APP_PTR: *mut App = std::ptr::null_mut();

pub fn app() -> &'static mut App {
    unsafe { &mut *APP_PTR }
}

pub struct App {
    pub instance: HINSTANCE,
    pub control_window: Option<HWND>,
    pub main_window: Option<HWND>,
    pub choose_button: Option<HWND>,
    pub library_button: Option<HWND>,
    pub settings_button: Option<HWND>,
    pub fill_button: Option<HWND>,
    pub fit_button: Option<HWND>,
    pub startup_button: Option<HWND>,
    pub library_folder_button: Option<HWND>,
    pub update_check_button: Option<HWND>,
    pub update_install_button: Option<HWND>,
    pub update_auto_button: Option<HWND>,
    pub mute_button: Option<HWND>,
    pub playlist_new_button: Option<HWND>,
    pub playlist_rename_button: Option<HWND>,
    pub playlist_delete_button: Option<HWND>,
    pub playlist_add_button: Option<HWND>,
    pub playlist_active_button: Option<HWND>,
    pub rotation_enabled_button: Option<HWND>,
    pub rotation_shuffle_button: Option<HWND>,
    pub schedule_enabled_button: Option<HWND>,
    pub rotation_next_button: Option<HWND>,
    pub interval_down_button: Option<HWND>,
    pub interval_up_button: Option<HWND>,
    pub start_down_button: Option<HWND>,
    pub start_up_button: Option<HWND>,
    pub end_down_button: Option<HWND>,
    pub end_up_button: Option<HWND>,
    pub day_buttons: [Option<HWND>; 7],

    pub wallpaper: WallpaperHost,
    pub tray_icon: NOTIFYICONDATAW,
    pub taskbar_created_message: u32,
    pub settings_file: String,
    pub playlists_file: String,
    pub current_wallpaper: String,
    pub preview_bitmap: Option<HBITMAP>,
    pub branding_logo: Option<HBITMAP>,
    pub branding_logo_width: u32,
    pub branding_logo_height: u32,
    pub app_large_icon: Option<HICON>,
    pub app_small_icon: Option<HICON>,
    pub button_font: Option<HFONT>,
    pub title_font: Option<HFONT>,
    pub heading_font: Option<HFONT>,
    pub body_font: Option<HFONT>,
    pub small_font: Option<HFONT>,
    pub card_title_font: Option<HFONT>,
    pub current_view: View,
    pub fit_mode: FitMode,
    pub startup_enabled: bool,
    pub auto_update_check: bool,
    pub update_checking: bool,
    pub update_installing: bool,
    pub update_silent_check: bool,
    pub update_info: UpdateInfo,
    pub update_status_text: String,
    pub paused: bool,
    pub muted: bool,
    pub last_attach_attempt: u64,
    pub library: Vec<LibraryItem>,
    pub library_scroll: i32,
    pub library_max_scroll: i32,
    pub hovered_library_hit: LibraryHit,
    pub tracking_library_mouse: bool,
    pub playlists: Vec<Playlist>,
    pub rotation: RotationSettings,
    pub selected_playlist_index: i32,
    pub playlist_list_scroll: i32,
    pub playlist_list_max_scroll: i32,
    pub playlist_items_scroll: i32,
    pub playlist_items_max_scroll: i32,
    pub hovered_playlist_hit: PlaylistHit,
    pub tracking_playlist_mouse: bool,
    pub next_rotation_at: u64,
    pub schedule_was_active: bool,
    pub rotation_rng: Rng,
}

impl App {
    fn base(instance: HINSTANCE) -> Self {
        Self {
            instance,
            control_window: None,
            main_window: None,
            choose_button: None,
            library_button: None,
            settings_button: None,
            fill_button: None,
            fit_button: None,
            startup_button: None,
            library_folder_button: None,
            update_check_button: None,
            update_install_button: None,
            update_auto_button: None,
            mute_button: None,
            playlist_new_button: None,
            playlist_rename_button: None,
            playlist_delete_button: None,
            playlist_add_button: None,
            playlist_active_button: None,
            rotation_enabled_button: None,
            rotation_shuffle_button: None,
            schedule_enabled_button: None,
            rotation_next_button: None,
            interval_down_button: None,
            interval_up_button: None,
            start_down_button: None,
            start_up_button: None,
            end_down_button: None,
            end_up_button: None,
            day_buttons: [None; 7],
            wallpaper: WallpaperHost::default(),
            tray_icon: NOTIFYICONDATAW::default(),
            taskbar_created_message: 0,
            settings_file: String::new(),
            playlists_file: String::new(),
            current_wallpaper: String::new(),
            preview_bitmap: None,
            branding_logo: None,
            branding_logo_width: 0,
            branding_logo_height: 0,
            app_large_icon: None,
            app_small_icon: None,
            button_font: None,
            title_font: None,
            heading_font: None,
            body_font: None,
            small_font: None,
            card_title_font: None,
            current_view: View::Overview,
            fit_mode: FitMode::Fill,
            startup_enabled: false,
            auto_update_check: true,
            update_checking: false,
            update_installing: false,
            update_silent_check: false,
            update_info: UpdateInfo::default(),
            update_status_text: "Check GitHub Releases for newer versions.".into(),
            paused: false,
            muted: false,
            last_attach_attempt: 0,
            library: Vec::new(),
            library_scroll: 0,
            library_max_scroll: 0,
            hovered_library_hit: LibraryHit::default(),
            tracking_library_mouse: false,
            playlists: Vec::new(),
            rotation: RotationSettings::default(),
            selected_playlist_index: -1,
            playlist_list_scroll: 0,
            playlist_list_max_scroll: 0,
            playlist_items_scroll: 0,
            playlist_items_max_scroll: 0,
            hovered_playlist_hit: PlaylistHit::default(),
            tracking_playlist_mouse: false,
            next_rotation_at: 0,
            schedule_was_active: false,
            rotation_rng: Rng::new(0x9E3779B97F4A7C15),
        }
    }

    fn initialize(&mut self) {
        self.settings_file = get_settings_file_path();
        self.playlists_file = get_playlists_file_path();
        self.fit_mode = self.read_fit_mode_setting();
        self.startup_enabled = is_startup_enabled();
        self.auto_update_check = self.read_auto_update_setting();
        self.muted = parse_bool_text(&self.read_setting("Playback", "Muted"), false);
        self.update_status_text = if self.auto_update_check {
            "Auto-check on startup is enabled.".into()
        } else {
            "Check GitHub Releases for newer versions.".into()
        };
        self.load_rotation_settings();
        let (playlists, _) = load_playlists(&self.playlists_file);
        self.playlists = playlists;
        self.clamp_selected_playlist();
        let initial_active = self.find_active_playlist_index();
        self.selected_playlist_index = if initial_active >= 0 {
            initial_active
        } else if self.playlists.is_empty() {
            -1
        } else {
            0
        };
        let seed = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map_or(0x12345678, |duration| duration.as_nanos() as u64)
            ^ tick_count64()
            ^ ((std::process::id() as u64) << 16);
        self.rotation_rng = Rng::new(seed);
        self.reset_rotation_runtime();
    }

    // ------------------------------------------------------------ settings

    pub fn read_setting(&self, section: &str, key: &str) -> String {
        if self.settings_file.is_empty() {
            return String::new();
        }
        let section_w = wide(section);
        let key_w = wide(key);
        let file_w = wide(&self.settings_file);
        let mut buffer = vec![0u16; 32768];
        unsafe {
            GetPrivateProfileStringW(
                pcwstr(&section_w),
                pcwstr(&key_w),
                w!(""),
                Some(&mut buffer),
                pcwstr(&file_w),
            );
        }
        from_wide(&buffer)
    }

    pub fn write_setting(&self, section: &str, key: &str, value: &str) {
        if self.settings_file.is_empty() {
            return;
        }
        let section_w = wide(section);
        let key_w = wide(key);
        let value_w = wide(value);
        let file_w = wide(&self.settings_file);
        unsafe {
            let _ = WritePrivateProfileStringW(
                pcwstr(&section_w),
                pcwstr(&key_w),
                pcwstr(&value_w),
                pcwstr(&file_w),
            );
        }
    }

    fn read_fit_mode_setting(&self) -> FitMode {
        let value = self.read_setting("Display", "FitMode");
        if ieq(&value, "fit") {
            FitMode::Fit
        } else {
            FitMode::Fill
        }
    }

    fn save_fit_mode_setting(&self, mode: FitMode) {
        self.write_setting(
            "Display",
            "FitMode",
            if mode == FitMode::Fit { "fit" } else { "fill" },
        );
    }

    fn read_auto_update_setting(&self) -> bool {
        parse_bool_text(&self.read_setting("Updates", "AutoCheck"), true)
    }

    fn save_auto_update_setting(&self, enabled: bool) {
        self.write_setting("Updates", "AutoCheck", if enabled { "1" } else { "0" });
    }

    fn load_rotation_settings(&mut self) {
        self.rotation = RotationSettings::default();
        self.rotation.enabled = parse_bool_text(&self.read_setting("Rotation", "Enabled"), false);
        let interval_text = self.read_setting("Rotation", "IntervalMinutes");
        if !interval_text.is_empty() {
            let parsed = interval_text.trim().parse::<i32>().unwrap_or(0);
            self.rotation.interval_minutes = clamp_rotation_interval(parsed);
        }
        self.rotation.shuffle = parse_bool_text(&self.read_setting("Rotation", "Shuffle"), false);
        self.rotation.schedule_enabled =
            parse_bool_text(&self.read_setting("Rotation", "ScheduleEnabled"), false);
        let start_text = self.read_setting("Rotation", "Start");
        if !start_text.is_empty() {
            self.rotation.schedule_start_minutes =
                parse_time_of_day(&start_text, self.rotation.schedule_start_minutes);
        }
        let end_text = self.read_setting("Rotation", "End");
        if !end_text.is_empty() {
            self.rotation.schedule_end_minutes =
                parse_time_of_day(&end_text, self.rotation.schedule_end_minutes);
        }
        let days_text = self.read_setting("Rotation", "Days");
        if !days_text.is_empty() {
            if let Ok(parsed) = days_text.trim().parse::<u32>() {
                self.rotation.schedule_days_mask = parsed & 0x7F;
            }
        }
        self.rotation.active_playlist_id = self.read_setting("Rotation", "ActivePlaylist");
    }

    pub fn save_rotation_settings(&self) {
        self.write_setting("Rotation", "Enabled", if self.rotation.enabled { "1" } else { "0" });
        self.write_setting(
            "Rotation",
            "IntervalMinutes",
            &clamp_rotation_interval(self.rotation.interval_minutes).to_string(),
        );
        self.write_setting("Rotation", "Shuffle", if self.rotation.shuffle { "1" } else { "0" });
        self.write_setting(
            "Rotation",
            "ScheduleEnabled",
            if self.rotation.schedule_enabled { "1" } else { "0" },
        );
        self.write_setting(
            "Rotation",
            "Start",
            &crate::playlist::format_time_of_day(self.rotation.schedule_start_minutes),
        );
        self.write_setting(
            "Rotation",
            "End",
            &crate::playlist::format_time_of_day(self.rotation.schedule_end_minutes),
        );
        self.write_setting("Rotation", "Days", &(self.rotation.schedule_days_mask & 0x7F).to_string());
        self.write_setting("Rotation", "ActivePlaylist", &self.rotation.active_playlist_id);
    }

    // ------------------------------------------------------------ misc helpers

    pub fn invalidate_main(&self) {
        if let Some(window) = self.main_window {
            unsafe {
                let _ = InvalidateRect(Some(window), None, false);
            }
        }
    }

    pub fn invalidate_button(button: Option<HWND>) {
        if let Some(button) = button {
            unsafe {
                let _ = InvalidateRect(Some(button), None, true);
            }
        }
    }

    fn invalidate_playlist_controls(&self) {
        let buttons = [
            self.playlist_new_button,
            self.playlist_rename_button,
            self.playlist_delete_button,
            self.playlist_add_button,
            self.playlist_active_button,
            self.rotation_enabled_button,
            self.rotation_shuffle_button,
            self.schedule_enabled_button,
            self.rotation_next_button,
            self.interval_down_button,
            self.interval_up_button,
            self.start_down_button,
            self.start_up_button,
            self.end_down_button,
            self.end_up_button,
            self.day_buttons[0],
            self.day_buttons[1],
            self.day_buttons[2],
            self.day_buttons[3],
            self.day_buttons[4],
            self.day_buttons[5],
            self.day_buttons[6],
        ];
        for button in buttons {
            if let Some(button) = button {
                unsafe {
                    let _ = InvalidateRect(Some(button), None, true);
                }
            }
        }
        self.invalidate_main();
    }

    pub fn update_preview_bitmap(&mut self, path: &str) {
        if let Some(bitmap) = self.preview_bitmap.take() {
            unsafe {
                let _ = DeleteObject(HGDIOBJ(bitmap.0));
            }
        }
        if path.is_empty() {
            return;
        }
        self.preview_bitmap = create_shell_thumbnail(path, 360, 220);
    }

    pub fn update_library_scroll_limit(&mut self, client: &RECT) {
        let layout = get_library_layout(client);
        let rows = (self.library.len() as i32 + layout.columns - 1) / layout.columns;
        let content_height = if rows == 0 {
            0
        } else {
            rows * layout.tile_height + (rows - 1) * layout.gap
        };
        let view_height = layout.bottom - layout.top;
        self.library_max_scroll = (content_height - view_height).max(0);
        self.library_scroll = self.library_scroll.max(0).min(self.library_max_scroll);
    }

    pub fn clamp_selected_playlist(&mut self) {
        if self.playlists.is_empty() {
            self.selected_playlist_index = -1;
            self.playlist_items_scroll = 0;
            self.playlist_items_max_scroll = 0;
            return;
        }
        self.selected_playlist_index =
            self.selected_playlist_index.clamp(0, self.playlists.len() as i32 - 1);
    }

    pub fn update_playlist_scroll_limits(&mut self, client: &RECT) {
        self.clamp_selected_playlist();
        let layout = get_playlist_layout(client);
        let list_rect = get_playlist_list_rect(&layout);
        let list_rows = self.playlists.len() as i32;
        let list_content_height = if list_rows == 0 {
            0
        } else {
            list_rows * K_PLAYLIST_ROW_HEIGHT + (list_rows - 1) * K_PLAYLIST_ROW_GAP
        };
        let list_view_height = list_rect.bottom - list_rect.top;
        self.playlist_list_max_scroll = (list_content_height - list_view_height).max(0);
        self.playlist_list_scroll = self.playlist_list_scroll.clamp(0, self.playlist_list_max_scroll);

        let items_rect = get_playlist_items_list_rect(&layout);
        let item_count = self
            .selected_playlist_index
            .try_into()
            .ok()
            .and_then(|index: usize| self.playlists.get(index))
            .map_or(0, |playlist| playlist.items.len() as i32);
        let items_content_height = if item_count == 0 {
            0
        } else {
            item_count * K_PLAYLIST_ITEM_ROW_HEIGHT + (item_count - 1) * K_PLAYLIST_ITEM_ROW_GAP
        };
        let items_view_height = items_rect.bottom - items_rect.top;
        self.playlist_items_max_scroll = (items_content_height - items_view_height).max(0);
        self.playlist_items_scroll = self.playlist_items_scroll.clamp(0, self.playlist_items_max_scroll);
    }

    // ------------------------------------------------------------ playlist helpers

    pub fn find_active_playlist_index(&self) -> i32 {
        if self.rotation.active_playlist_id.is_empty() {
            return -1;
        }
        for (index, playlist) in self.playlists.iter().enumerate() {
            if ieq(&playlist.id, &self.rotation.active_playlist_id) {
                return index as i32;
            }
        }
        -1
    }

    pub fn is_selected_playlist_active(&self) -> bool {
        let Ok(index) = usize::try_from(self.selected_playlist_index) else {
            return false;
        };
        let Some(playlist) = self.playlists.get(index) else {
            return false;
        };
        ieq(&playlist.id, &self.rotation.active_playlist_id)
    }

    fn save_playlists_file(&self) {
        save_playlists(&self.playlists_file, &self.playlists);
    }

    fn update_playlist_paths_after_rename(&mut self, old_path: &str, new_path: &str) {
        let mut changed = false;
        for playlist in &mut self.playlists {
            for item in &mut playlist.items {
                if ieq(item, old_path) {
                    *item = new_path.to_string();
                    changed = true;
                }
            }
        }
        if changed {
            self.save_playlists_file();
        }
    }

    fn remove_path_from_playlists(&mut self, path: &str) {
        let mut changed = false;
        for playlist in &mut self.playlists {
            let before = playlist.items.len();
            playlist.items.retain(|item| !ieq(item, path));
            if playlist.items.len() != before {
                changed = true;
            }
        }
        if changed {
            self.save_playlists_file();
        }
    }

    fn rotation_interval_ms(&self) -> u64 {
        clamp_rotation_interval(self.rotation.interval_minutes) as u64 * 60 * 1000
    }

    fn reset_rotation_runtime(&mut self) {
        self.next_rotation_at = 0;
        if !self.rotation.enabled {
            self.schedule_was_active = false;
            return;
        }
        let now = local_system_time();
        let in_window = !self.rotation.schedule_enabled
            || is_within_schedule(
                &self.rotation,
                minute_of_day_from_system_time(now.wHour, now.wMinute),
                now.wDayOfWeek as i32,
            );
        self.schedule_was_active = in_window;
        if in_window {
            self.next_rotation_at = tick_count64() + self.rotation_interval_ms();
        }
    }

    fn tick_rotation(&mut self) {
        if !self.rotation.enabled {
            self.next_rotation_at = 0;
            return;
        }
        let now = local_system_time();
        let in_window = !self.rotation.schedule_enabled
            || is_within_schedule(
                &self.rotation,
                minute_of_day_from_system_time(now.wHour, now.wMinute),
                now.wDayOfWeek as i32,
            );
        let mut state_changed = false;

        if self.rotation.schedule_enabled {
            if in_window && !self.schedule_was_active {
                self.schedule_was_active = true;
                self.rotate_to_next_wallpaper(true);
                self.next_rotation_at = tick_count64() + self.rotation_interval_ms();
                self.invalidate_main();
                return;
            }
            if !in_window && self.schedule_was_active {
                self.schedule_was_active = false;
                self.next_rotation_at = 0;
                self.invalidate_main();
                return;
            }
            if !in_window {
                return;
            }
        } else if !self.schedule_was_active {
            self.schedule_was_active = true;
            state_changed = true;
        }

        let now_tick = tick_count64();
        if self.next_rotation_at == 0 {
            self.next_rotation_at = now_tick + self.rotation_interval_ms();
            if state_changed {
                self.invalidate_main();
            }
            return;
        }
        if now_tick >= self.next_rotation_at {
            self.rotate_to_next_wallpaper(true);
            self.next_rotation_at = now_tick + self.rotation_interval_ms();
            self.invalidate_main();
        } else if state_changed {
            self.invalidate_main();
        }
    }

    fn rotate_to_next_wallpaper(&mut self, quiet: bool) -> bool {
        let playlist_index = self.find_active_playlist_index();
        if playlist_index < 0 {
            if !quiet {
                dialogs::show_error("Choose a playlist for rotation first using \"Use for rotation\".");
            }
            return false;
        }
        let playlist = self.playlists[playlist_index as usize].clone();
        let count = playlist.items.len();
        if count == 0 {
            if !quiet {
                dialogs::show_error("The rotation playlist is empty. Add wallpapers to it first.");
            }
            return false;
        }

        let mut start = count;
        for (index, item) in playlist.items.iter().enumerate() {
            if !self.current_wallpaper.is_empty() && ieq(item, &self.current_wallpaper) {
                start = index;
                break;
            }
        }

        let mut candidates: Vec<String> = Vec::new();
        let mut consider = |index: usize, candidates: &mut Vec<String>| {
            let candidate = &playlist.items[index];
            if !is_available_playlist_item(candidate) {
                return;
            }
            if !self.current_wallpaper.is_empty() && ieq(candidate, &self.current_wallpaper) {
                return;
            }
            candidates.push(candidate.clone());
        };
        if start == count {
            for index in 0..count {
                consider(index, &mut candidates);
            }
        } else {
            for step in 1..count {
                consider((start + step) % count, &mut candidates);
            }
        }

        if candidates.len() > 1 && self.rotation.shuffle {
            shuffle(&mut candidates, &mut self.rotation_rng);
        }
        if candidates.is_empty() {
            if !quiet {
                dialogs::show_error(
                    "No other available wallpapers in the rotation playlist. Add wallpapers or check missing files.",
                );
            }
            return false;
        }
        for candidate in candidates {
            if self.apply_media(&candidate, !quiet) {
                return true;
            }
        }
        if !quiet {
            dialogs::show_error("None of the wallpapers in the rotation playlist could be loaded.");
        }
        false
    }

    // ------------------------------------------------------------ library & playlist actions

    fn delete_library_wallpaper(&mut self, index: usize) {
        if self.main_window.is_none() || index >= self.library.len() {
            return;
        }
        let item = &self.library[index];
        let path = item.path.clone();
        let deleting_current = !self.current_wallpaper.is_empty() && ieq(&self.current_wallpaper, &path);

        if !dialogs::confirm_delete_wallpaper(self.main_window.unwrap(), item, deleting_current) {
            return;
        }

        if deleting_current {
            self.wallpaper.clear_wallpaper();
            self.paused = false;
        }
        if let Err(error) = delete_library_item(&path) {
            if deleting_current {
                let _ = self.wallpaper.load_wallpaper(&path);
            }
            dialogs::show_error(&error);
            return;
        }
        if deleting_current {
            self.current_wallpaper.clear();
            self.write_setting("Wallpaper", "LastImage", "");
            self.update_preview_bitmap("");
        }
        self.remove_path_from_playlists(&path);
        refresh_library(&mut self.library);
        self.hovered_library_hit = LibraryHit::default();
        let mut client = RECT::default();
        if let Some(main) = self.main_window {
            unsafe {
                let _ = GetClientRect(main, &mut client);
            }
        }
        self.update_library_scroll_limit(&client);
        self.invalidate_main();
    }

    fn rename_library_wallpaper(&mut self, index: usize) {
        if self.main_window.is_none() || index >= self.library.len() {
            return;
        }
        let old_path = self.library[index].path.clone();
        let old_name = self.library[index].name.clone();
        let (initial_name, extension) = crate::util::split_file_name(&old_name);
        let initial_name = initial_name.to_string();
        let extension = extension.to_string();

        let Some(new_name) = dialogs::prompt_for_rename(
            self.main_window.unwrap(),
            &old_path,
            &initial_name,
            &extension,
        ) else {
            return;
        };

        let renaming_current = !self.current_wallpaper.is_empty() && ieq(&self.current_wallpaper, &old_path);
        if renaming_current {
            self.wallpaper.clear_wallpaper();
            self.paused = false;
        }
        match rename_library_item(&old_path, &new_name) {
            Ok(new_path) => {
                if renaming_current {
                    self.current_wallpaper = new_path.clone();
                    self.write_setting("Wallpaper", "LastImage", &new_path);
                    self.update_preview_bitmap(&new_path);
                    if let Err(error) = self.wallpaper.load_wallpaper(&new_path) {
                        dialogs::show_error(&error);
                    }
                }
                self.update_playlist_paths_after_rename(&old_path, &new_path);
            }
            Err(error) => {
                if renaming_current {
                    let _ = self.wallpaper.load_wallpaper(&old_path);
                }
                dialogs::show_error(&error);
                return;
            }
        }
        refresh_library(&mut self.library);
        self.hovered_library_hit = LibraryHit::default();
        let mut client = RECT::default();
        if let Some(main) = self.main_window {
            unsafe {
                let _ = GetClientRect(main, &mut client);
            }
        }
        self.update_library_scroll_limit(&client);
        self.invalidate_main();
    }

    fn new_playlist(&mut self) {
        let Some(main) = self.main_window else {
            return;
        };
        let taken: Vec<String> = self.playlists.iter().map(|playlist| playlist.name.clone()).collect();
        let Some(name) = dialogs::prompt_for_playlist_name(
            main,
            "New playlist",
            "NEW PLAYLIST",
            "Give this playlist a name. You can add wallpapers after creating it.",
            "Create",
            "",
            &taken,
        ) else {
            return;
        };
        let playlist = Playlist {
            id: generate_playlist_id(),
            name,
            items: Vec::new(),
        };
        self.playlists.push(playlist);
        self.selected_playlist_index = self.playlists.len() as i32 - 1;
        self.playlist_items_scroll = 0;
        if self.find_active_playlist_index() < 0 {
            self.rotation.active_playlist_id = self.playlists.last().unwrap().id.clone();
            self.save_rotation_settings();
            self.reset_rotation_runtime();
        }
        self.save_playlists_file();
        let mut client = RECT::default();
        unsafe {
            let _ = GetClientRect(main, &mut client);
        }
        self.update_playlist_scroll_limits(&client);
        self.playlist_list_scroll = self.playlist_list_max_scroll;
        self.invalidate_playlist_controls();
    }

    fn rename_selected_playlist(&mut self) {
        let Some(main) = self.main_window else {
            return;
        };
        self.clamp_selected_playlist();
        if self.selected_playlist_index < 0 {
            return;
        }
        let index = self.selected_playlist_index as usize;
        let taken: Vec<String> = self
            .playlists
            .iter()
            .enumerate()
            .filter(|(i, _)| *i != index)
            .map(|(_, playlist)| playlist.name.clone())
            .collect();
        let initial = self.playlists[index].name.clone();
        let Some(name) = dialogs::prompt_for_playlist_name(
            main,
            "Rename playlist",
            "RENAME PLAYLIST",
            "Choose a new name for this playlist.",
            "Save",
            &initial,
            &taken,
        ) else {
            return;
        };
        self.playlists[index].name = name;
        self.save_playlists_file();
        self.invalidate_playlist_controls();
    }

    fn delete_selected_playlist(&mut self) {
        let Some(main) = self.main_window else {
            return;
        };
        self.clamp_selected_playlist();
        if self.selected_playlist_index < 0 {
            return;
        }
        let index = self.selected_playlist_index as usize;
        let name = self.playlists[index].name.clone();
        let was_active = self.is_selected_playlist_active();
        let warning = if was_active {
            "This is the active rotation playlist. Rotation will move to another playlist if one exists."
        } else {
            ""
        };
        let message = format!(
            "\"{}\" will be removed from your playlists. Your library wallpapers are not deleted.",
            name
        );
        if !dialogs::confirm_dark_dialog(main, "Delete playlist", "DELETE PLAYLIST", &message, warning, "Delete") {
            return;
        }
        self.playlists.remove(index);
        if was_active {
            if self.playlists.is_empty() {
                self.rotation.active_playlist_id.clear();
            } else {
                let next_index = index.min(self.playlists.len() - 1);
                self.rotation.active_playlist_id = self.playlists[next_index].id.clone();
            }
            self.save_rotation_settings();
            self.reset_rotation_runtime();
        }
        if self.playlists.is_empty() {
            self.selected_playlist_index = -1;
        } else {
            self.selected_playlist_index = index.min(self.playlists.len() - 1) as i32;
        }
        self.playlist_items_scroll = 0;
        self.save_playlists_file();
        let mut client = RECT::default();
        unsafe {
            let _ = GetClientRect(main, &mut client);
        }
        self.update_playlist_scroll_limits(&client);
        self.invalidate_playlist_controls();
    }

    fn toggle_active_playlist(&mut self) {
        self.clamp_selected_playlist();
        if self.selected_playlist_index < 0 {
            return;
        }
        if self.is_selected_playlist_active() {
            self.rotation.active_playlist_id.clear();
        } else {
            self.rotation.active_playlist_id =
                self.playlists[self.selected_playlist_index as usize].id.clone();
        }
        self.save_rotation_settings();
        self.reset_rotation_runtime();
        self.invalidate_playlist_controls();
    }

    fn add_wallpapers_to_selected_playlist(&mut self) {
        let Some(main) = self.main_window else {
            return;
        };
        self.clamp_selected_playlist();
        if self.selected_playlist_index < 0 {
            dialogs::show_error("Create or select a playlist first.");
            return;
        }
        refresh_library(&mut self.library);
        if self.library.is_empty() {
            dialogs::show_error("Your library is empty. Choose a wallpaper first, then add it to a playlist.");
            return;
        }
        let playlist_index = self.selected_playlist_index as usize;
        let playlist_name = self.playlists[playlist_index].name.clone();
        let existing = self.playlists[playlist_index].items.clone();
        let Some(added) = dialogs::prompt_add_wallpapers(main, &playlist_name, &self.library, &existing) else {
            return;
        };
        let playlist = &mut self.playlists[playlist_index];
        let mut changed = false;
        for path in added {
            if !playlist.items.iter().any(|item| ieq(item, &path)) {
                playlist.items.push(path);
                changed = true;
            }
        }
        if changed {
            self.save_playlists_file();
            let mut client = RECT::default();
            unsafe {
                let _ = GetClientRect(main, &mut client);
            }
            self.update_playlist_scroll_limits(&client);
            self.invalidate_playlist_controls();
        }
    }

    fn move_selected_playlist_item(&mut self, index: i32, delta: i32) {
        self.clamp_selected_playlist();
        if self.selected_playlist_index < 0 {
            return;
        }
        let items = &mut self.playlists[self.selected_playlist_index as usize].items;
        let target = index + delta;
        if index < 0 || target < 0 || index as usize >= items.len() || target as usize >= items.len() {
            return;
        }
        items.swap(index as usize, target as usize);
        self.save_playlists_file();
        self.invalidate_playlist_controls();
    }

    fn remove_selected_playlist_item(&mut self, index: i32) {
        self.clamp_selected_playlist();
        if self.selected_playlist_index < 0 {
            return;
        }
        let items = &mut self.playlists[self.selected_playlist_index as usize].items;
        if index < 0 || index as usize >= items.len() {
            return;
        }
        items.remove(index as usize);
        self.save_playlists_file();
        if let Some(main) = self.main_window {
            let mut client = RECT::default();
            unsafe {
                let _ = GetClientRect(main, &mut client);
            }
            self.update_playlist_scroll_limits(&client);
        }
        self.invalidate_playlist_controls();
    }

    fn activate_playlist_item(&mut self, index: i32) {
        self.clamp_selected_playlist();
        if self.selected_playlist_index < 0 {
            return;
        }
        let Some(path) = self.playlists[self.selected_playlist_index as usize]
            .items
            .get(index.max(0) as usize)
            .cloned()
        else {
            return;
        };
        if !is_available_playlist_item(&path) {
            dialogs::show_error("This wallpaper is missing or no longer available. Remove it from the playlist or restore the file.");
            return;
        }
        self.apply_media(&path, true);
        self.invalidate_playlist_controls();
    }

    fn handle_playlist_hit(&mut self, client: &RECT, hit: PlaylistHit) {
        match hit.kind {
            PlaylistHitKind::None => {}
            PlaylistHitKind::PlaylistRow => {
                if hit.playlist_index >= 0
                    && (hit.playlist_index as usize) < self.playlists.len()
                    && self.selected_playlist_index != hit.playlist_index
                {
                    self.selected_playlist_index = hit.playlist_index;
                    self.playlist_items_scroll = 0;
                    self.update_playlist_scroll_limits(client);
                    self.invalidate_playlist_controls();
                }
            }
            PlaylistHitKind::ItemRow => self.activate_playlist_item(hit.item_index),
            PlaylistHitKind::ItemUp => self.move_selected_playlist_item(hit.item_index, -1),
            PlaylistHitKind::ItemDown => self.move_selected_playlist_item(hit.item_index, 1),
            PlaylistHitKind::ItemRemove => self.remove_selected_playlist_item(hit.item_index),
        }
    }

    fn hit_playlist_view(&mut self, client: &RECT, point: POINT) -> PlaylistHit {
        self.update_playlist_scroll_limits(client);
        let layout = get_playlist_layout(client);
        let list_rect = get_playlist_list_rect(&layout);
        if contains(&list_rect, point) {
            for index in 0..self.playlists.len() {
                let row = get_playlist_row_rect(&layout, self.playlist_list_scroll, index);
                if contains(&row, point) {
                    return PlaylistHit {
                        playlist_index: index as i32,
                        item_index: -1,
                        kind: PlaylistHitKind::PlaylistRow,
                    };
                }
            }
        }
        let items_rect = get_playlist_items_list_rect(&layout);
        if self.selected_playlist_index >= 0
            && (self.selected_playlist_index as usize) < self.playlists.len()
            && contains(&items_rect, point)
        {
            let playlist = &self.playlists[self.selected_playlist_index as usize];
            for index in 0..playlist.items.len() {
                let row = get_playlist_item_row_rect(&layout, self.playlist_items_scroll, index);
                if !contains(&row, point) {
                    continue;
                }
                let (up_rect, down_rect, remove_rect) = get_playlist_item_button_rects(&row);
                let kind = if contains(&up_rect, point) {
                    PlaylistHitKind::ItemUp
                } else if contains(&down_rect, point) {
                    PlaylistHitKind::ItemDown
                } else if contains(&remove_rect, point) {
                    PlaylistHitKind::ItemRemove
                } else {
                    PlaylistHitKind::ItemRow
                };
                return PlaylistHit {
                    playlist_index: self.selected_playlist_index,
                    item_index: index as i32,
                    kind,
                };
            }
        }
        PlaylistHit::default()
    }

    // ------------------------------------------------------------ wallpaper lifecycle

    fn try_attach_wallpaper(&mut self) -> Result<(), String> {
        if self.wallpaper.is_attached() {
            return Ok(());
        }
        let Some(worker_w) = find_desktop_worker_w() else {
            return Err("Waiting for the Windows desktop surface (Explorer WorkerW).".into());
        };
        self.wallpaper.destroy();
        if let Err(error) = self.wallpaper.create(self.instance, worker_w) {
            return Err(error);
        }
        self.wallpaper.set_fit_mode(self.fit_mode);
        self.wallpaper.set_muted(self.muted);
        self.paused = false;
        self.wallpaper.set_paused(false);
        if !self.current_wallpaper.is_empty() && std::path::Path::new(&self.current_wallpaper).exists() {
            let _ = self.wallpaper.load_wallpaper(&self.current_wallpaper);
        }
        Ok(())
    }

    pub fn apply_media(&mut self, path: &str, show_error: bool) -> bool {
        if path.is_empty() {
            return false;
        }
        if !self.wallpaper.is_attached() {
            let _ = self.try_attach_wallpaper();
        }
        if self.wallpaper.is_attached() {
            if let Err(error) = self.wallpaper.load_wallpaper(path) {
                if show_error {
                    dialogs::show_error(&error);
                }
                return false;
            }
        }
        self.current_wallpaper = path.to_string();
        self.write_setting("Wallpaper", "LastImage", path);
        self.update_preview_bitmap(path);
        self.paused = false;
        self.invalidate_main();
        true
    }

    fn choose_and_apply_media(&mut self) {
        let owner = self.main_window.or(self.control_window);
        let selected = choose_media_file(owner);
        if selected.is_empty() {
            return;
        }
        unsafe {
            let _ = SetCursor(LoadCursorW(None, IDC_WAIT).ok());
        }
        let mut library_path = import_into_library(&selected);
        if library_path.is_empty() {
            library_path = selected;
        }
        refresh_library(&mut self.library);
        self.hovered_library_hit = LibraryHit::default();
        self.library_scroll = 0;
        unsafe {
            let _ = SetCursor(LoadCursorW(None, IDC_ARROW).ok());
        }
        self.apply_media(&library_path, true);
    }

    fn set_fit_mode(&mut self, mode: FitMode) {
        self.fit_mode = mode;
        self.save_fit_mode_setting(mode);
        self.wallpaper.set_fit_mode(mode);
        Self::invalidate_button(self.fill_button);
        Self::invalidate_button(self.fit_button);
        self.invalidate_main();
    }

    fn set_view(&mut self, view: View) {
        if self.current_view == view {
            return;
        }
        self.current_view = view;
        self.hovered_library_hit = LibraryHit::default();
        self.hovered_playlist_hit = PlaylistHit::default();
        if view == View::Library || view == View::Playlist {
            refresh_library(&mut self.library);
        }
        if view == View::Playlist {
            self.clamp_selected_playlist();
        }
        if self.main_window.is_some() {
            self.layout_controls();
            self.invalidate_main();
            Self::invalidate_button(self.choose_button);
            self.invalidate_playlist_controls();
        }
    }

    fn show_main_window(&self) {
        let Some(window) = self.main_window else {
            return;
        };
        if !unsafe { IsWindow(Some(window)).as_bool() } {
            return;
        }
        unsafe {
            let _ = ShowWindow(window, SW_SHOWNORMAL);
            let _ = SetForegroundWindow(window);
            let _ = UpdateWindow(window);
        }
    }

    // ------------------------------------------------------------ button labels & layout

    fn is_selected_playlist_active_fn(&self) -> bool {
        self.is_selected_playlist_active()
    }

    pub fn button_label(&self, id: u32) -> String {
        match id {
            K_BUTTON_CHOOSE_IMAGE => {
                if self.current_view == View::Library {
                    "Add wallpaper".into()
                } else {
                    "Choose wallpaper".into()
                }
            }
            K_BUTTON_OPEN_LIBRARY => "Open library".into(),
            K_BUTTON_OPEN_SETTINGS => "Open settings folder".into(),
            K_BUTTON_OPEN_LIBRARY_FOLDER => "Open library folder".into(),
            K_BUTTON_FILL => "Fill (crop)".into(),
            K_BUTTON_FIT => "Fit (black bars)".into(),
            K_BUTTON_STARTUP => {
                if self.startup_enabled {
                    "Launch with Windows: On".into()
                } else {
                    "Launch with Windows: Off".into()
                }
            }
            K_BUTTON_UPDATE_CHECK => {
                if self.update_checking {
                    "Checking...".into()
                } else {
                    "Check for updates".into()
                }
            }
            K_BUTTON_UPDATE_INSTALL => {
                if self.update_installing {
                    "Installing...".into()
                } else if !self.update_info.exe_url.is_empty() || !self.update_info.setup_url.is_empty() {
                    format!("Install v{}", self.update_info.latest_version)
                } else {
                    "Open release".into()
                }
            }
            K_BUTTON_UPDATE_AUTO => {
                if self.auto_update_check {
                    "Auto-check updates: On".into()
                } else {
                    "Auto-check updates: Off".into()
                }
            }
            K_BUTTON_MUTE_AUDIO => {
                if self.muted {
                    "Audio: Muted".into()
                } else {
                    "Audio: On".into()
                }
            }
            K_BUTTON_PLAYLIST_NEW => "New".into(),
            K_BUTTON_PLAYLIST_RENAME => "Rename".into(),
            K_BUTTON_PLAYLIST_DELETE => "Delete".into(),
            K_BUTTON_PLAYLIST_ADD => "Add wallpapers".into(),
            K_BUTTON_PLAYLIST_ACTIVE => {
                if self.is_selected_playlist_active_fn() {
                    "Use for rotation: On".into()
                } else {
                    "Use for rotation: Off".into()
                }
            }
            K_BUTTON_ROTATION_ENABLED => {
                if self.rotation.enabled {
                    "Rotation: On".into()
                } else {
                    "Rotation: Off".into()
                }
            }
            K_BUTTON_ROTATION_SHUFFLE => {
                if self.rotation.shuffle {
                    "Shuffle: On".into()
                } else {
                    "Shuffle: Off".into()
                }
            }
            K_BUTTON_SCHEDULE_ENABLED => {
                if self.rotation.schedule_enabled {
                    "Schedule: On".into()
                } else {
                    "Schedule: Off".into()
                }
            }
            K_BUTTON_ROTATION_NEXT => "Next".into(),
            K_BUTTON_INTERVAL_DOWN | K_BUTTON_START_DOWN | K_BUTTON_END_DOWN => "\u{2212}".into(),
            K_BUTTON_INTERVAL_UP | K_BUTTON_START_UP | K_BUTTON_END_UP => "+".into(),
            _ if (K_BUTTON_DAY_MON..=K_BUTTON_DAY_SUN).contains(&id) => {
                DAY_LABELS[(id - K_BUTTON_DAY_MON) as usize].into()
            }
            _ => String::new(),
        }
    }

    pub fn draw_owner_button(&self, item: &DRAWITEMSTRUCT) {
        if item.CtlType != ODT_BUTTON {
            return;
        }
        let id = item.CtlID;
        let day_button = (K_BUTTON_DAY_MON..=K_BUTTON_DAY_SUN).contains(&id);
        let primary = id == K_BUTTON_CHOOSE_IMAGE
            || id == K_BUTTON_PLAYLIST_NEW
            || id == K_BUTTON_PLAYLIST_ADD
            || id == K_BUTTON_ROTATION_NEXT
            || id == K_BUTTON_UPDATE_INSTALL;
        let toggle = id == K_BUTTON_FILL
            || id == K_BUTTON_FIT
            || id == K_BUTTON_STARTUP
            || id == K_BUTTON_UPDATE_AUTO
            || id == K_BUTTON_MUTE_AUDIO
            || id == K_BUTTON_PLAYLIST_ACTIVE
            || id == K_BUTTON_ROTATION_ENABLED
            || id == K_BUTTON_ROTATION_SHUFFLE
            || id == K_BUTTON_SCHEDULE_ENABLED
            || day_button;
        let selected = (id == K_BUTTON_FILL && self.fit_mode == FitMode::Fill)
            || (id == K_BUTTON_FIT && self.fit_mode == FitMode::Fit)
            || (id == K_BUTTON_STARTUP && self.startup_enabled)
            || (id == K_BUTTON_UPDATE_AUTO && self.auto_update_check)
            || (id == K_BUTTON_MUTE_AUDIO && self.muted)
            || (id == K_BUTTON_PLAYLIST_ACTIVE && self.is_selected_playlist_active_fn())
            || (id == K_BUTTON_ROTATION_ENABLED && self.rotation.enabled)
            || (id == K_BUTTON_ROTATION_SHUFFLE && self.rotation.shuffle)
            || (id == K_BUTTON_SCHEDULE_ENABLED && self.rotation.schedule_enabled)
            || (day_button && (self.rotation.schedule_days_mask & (1u32 << (id - K_BUTTON_DAY_MON))) != 0);
        let mut tone = if primary || (toggle && selected) {
            ButtonTone::Primary
        } else {
            ButtonTone::Secondary
        };
        if id == K_BUTTON_PLAYLIST_DELETE {
            tone = ButtonTone::Danger;
        }
        let on_window_background = (id == K_BUTTON_CHOOSE_IMAGE && self.current_view == View::Library)
            || id == K_BUTTON_OPEN_SETTINGS
            || id == K_BUTTON_OPEN_LIBRARY_FOLDER;
        unsafe {
            draw_styled_button(
                item,
                &self.button_label(id),
                if on_window_background { K_WINDOW_BACKGROUND } else { K_CARD_BACKGROUND },
                tone,
            );
        }
    }

    fn place(control: Option<HWND>, visible: bool, x: i32, y: i32, w: i32, h: i32) {
        let Some(control) = control else {
            return;
        };
        unsafe {
            let _ = ShowWindow(control, if visible { SW_SHOW } else { SW_HIDE });
            let _ = MoveWindow(control, x, y, w, h, true);
            let _ = InvalidateRect(Some(control), None, true);
        }
    }

    fn place_rect(control: Option<HWND>, r: &RECT, visible: bool) {
        Self::place(control, visible, r.left, r.top, r.right - r.left, r.bottom - r.top);
    }

    fn layout_controls(&self) {
        let Some(window) = self.main_window else {
            return;
        };
        let mut client = RECT::default();
        unsafe {
            let _ = GetClientRect(window, &mut client);
        }
        let width = client.right - client.left;
        let overview = self.current_view == View::Overview;
        let library = self.current_view == View::Library;
        let playlist = self.current_view == View::Playlist;
        let settings = self.current_view == View::Settings;

        if overview {
            let metrics = get_overview_metrics(&client);
            let button_y = metrics.hero.bottom - 58;
            Self::place(self.choose_button, true, metrics.hero.left + 28, button_y, 178, 42);
            Self::place(self.library_button, true, metrics.hero.left + 28 + 178 + 12, button_y, 150, 42);
        } else if library {
            Self::place(self.choose_button, true, width - K_CONTENT_RIGHT_PADDING - 178, 20, 178, 42);
            Self::place(self.library_button, false, 0, 0, 0, 0);
        } else {
            Self::place(self.choose_button, false, 0, 0, 0, 0);
            Self::place(self.library_button, false, 0, 0, 0, 0);
        }

        let settings_layout = get_settings_layout(&client);
        Self::place_rect(self.fill_button, &settings_layout.fill_button, settings);
        Self::place_rect(self.fit_button, &settings_layout.fit_button, settings);
        Self::place_rect(self.startup_button, &settings_layout.startup_button, settings);
        Self::place_rect(self.update_check_button, &settings_layout.update_check_button, settings);
        Self::place_rect(
            self.update_install_button,
            &settings_layout.update_install_button,
            settings && self.update_info.update_available,
        );
        Self::place_rect(self.update_auto_button, &settings_layout.update_auto_button, settings);
        Self::place_rect(self.mute_button, &settings_layout.mute_button, settings);
        Self::place_rect(self.settings_button, &settings_layout.settings_folder_button, settings);
        Self::place_rect(self.library_folder_button, &settings_layout.library_folder_button, settings);

        if playlist {
            let layout = get_playlist_layout(&client);
            let (new_rect, rename_rect, delete_rect) = get_playlist_action_rects(&layout);
            Self::place_rect(self.playlist_new_button, &new_rect, true);
            Self::place_rect(self.playlist_rename_button, &rename_rect, true);
            Self::place_rect(self.playlist_delete_button, &delete_rect, true);
            let (add_rect, active_rect) = get_playlist_items_action_rects(&layout);
            Self::place_rect(self.playlist_add_button, &add_rect, true);
            Self::place_rect(self.playlist_active_button, &active_rect, true);
            let rotation_layout = get_rotation_layout(&layout);
            Self::place_rect(self.rotation_enabled_button, &rotation_layout.rot_enabled, true);
            Self::place_rect(self.rotation_shuffle_button, &rotation_layout.shuffle, true);
            Self::place_rect(self.rotation_next_button, &rotation_layout.next, true);
            Self::place_rect(self.interval_down_button, &rotation_layout.interval_down, true);
            Self::place_rect(self.interval_up_button, &rotation_layout.interval_up, true);
            let schedule_layout = get_schedule_layout(&layout);
            Self::place_rect(self.schedule_enabled_button, &schedule_layout.toggle, true);
            Self::place_rect(self.start_down_button, &schedule_layout.start_down, true);
            Self::place_rect(self.start_up_button, &schedule_layout.start_up, true);
            Self::place_rect(self.end_down_button, &schedule_layout.end_down, true);
            Self::place_rect(self.end_up_button, &schedule_layout.end_up, true);
            for index in 0..7 {
                Self::place_rect(self.day_buttons[index], &schedule_layout.day_buttons[index], true);
            }
        } else {
            for control in [
                self.playlist_new_button,
                self.playlist_rename_button,
                self.playlist_delete_button,
                self.playlist_add_button,
                self.playlist_active_button,
                self.rotation_enabled_button,
                self.rotation_shuffle_button,
                self.rotation_next_button,
                self.interval_down_button,
                self.interval_up_button,
                self.schedule_enabled_button,
                self.start_down_button,
                self.start_up_button,
                self.end_down_button,
                self.end_up_button,
            ] {
                Self::place(control, false, 0, 0, 0, 0);
            }
            for index in 0..7 {
                Self::place(self.day_buttons[index], false, 0, 0, 0, 0);
            }
        }
    }
}

pub fn is_available_playlist_item(path: &str) -> bool {
    if path.is_empty() || !is_supported_media_path(path) {
        return false;
    }
    let path_w = wide(path);
    unsafe {
        let attributes = GetFileAttributesW(pcwstr(&path_w));
        attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY.0) == 0
    }
}

fn get_settings_directory() -> String {
    unsafe {
        let Ok(path) = SHGetKnownFolderPath(&FOLDERID_LocalAppData, KF_FLAG_CREATE, None) else {
            return String::new();
        };
        let base = from_wide_ptr(path.0);
        windows::Win32::System::Com::CoTaskMemFree(Some(path.0 as *const c_void));
        let directory = format!("{}\\LumenWall", base);
        let directory_w = wide(&directory);
        let _ = windows::Win32::Storage::FileSystem::CreateDirectoryW(pcwstr(&directory_w), None);
        directory
    }
}

fn from_wide_ptr(ptr: *const u16) -> String {
    unsafe {
        let mut len = 0usize;
        while *ptr.add(len) != 0 {
            len += 1;
        }
        String::from_utf16_lossy(std::slice::from_raw_parts(ptr, len))
    }
}

fn get_settings_file_path() -> String {
    let directory = get_settings_directory();
    if directory.is_empty() {
        String::new()
    } else {
        format!("{}\\settings.ini", directory)
    }
}

fn get_playlists_file_path() -> String {
    let directory = get_settings_directory();
    if directory.is_empty() {
        String::new()
    } else {
        format!("{}\\playlists.ini", directory)
    }
}

fn get_executable_path() -> String {
    let mut path = vec![0u16; 32768];
    let length = unsafe {
        windows::Win32::System::LibraryLoader::GetModuleFileNameW(None, &mut path)
    };
    if length == 0 || length as usize >= path.len() {
        return String::new();
    }
    from_wide(&path[..length as usize])
}

fn is_startup_enabled() -> bool {
    const RUN_KEY: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    let run_key_w = wide(RUN_KEY);
    let value_w = wide("LumenWall");
    unsafe {
        let mut key = HKEY::default();
        if RegOpenKeyExW(
            HKEY_CURRENT_USER,
            pcwstr(&run_key_w),
            None,
            KEY_READ,
            &mut key,
        ) != ERROR_SUCCESS
        {
            return false;
        }
        let mut value_type = REG_VALUE_TYPE::default();
        let mut size: u32 = 0;
        let result = RegQueryValueExW(
            key,
            pcwstr(&value_w),
            None,
            Some(&mut value_type),
            None,
            Some(&mut size),
        );
        let _ = RegCloseKey(key);
        result == ERROR_SUCCESS && value_type == REG_SZ && size > 0
    }
}

fn set_startup_enabled(enable: bool) -> bool {
    const RUN_KEY: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    let run_key_w = wide(RUN_KEY);
    let value_w = wide("LumenWall");
    unsafe {
        if !enable {
            let result = RegDeleteKeyValueW(HKEY_CURRENT_USER, pcwstr(&run_key_w), pcwstr(&value_w));
            return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
        }
        let executable = get_executable_path();
        if executable.is_empty() {
            return false;
        }
        let command = format!("\"{}\"", executable);
        let command_w = wide(&command);
        let result = RegSetKeyValueW(
            HKEY_CURRENT_USER,
            pcwstr(&run_key_w),
            pcwstr(&value_w),
            REG_SZ.0,
            Some(command_w.as_ptr() as *const c_void),
            (command_w.len() * std::mem::size_of::<u16>()) as u32,
        );
        result == ERROR_SUCCESS
    }
}

fn choose_media_file(owner: Option<HWND>) -> String {
    let mut file_buffer = vec![0u16; 32768];
    let filter: Vec<u16> = "Supported wallpapers\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.mp4;*.m4v;*.mov;*.wmv;*.avi\0Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.tif;*.tiff;*.webp\0Videos\0*.mp4;*.m4v;*.mov;*.wmv;*.avi;*.mkv;*.webm\0All files\0*.*\0\0"
        .encode_utf16()
        .collect();
    let title_w = wide("Choose a wallpaper image or video");
    let mut dialog = OPENFILENAMEW {
        lStructSize: std::mem::size_of::<OPENFILENAMEW>() as u32,
        hwndOwner: owner.unwrap_or_default(),
        lpstrFilter: PCWSTR(filter.as_ptr()),
        lpstrFile: PWSTR(file_buffer.as_mut_ptr()),
        nMaxFile: file_buffer.len() as u32,
        lpstrTitle: pcwstr(&title_w),
        Flags: OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR,
        ..Default::default()
    };
    let accepted = unsafe { GetOpenFileNameW(&mut dialog).as_bool() };
    if accepted {
        from_wide(&file_buffer)
    } else {
        String::new()
    }
}

pub fn apply_dark_window_frame(window: HWND) {
    let dark_title_bar: i32 = 1;
    let rounded_corners: u32 = 2;
    unsafe {
        let _ = DwmSetWindowAttribute(
            window,
            DWMWINDOWATTRIBUTE(20),
            &dark_title_bar as *const i32 as *const c_void,
            std::mem::size_of::<i32>() as u32,
        );
        let _ = DwmSetWindowAttribute(
            window,
            DWMWINDOWATTRIBUTE(33),
            &rounded_corners as *const u32 as *const c_void,
            std::mem::size_of::<u32>() as u32,
        );
    }
    let _ = (dark_title_bar, rounded_corners);
}

fn is_foreground_fullscreen_app() -> bool {
    unsafe {
        let Some(foreground) = GetForegroundWindow().into() else {
            return false;
        };
        if !IsWindowVisible(foreground).as_bool() {
            return false;
        }
        let mut process_id = 0u32;
        GetWindowThreadProcessId(foreground, Some(&mut process_id));
        if process_id == std::process::id() {
            return false;
        }
        let mut class_name = [0u16; 256];
        let length = GetClassNameW(foreground, &mut class_name);
        if length > 0 {
            let class = from_wide(&class_name[..length as usize]);
            for ignored in [
                "Progman",
                "WorkerW",
                "Shell_TrayWnd",
                "Shell_SecondaryTrayWnd",
                "MultitaskingViewFrame",
                "ForegroundStaging",
            ] {
                if class == ignored {
                    return false;
                }
            }
        }
        if IsZoomed(foreground).as_bool() {
            return false;
        }
        let mut window_rect = RECT::default();
        if GetWindowRect(foreground, &mut window_rect).is_err() {
            return false;
        }
        let monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
        let mut monitor_info = MONITORINFO {
            cbSize: std::mem::size_of::<MONITORINFO>() as u32,
            ..Default::default()
        };
        if !GetMonitorInfoW(monitor, &mut monitor_info).as_bool() {
            return false;
        }
        let bounds = monitor_info.rcMonitor;
        let tolerance = 2;
        window_rect.left <= bounds.left + tolerance
            && window_rect.top <= bounds.top + tolerance
            && window_rect.right >= bounds.right - tolerance
            && window_rect.bottom >= bounds.bottom - tolerance
    }
}

fn open_folder(directory: &str) {
    if directory.is_empty() {
        return;
    }
    let dir_w = wide(directory);
    let owner = app().main_window;
    unsafe {
        ShellExecuteW(owner, w!("open"), pcwstr(&dir_w), PCWSTR::null(), None, SW_SHOWNORMAL);
    }
}

fn open_settings_folder() {
    open_folder(&get_settings_directory());
}

fn open_library_folder() {
    open_folder(&get_library_directory());
}

fn make_font(point_size: i32, weight: i32) -> Option<HFONT> {
    unsafe {
        let font = CreateFontW(
            -(point_size * 96 / 72),
            0,
            0,
            0,
            weight,
            0u32,
            0u32,
            0u32,
            DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            (DEFAULT_PITCH.0 | FF_DONTCARE.0) as u32,
            w!("Segoe UI"),
        );
        if font.0.is_null() {
            None
        } else {
            Some(font)
        }
    }
}

// ---------------------------------------------------------------- tray & windows

fn add_tray_icon(window: HWND) {
    let app = app();
    let mut icon = NOTIFYICONDATAW::default();
    icon.cbSize = std::mem::size_of::<NOTIFYICONDATAW>() as u32;
    icon.hWnd = window;
    icon.uID = K_TRAY_ICON_ID;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = K_TRAY_MESSAGE;
    icon.hIcon = app.app_small_icon.unwrap_or_else(|| unsafe {
        LoadIconW(None, IDI_APPLICATION).unwrap_or_default()
    });
    let tip: Vec<u16> = "LumenWall - lightweight desktop wallpaper".encode_utf16().collect();
    for (index, unit) in tip.iter().enumerate().take(icon.szTip.len() - 1) {
        icon.szTip[index] = *unit;
    }
    app.tray_icon = icon;
    unsafe {
        let _ = Shell_NotifyIconW(NIM_ADD, &app.tray_icon);
    }
}

fn remove_tray_icon() {
    let app = app();
    if app.tray_icon.hWnd.0 != std::ptr::null_mut() {
        unsafe {
            let _ = Shell_NotifyIconW(NIM_DELETE, &app.tray_icon);
        }
    }
    app.tray_icon = NOTIFYICONDATAW::default();
}

fn destroy_app_icons() {
    let app = app();
    unsafe {
        if let Some(icon) = app.app_small_icon.take() {
            let _ = DestroyIcon(icon);
        }
        if let Some(icon) = app.app_large_icon.take() {
            if Some(icon) != app.app_small_icon {
                let _ = DestroyIcon(icon);
            }
        }
    }
}

fn show_tray_menu(window: HWND) {
    unsafe {
        let Ok(menu) = CreatePopupMenu() else {
            return;
        };
        let _ = AppendMenuW(menu, MF_STRING, K_COMMAND_OPEN as usize, w!("Open LumenWall"));
        let _ = AppendMenuW(menu, MF_STRING, K_COMMAND_CHOOSE_IMAGE as usize, w!("Choose wallpaper..."));
        let _ = AppendMenuW(menu, MF_STRING, K_COMMAND_OPEN_LIBRARY as usize, w!("Open library"));
        let _ = AppendMenuW(menu, MF_STRING, K_COMMAND_OPEN_SETTINGS as usize, w!("Open settings folder"));
        let _ = AppendMenuW(menu, MF_STRING, K_COMMAND_CHECK_UPDATES as usize, w!("Check for updates..."));
        let _ = AppendMenuW(menu, MF_SEPARATOR, 0, PCWSTR::null());
        let _ = AppendMenuW(menu, MF_STRING, K_COMMAND_EXIT as usize, w!("Exit LumenWall"));

        let mut cursor = POINT::default();
        let _ = GetCursorPos(&mut cursor);
        let _ = SetForegroundWindow(window);
        let command = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            cursor.x,
            cursor.y,
            None,
            window,
            None,
        );
        let _ = DestroyMenu(menu);
        let _ = PostMessageW(Some(window), WM_NULL, WPARAM(0), LPARAM(0));
        if command.0 != 0 {
            let _ = PostMessageW(Some(window), WM_COMMAND, WPARAM(command.0 as usize), LPARAM(0));
        }
    }
}

unsafe fn make_button(parent: HWND, text: &str, id: u32) -> Option<HWND> {
    let text_w = wide(text);
    let instance = app().instance;
    CreateWindowExW(
        WINDOW_EX_STYLE(0),
        w!("BUTTON"),
        pcwstr(&text_w),
        WS_CHILD | WS_TABSTOP | WINDOW_STYLE(BS_OWNERDRAW as u32),
        0,
        0,
        10,
        10,
        Some(parent),
        Some(HMENU(id as usize as *mut c_void)),
        Some(instance),
        None,
    )
    .ok()
}

pub fn create_main_window(instance: HINSTANCE) -> Option<HWND> {
    unsafe {
        let icon = app()
            .app_large_icon
            .unwrap_or_else(|| LoadIconW(None, IDI_APPLICATION).unwrap_or_default());
        let small_icon = app().app_small_icon.unwrap_or(icon);
        let window_class = WNDCLASSEXW {
            cbSize: std::mem::size_of::<WNDCLASSEXW>() as u32,
            style: CS_HREDRAW | CS_VREDRAW,
            lpfnWndProc: Some(main_window_proc),
            cbClsExtra: 0,
            cbWndExtra: 0,
            hInstance: instance,
            hIcon: icon,
            hCursor: LoadCursorW(None, IDC_ARROW).unwrap_or_default(),
            hbrBackground: HBRUSH::default(),
            lpszMenuName: PCWSTR::null(),
            lpszClassName: MAIN_WINDOW_CLASS,
            hIconSm: small_icon,
        };
        let atom = RegisterClassExW(&window_class);
        if atom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS {
            return None;
        }
        let mut bounds = RECT {
            left: 0,
            top: 0,
            right: 1120,
            bottom: 780,
        };
        let style = WINDOW_STYLE(WS_OVERLAPPEDWINDOW.0 & !WS_MAXIMIZEBOX.0);
        let _ = AdjustWindowRectEx(&mut bounds, style, false, WS_EX_APPWINDOW);
        let window = CreateWindowExW(
            WS_EX_APPWINDOW,
            MAIN_WINDOW_CLASS,
            w!("LumenWall"),
            style,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            bounds.right - bounds.left,
            bounds.bottom - bounds.top,
            None,
            None,
            Some(instance),
            None,
        )
        .ok()?;
        apply_dark_window_frame(window);
        Some(window)
    }
}

fn create_control_window(instance: HINSTANCE) -> Option<HWND> {
    unsafe {
        let icon = app()
            .app_large_icon
            .unwrap_or_else(|| LoadIconW(None, IDI_APPLICATION).unwrap_or_default());
        let small_icon = app().app_small_icon.unwrap_or(icon);
        let window_class = WNDCLASSEXW {
            cbSize: std::mem::size_of::<WNDCLASSEXW>() as u32,
            style: WNDCLASS_STYLES(0),
            lpfnWndProc: Some(control_window_proc),
            cbClsExtra: 0,
            cbWndExtra: 0,
            hInstance: instance,
            hIcon: icon,
            hCursor: LoadCursorW(None, IDC_ARROW).unwrap_or_default(),
            hbrBackground: HBRUSH::default(),
            lpszMenuName: PCWSTR::null(),
            lpszClassName: CONTROL_WINDOW_CLASS,
            hIconSm: small_icon,
        };
        let atom = RegisterClassExW(&window_class);
        if atom == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS {
            return None;
        }
        CreateWindowExW(
            WS_EX_TOOLWINDOW,
            CONTROL_WINDOW_CLASS,
            w!("LumenWall control"),
            WS_POPUP,
            0,
            0,
            0,
            0,
            None,
            None,
            Some(instance),
            None,
        )
        .ok()
    }
}

// ---------------------------------------------------------------- main window proc

unsafe extern "system" fn main_window_proc(
    window: HWND,
    message: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    match message {
        WM_CREATE => {
            let app = app();
            app.button_font = make_font(10, 600);
            app.title_font = make_font(18, 700);
            app.heading_font = make_font(17, 600);
            app.body_font = make_font(11, 400);
            app.small_font = make_font(9, 600);
            app.card_title_font = make_font(10, 600);
            if let Some(logo) = app.branding_logo.take() {
                let _ = DeleteObject(HGDIOBJ(logo.0));
            }
            const LOGO_BYTES: &[u8] = include_bytes!("../assets/branding/lumenwall-logo-dark.png");
            if let Some((bitmap, width, height)) = load_bitmap_from_bytes_wic(LOGO_BYTES) {
                app.branding_logo = Some(bitmap);
                app.branding_logo_width = width;
                app.branding_logo_height = height;
            }
            app.choose_button = make_button(window, "Choose wallpaper", K_BUTTON_CHOOSE_IMAGE);
            app.library_button = make_button(window, "Open library", K_BUTTON_OPEN_LIBRARY);
            app.settings_button = make_button(window, "Open settings folder", K_BUTTON_OPEN_SETTINGS);
            app.fill_button = make_button(window, "Fill (crop)", K_BUTTON_FILL);
            app.fit_button = make_button(window, "Fit (black bars)", K_BUTTON_FIT);
            app.startup_button = make_button(window, "Launch with Windows: Off", K_BUTTON_STARTUP);
            app.library_folder_button = make_button(window, "Open library folder", K_BUTTON_OPEN_LIBRARY_FOLDER);
            app.update_check_button = make_button(window, "Check for updates", K_BUTTON_UPDATE_CHECK);
            app.update_install_button = make_button(window, "Install update", K_BUTTON_UPDATE_INSTALL);
            app.update_auto_button = make_button(window, "Auto-check updates: On", K_BUTTON_UPDATE_AUTO);
            app.mute_button = make_button(window, "Audio: On", K_BUTTON_MUTE_AUDIO);
            app.playlist_new_button = make_button(window, "New", K_BUTTON_PLAYLIST_NEW);
            app.playlist_rename_button = make_button(window, "Rename", K_BUTTON_PLAYLIST_RENAME);
            app.playlist_delete_button = make_button(window, "Delete", K_BUTTON_PLAYLIST_DELETE);
            app.playlist_add_button = make_button(window, "Add wallpapers", K_BUTTON_PLAYLIST_ADD);
            app.playlist_active_button = make_button(window, "Use for rotation: Off", K_BUTTON_PLAYLIST_ACTIVE);
            app.rotation_enabled_button = make_button(window, "Rotation: Off", K_BUTTON_ROTATION_ENABLED);
            app.rotation_shuffle_button = make_button(window, "Shuffle: Off", K_BUTTON_ROTATION_SHUFFLE);
            app.schedule_enabled_button = make_button(window, "Schedule: Off", K_BUTTON_SCHEDULE_ENABLED);
            app.rotation_next_button = make_button(window, "Next", K_BUTTON_ROTATION_NEXT);
            app.interval_down_button = make_button(window, "\u{2212}", K_BUTTON_INTERVAL_DOWN);
            app.interval_up_button = make_button(window, "+", K_BUTTON_INTERVAL_UP);
            app.start_down_button = make_button(window, "\u{2212}", K_BUTTON_START_DOWN);
            app.start_up_button = make_button(window, "+", K_BUTTON_START_UP);
            app.end_down_button = make_button(window, "\u{2212}", K_BUTTON_END_DOWN);
            app.end_up_button = make_button(window, "+", K_BUTTON_END_UP);
            for index in 0..7 {
                app.day_buttons[index] = make_button(window, DAY_LABELS[index], K_BUTTON_DAY_MON + index as u32);
            }
            app.layout_controls();
            LRESULT(0)
        }
        WM_SIZE => {
            let app = app();
            app.layout_controls();
            let mut client = RECT::default();
            let _ = GetClientRect(window, &mut client);
            if app.current_view == View::Library {
                app.update_library_scroll_limit(&client);
            }
            if app.current_view == View::Playlist {
                app.update_playlist_scroll_limits(&client);
            }
            let _ = InvalidateRect(Some(window), None, false);
            LRESULT(0)
        }
        WM_GETMINMAXINFO => {
            let limits = &mut *(lparam.0 as *mut MINMAXINFO);
            limits.ptMinTrackSize.x = 980;
            limits.ptMinTrackSize.y = 700;
            LRESULT(0)
        }
        WM_COMMAND => {
            handle_main_command(window, (wparam.0 & 0xFFFF) as u32);
            LRESULT(0)
        }
        WM_MOUSEMOVE => {
            handle_main_mouse_move(window, lparam);
            LRESULT(0)
        }
        0x02A3 => {
            // WM_MOUSELEAVE
            handle_main_mouse_leave(window);
            LRESULT(0)
        }
        WM_LBUTTONUP => {
            handle_main_click(window, lparam);
            LRESULT(0)
        }
        WM_MOUSEWHEEL => {
            handle_main_wheel(window, wparam, lparam);
            LRESULT(0)
        }
        WM_DRAWITEM => {
            let item = &*(lparam.0 as *const DRAWITEMSTRUCT);
            app().draw_owner_button(item);
            LRESULT(1)
        }
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let dc = BeginPaint(window, &mut paint);
            let mut client = RECT::default();
            let _ = GetClientRect(window, &mut client);
            let app = app();
            if app.current_view == View::Library {
                app.update_library_scroll_limit(&client);
            }
            if app.current_view == View::Playlist {
                app.clamp_selected_playlist();
                app.update_playlist_scroll_limits(&client);
            }
            draw_main_window(app, dc, &client);
            let _ = EndPaint(window, &paint);
            LRESULT(0)
        }
        WM_ERASEBKGND => LRESULT(1),
        WM_CLOSE => {
            let _ = ShowWindow(window, SW_HIDE);
            LRESULT(0)
        }
        WM_DESTROY => {
            let app = app();
            app.choose_button = None;
            app.library_button = None;
            app.settings_button = None;
            app.fill_button = None;
            app.fit_button = None;
            app.startup_button = None;
            app.library_folder_button = None;
            app.update_check_button = None;
            app.update_install_button = None;
            app.update_auto_button = None;
            app.mute_button = None;
            app.playlist_new_button = None;
            app.playlist_rename_button = None;
            app.playlist_delete_button = None;
            app.playlist_add_button = None;
            app.playlist_active_button = None;
            app.rotation_enabled_button = None;
            app.rotation_shuffle_button = None;
            app.schedule_enabled_button = None;
            app.rotation_next_button = None;
            app.interval_down_button = None;
            app.interval_up_button = None;
            app.start_down_button = None;
            app.start_up_button = None;
            app.end_down_button = None;
            app.end_up_button = None;
            app.day_buttons = [None; 7];
            for font in [
                app.button_font.take(),
                app.title_font.take(),
                app.heading_font.take(),
                app.body_font.take(),
                app.small_font.take(),
                app.card_title_font.take(),
            ] {
                if let Some(font) = font {
                    let _ = DeleteObject(HGDIOBJ(font.0));
                }
            }
            if let Some(bitmap) = app.preview_bitmap.take() {
                let _ = DeleteObject(HGDIOBJ(bitmap.0));
            }
            if let Some(bitmap) = app.branding_logo.take() {
                let _ = DeleteObject(HGDIOBJ(bitmap.0));
            }
            app.branding_logo_width = 0;
            app.branding_logo_height = 0;
            app.library.clear();
            app.hovered_library_hit = LibraryHit::default();
            app.hovered_playlist_hit = PlaylistHit::default();
            app.tracking_library_mouse = false;
            app.tracking_playlist_mouse = false;
            app.main_window = None;
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

fn handle_main_command(window: HWND, id: u32) {
    let app = app();
    match id {
        K_BUTTON_CHOOSE_IMAGE | K_COMMAND_CHOOSE_IMAGE => app.choose_and_apply_media(),
        K_BUTTON_OPEN_LIBRARY => app.set_view(View::Library),
        K_BUTTON_OPEN_SETTINGS | K_COMMAND_OPEN_SETTINGS => open_settings_folder(),
        K_BUTTON_OPEN_LIBRARY_FOLDER => open_library_folder(),
        K_BUTTON_FILL => app.set_fit_mode(FitMode::Fill),
        K_BUTTON_FIT => app.set_fit_mode(FitMode::Fit),
        K_BUTTON_MUTE_AUDIO => {
            app.muted = !app.muted;
            let muted = app.muted;
            app.write_setting("Playback", "Muted", if muted { "1" } else { "0" });
            app.wallpaper.set_muted(muted);
            App::invalidate_button(app.mute_button);
            app.invalidate_main();
        }
        K_BUTTON_STARTUP => {
            let next = !app.startup_enabled;
            if set_startup_enabled(next) {
                app.startup_enabled = next;
                App::invalidate_button(app.startup_button);
            } else {
                dialogs::show_error("LumenWall could not update the Windows startup setting.");
            }
        }
        K_BUTTON_UPDATE_CHECK => {
            if !app.update_checking && !app.update_installing {
                if let Some(control) = app.control_window {
                    app.update_checking = true;
                    app.update_silent_check = false;
                    app.update_status_text = "Checking GitHub Releases...".into();
                    App::invalidate_button(app.update_check_button);
                    app.invalidate_main();
                    let control_ptr = control.0 as isize;
                    std::thread::spawn(move || {
                        let info = check_for_updates(APP_VERSION);
                        let ptr = Box::into_raw(Box::new(info));
                        let control = HWND(control_ptr as *mut c_void);
                        if unsafe {
                            PostMessageW(
                                Some(control),
                                K_APP_UPDATE_CHECKED_MESSAGE,
                                WPARAM(0),
                                LPARAM(ptr as isize),
                            )
                        }
                        .is_err()
                        {
                            unsafe {
                                drop(Box::from_raw(ptr));
                            }
                        }
                    });
                }
            }
        }
        K_BUTTON_UPDATE_INSTALL => {
            if !app.update_checking && !app.update_installing && app.update_info.update_available {
                if let Some(control) = app.control_window {
                    app.update_installing = true;
                    app.update_status_text = format!(
                        "Downloading update v{}...",
                        app.update_info.latest_version
                    );
                    App::invalidate_button(app.update_install_button);
                    app.invalidate_main();
                    let info = app.update_info.clone();
                    let pid = std::process::id();
                    let exe_path = get_executable_path();
                    let control_ptr = control.0 as isize;
                    std::thread::spawn(move || {
                        let result = download_and_apply_update(&info, pid, &exe_path);
                        let ptr = Box::into_raw(Box::new(result));
                        let control = HWND(control_ptr as *mut c_void);
                        if unsafe {
                            PostMessageW(
                                Some(control),
                                K_APP_UPDATE_INSTALLED_MESSAGE,
                                WPARAM(0),
                                LPARAM(ptr as isize),
                            )
                        }
                        .is_err()
                        {
                            unsafe {
                                drop(Box::from_raw(ptr));
                            }
                        }
                    });
                }
            }
        }
        K_BUTTON_UPDATE_AUTO => {
            app.auto_update_check = !app.auto_update_check;
            let enabled = app.auto_update_check;
            app.save_auto_update_setting(enabled);
            App::invalidate_button(app.update_auto_button);
        }
        K_BUTTON_PLAYLIST_NEW => app.new_playlist(),
        K_BUTTON_PLAYLIST_RENAME => app.rename_selected_playlist(),
        K_BUTTON_PLAYLIST_DELETE => app.delete_selected_playlist(),
        K_BUTTON_PLAYLIST_ADD => app.add_wallpapers_to_selected_playlist(),
        K_BUTTON_PLAYLIST_ACTIVE => app.toggle_active_playlist(),
        K_BUTTON_ROTATION_ENABLED => {
            app.rotation.enabled = !app.rotation.enabled;
            app.save_rotation_settings();
            app.reset_rotation_runtime();
            app.invalidate_playlist_controls();
        }
        K_BUTTON_ROTATION_SHUFFLE => {
            app.rotation.shuffle = !app.rotation.shuffle;
            app.save_rotation_settings();
            app.invalidate_playlist_controls();
        }
        K_BUTTON_SCHEDULE_ENABLED => {
            app.rotation.schedule_enabled = !app.rotation.schedule_enabled;
            app.save_rotation_settings();
            app.reset_rotation_runtime();
            app.invalidate_playlist_controls();
        }
        K_BUTTON_ROTATION_NEXT => {
            let rotated = app.rotate_to_next_wallpaper(false);
            if rotated && app.rotation.enabled {
                let now = local_system_time();
                let in_window = !app.rotation.schedule_enabled
                    || is_within_schedule(
                        &app.rotation,
                        minute_of_day_from_system_time(now.wHour, now.wMinute),
                        now.wDayOfWeek as i32,
                    );
                if in_window {
                    app.schedule_was_active = true;
                    app.next_rotation_at = tick_count64() + app.rotation_interval_ms();
                }
            }
            app.invalidate_playlist_controls();
        }
        K_BUTTON_INTERVAL_DOWN | K_BUTTON_INTERVAL_UP => {
            let direction = if id == K_BUTTON_INTERVAL_UP { 1 } else { -1 };
            let stepped = step_rotation_interval(app.rotation.interval_minutes, direction);
            if stepped != app.rotation.interval_minutes {
                app.rotation.interval_minutes = stepped;
                app.save_rotation_settings();
                app.reset_rotation_runtime();
                app.invalidate_playlist_controls();
            }
        }
        K_BUTTON_START_DOWN | K_BUTTON_START_UP => {
            app.rotation.schedule_start_minutes = adjust_minutes_of_day(
                app.rotation.schedule_start_minutes,
                if id == K_BUTTON_START_UP { 30 } else { -30 },
            );
            app.save_rotation_settings();
            app.reset_rotation_runtime();
            app.invalidate_playlist_controls();
        }
        K_BUTTON_END_DOWN | K_BUTTON_END_UP => {
            app.rotation.schedule_end_minutes = adjust_minutes_of_day(
                app.rotation.schedule_end_minutes,
                if id == K_BUTTON_END_UP { 30 } else { -30 },
            );
            app.save_rotation_settings();
            app.reset_rotation_runtime();
            app.invalidate_playlist_controls();
        }
        _ if (K_BUTTON_DAY_MON..=K_BUTTON_DAY_SUN).contains(&id) => {
            let bit = 1u32 << (id - K_BUTTON_DAY_MON);
            app.rotation.schedule_days_mask ^= bit;
            app.rotation.schedule_days_mask &= 0x7F;
            app.save_rotation_settings();
            app.reset_rotation_runtime();
            app.invalidate_playlist_controls();
        }
        _ => {}
    }
}

fn handle_main_mouse_move(window: HWND, lparam: LPARAM) {
    let app = app();
    if app.current_view != View::Library && app.current_view != View::Playlist {
        return;
    }
    let mut client = RECT::default();
    unsafe {
        let _ = GetClientRect(window, &mut client);
    }
    let point = POINT {
        x: (lparam.0 & 0xFFFF) as i16 as i32,
        y: ((lparam.0 >> 16) & 0xFFFF) as i16 as i32,
    };

    if app.current_view == View::Library {
        if !app.tracking_library_mouse {
            let mut track = TRACKMOUSEEVENT {
                cbSize: std::mem::size_of::<TRACKMOUSEEVENT>() as u32,
                dwFlags: TME_LEAVE,
                hwndTrack: window,
                dwHoverTime: 0,
            };
            if unsafe { TrackMouseEvent(&mut track) }.is_ok() {
                app.tracking_library_mouse = true;
            }
        }
        let next = hit_library_item(&client, point, app.library.len(), app.library_scroll);
        if next != app.hovered_library_hit {
            let previous = app.hovered_library_hit;
            app.hovered_library_hit = next;
            let layout = get_library_layout(&client);
            let view_rect = rect(layout.left, layout.top, layout.right, layout.bottom);
            let invalidate_tile = |index: i32| {
                if index < 0 || index as usize >= app.library.len() {
                    return;
                }
                let tile = get_library_tile_rect(&layout, app.library_scroll, index as usize);
                if let Some(clipped) = intersect(&tile, &view_rect) {
                    unsafe {
                        let _ = InvalidateRect(Some(window), Some(&clipped), false);
                    }
                }
            };
            invalidate_tile(previous.index);
            if next.index != previous.index {
                invalidate_tile(next.index);
            }
        }
        return;
    }

    if !app.tracking_playlist_mouse {
        let mut track = TRACKMOUSEEVENT {
            cbSize: std::mem::size_of::<TRACKMOUSEEVENT>() as u32,
            dwFlags: TME_LEAVE,
            hwndTrack: window,
            dwHoverTime: 0,
        };
        if unsafe { TrackMouseEvent(&mut track) }.is_ok() {
            app.tracking_playlist_mouse = true;
        }
    }
    let next = app.hit_playlist_view(&client, point);
    if next != app.hovered_playlist_hit {
        app.hovered_playlist_hit = next;
        app.invalidate_main();
    }
}

fn handle_main_mouse_leave(window: HWND) {
    let app = app();
    app.tracking_library_mouse = false;
    app.tracking_playlist_mouse = false;
    if app.hovered_library_hit.index >= 0 {
        let mut client = RECT::default();
        unsafe {
            let _ = GetClientRect(window, &mut client);
        }
        let layout = get_library_layout(&client);
        if (app.hovered_library_hit.index as usize) < app.library.len() {
            let tile = get_library_tile_rect(
                &layout,
                app.library_scroll,
                app.hovered_library_hit.index as usize,
            );
            let view_rect = rect(layout.left, layout.top, layout.right, layout.bottom);
            if let Some(clipped) = intersect(&tile, &view_rect) {
                unsafe {
                    let _ = InvalidateRect(Some(window), Some(&clipped), false);
                }
            }
        }
        app.hovered_library_hit = LibraryHit::default();
    }
    if app.hovered_playlist_hit.kind != PlaylistHitKind::None {
        app.hovered_playlist_hit = PlaylistHit::default();
        app.invalidate_main();
    }
}

fn handle_main_click(window: HWND, lparam: LPARAM) {
    let app = app();
    let point = POINT {
        x: (lparam.0 & 0xFFFF) as i16 as i32,
        y: ((lparam.0 >> 16) & 0xFFFF) as i16 as i32,
    };
    let nav = hit_sidebar_nav(point);
    if nav >= 0 {
        app.set_view(View::from_index(nav));
        return;
    }
    let mut client = RECT::default();
    unsafe {
        let _ = GetClientRect(window, &mut client);
    }
    if app.current_view == View::Library {
        let hit = hit_library_item(&client, point, app.library.len(), app.library_scroll);
        if hit.index >= 0 && (hit.index as usize) < app.library.len() {
            match hit.kind {
                LibraryHitKind::Delete => app.delete_library_wallpaper(hit.index as usize),
                LibraryHitKind::Rename => app.rename_library_wallpaper(hit.index as usize),
                LibraryHitKind::Tile => {
                    let path = app.library[hit.index as usize].path.clone();
                    app.apply_media(&path, true);
                }
                LibraryHitKind::None => {}
            }
        }
    } else if app.current_view == View::Playlist {
        let hit = app.hit_playlist_view(&client, point);
        app.handle_playlist_hit(&client, hit);
    }
}

fn handle_main_wheel(window: HWND, wparam: WPARAM, lparam: LPARAM) {
    let app = app();
    let mut client = RECT::default();
    unsafe {
        let _ = GetClientRect(window, &mut client);
    }
    let delta = ((wparam.0 >> 16) & 0xFFFF) as i16 as i32;
    let steps = if delta == 0 {
        0
    } else if delta > 0 {
        1
    } else {
        -1
    };
    if app.current_view == View::Library {
        app.update_library_scroll_limit(&client);
        app.library_scroll -= steps * 72;
        app.update_library_scroll_limit(&client);
        app.invalidate_main();
        return;
    }
    if app.current_view == View::Playlist {
        let mut point = POINT {
            x: (lparam.0 & 0xFFFF) as i16 as i32,
            y: ((lparam.0 >> 16) & 0xFFFF) as i16 as i32,
        };
        unsafe {
            let _ = ScreenToClient(window, &mut point);
        }
        app.update_playlist_scroll_limits(&client);
        let layout = get_playlist_layout(&client);
        let list_rect = get_playlist_list_rect(&layout);
        let items_rect = get_playlist_items_list_rect(&layout);
        if contains(&list_rect, point) {
            app.playlist_list_scroll -= steps * 72;
            app.update_playlist_scroll_limits(&client);
            app.invalidate_main();
        } else if contains(&items_rect, point) {
            app.playlist_items_scroll -= steps * 72;
            app.update_playlist_scroll_limits(&client);
            app.invalidate_main();
        }
    }
}

// ---------------------------------------------------------------- control window proc

unsafe extern "system" fn control_window_proc(
    window: HWND,
    message: u32,
    wparam: WPARAM,
    lparam: LPARAM,
) -> LRESULT {
    if app().taskbar_created_message != 0 && message == app().taskbar_created_message {
        add_tray_icon(window);
        return LRESULT(0);
    }
    match message {
        WM_COMMAND => {
            let id = (wparam.0 & 0xFFFF) as u32;
            let app = app();
            match id {
                K_COMMAND_OPEN => app.show_main_window(),
                K_COMMAND_CHOOSE_IMAGE => {
                    app.show_main_window();
                    app.choose_and_apply_media();
                }
                K_COMMAND_OPEN_LIBRARY => {
                    app.show_main_window();
                    app.set_view(View::Library);
                }
                K_COMMAND_OPEN_SETTINGS => open_settings_folder(),
                K_COMMAND_CHECK_UPDATES => {
                    app.show_main_window();
                    app.set_view(View::Settings);
                    if let Some(main) = app.main_window {
                        let _ = PostMessageW(
                            Some(main),
                            WM_COMMAND,
                            WPARAM(K_BUTTON_UPDATE_CHECK as usize),
                            LPARAM(0),
                        );
                    }
                }
                K_COMMAND_EXIT => {
                    let _ = DestroyWindow(window);
                }
                _ => {}
            }
            LRESULT(0)
        }
        K_APP_UPDATE_CHECKED_MESSAGE => {
            let info = Box::from_raw(lparam.0 as *mut UpdateInfo);
            let app = app();
            app.update_checking = false;
            let silent = app.update_silent_check;
            app.update_silent_check = false;
            app.update_info = *info;
            if !silent || app.update_info.update_available {
                app.update_status_text = app.update_info.status_message.clone();
            } else {
                app.update_status_text = format!("Up to date (v{}).", APP_VERSION);
            }
            if app.update_info.update_available && silent {
                app.show_main_window();
                app.set_view(View::Settings);
            }
            if let Some(main) = app.main_window {
                if IsWindow(Some(main)).as_bool() {
                    app.layout_controls();
                    App::invalidate_button(app.update_check_button);
                    App::invalidate_button(app.update_install_button);
                    app.invalidate_main();
                }
            }
            LRESULT(0)
        }
        K_APP_UPDATE_INSTALLED_MESSAGE => {
            let result = Box::from_raw(lparam.0 as *mut UpdateInstallResult);
            let app = app();
            app.update_installing = false;
            app.update_status_text = result.message.clone();
            if result.success && result.restart_pending {
                let _ = DestroyWindow(window);
                return LRESULT(0);
            }
            if !result.success {
                dialogs::show_error(&result.message);
            }
            if let Some(main) = app.main_window {
                if IsWindow(Some(main)).as_bool() {
                    app.layout_controls();
                    App::invalidate_button(app.update_install_button);
                    app.invalidate_main();
                }
            }
            LRESULT(0)
        }
        WM_TIMER => {
            if wparam.0 == K_STARTUP_UPDATE_TIMER {
                let _ = KillTimer(Some(window), K_STARTUP_UPDATE_TIMER);
                let app = app();
                if app.auto_update_check && !app.update_checking && !app.update_installing {
                    app.update_checking = true;
                    app.update_silent_check = true;
                    let window_ptr = window.0 as isize;
                    std::thread::spawn(move || {
                        let info = check_for_updates(APP_VERSION);
                        let ptr = Box::into_raw(Box::new(info));
                        let window = HWND(window_ptr as *mut c_void);
                        if PostMessageW(
                            Some(window),
                            K_APP_UPDATE_CHECKED_MESSAGE,
                            WPARAM(0),
                            LPARAM(ptr as isize),
                        )
                        .is_err()
                        {
                            drop(Box::from_raw(ptr));
                        }
                    });
                }
                return LRESULT(0);
            }
            if wparam.0 == K_WATCHDOG_TIMER {
                let app = app();
                if !app.wallpaper.is_attached() {
                    let now = tick_count64();
                    if now.saturating_sub(app.last_attach_attempt) >= 1500 {
                        app.last_attach_attempt = now;
                        if app.try_attach_wallpaper().is_ok() {
                            if app.paused {
                                app.paused = false;
                                app.wallpaper.set_paused(false);
                            }
                            app.invalidate_main();
                        }
                    }
                    if app.paused {
                        app.paused = false;
                        app.invalidate_main();
                    }
                } else {
                    let should_pause = app.wallpaper.is_video() && is_foreground_fullscreen_app();
                    if should_pause != app.paused {
                        app.paused = should_pause;
                        app.wallpaper.set_paused(should_pause);
                        app.invalidate_main();
                    }
                }
                app.tick_rotation();
                return LRESULT(0);
            }
            LRESULT(0)
        }
        WM_DISPLAYCHANGE => {
            app().wallpaper.sync_bounds();
            app().invalidate_main();
            LRESULT(0)
        }
        K_TRAY_MESSAGE => {
            if lparam.0 as u32 == WM_RBUTTONUP || lparam.0 as u32 == WM_CONTEXTMENU {
                show_tray_menu(window);
                return LRESULT(0);
            }
            if lparam.0 as u32 == WM_LBUTTONDBLCLK {
                app().show_main_window();
                return LRESULT(0);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_DESTROY => {
            let _ = KillTimer(Some(window), K_WATCHDOG_TIMER);
            let _ = KillTimer(Some(window), K_STARTUP_UPDATE_TIMER);
            remove_tray_icon();
            let app = app();
            if let Some(main) = app.main_window {
                if IsWindow(Some(main)).as_bool() {
                    let _ = DestroyWindow(main);
                }
            }
            app.wallpaper.destroy();
            app.library.clear();
            PostQuitMessage(0);
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

// ---------------------------------------------------------------- entry point

fn get_command_line_wallpaper() -> String {
    std::env::args_os()
        .nth(1)
        .map(|argument| argument.to_string_lossy().into_owned())
        .unwrap_or_default()
}

unsafe fn load_app_icon(instance: HINSTANCE, small: bool) -> Option<HICON> {
    let cx = GetSystemMetrics(if small { SM_CXSMICON } else { SM_CXICON });
    let cy = GetSystemMetrics(if small { SM_CYSMICON } else { SM_CYICON });
    LoadImageW(
        Some(instance),
        PCWSTR(101 as *const u16),
        IMAGE_ICON,
        cx,
        cy,
        LR_DEFAULTCOLOR | if small { LR_DEFAULTSIZE } else { IMAGE_FLAGS(0) },
    )
    .ok()
    .map(|handle| HICON(handle.0))
}

pub fn run() -> i32 {
    unsafe {
        let _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        let instance = HINSTANCE(GetModuleHandleW(None).unwrap_or_default().0);
        let instance_mutex_name = wide(SINGLE_INSTANCE_MUTEX_NAME);
        let instance_mutex = CreateMutexW(None, false, pcwstr(&instance_mutex_name)).ok();

        let com_result = CoInitializeEx(None, COINIT_APARTMENTTHREADED);
        if com_result.is_err() && com_result != RPC_E_CHANGED_MODE {
            let message_w = wide("Could not initialize COM.");
            MessageBoxW(None, pcwstr(&message_w), w!("LumenWall"), MB_OK | MB_ICONERROR);
            return 1;
        }

        let media_foundation_started =
            windows::Win32::Media::MediaFoundation::MFStartup(
                windows::Win32::Media::MediaFoundation::MF_VERSION,
                windows::Win32::Media::MediaFoundation::MFSTARTUP_FULL,
            )
            .is_ok();
        let high_resolution_timer = timeBeginPeriod(1) == 0;

        let app_box = Box::new(App::base(instance));
        APP_PTR = Box::into_raw(app_box);
        let app = app();
        app.initialize();
        app.taskbar_created_message = RegisterWindowMessageW(w!("TaskbarCreated"));
        app.app_large_icon = load_app_icon(instance, false);
        app.app_small_icon = load_app_icon(instance, true);

        app.control_window = create_control_window(instance);
        if app.control_window.is_none() {
            let message_w = wide("Could not create the LumenWall control window.");
            MessageBoxW(None, pcwstr(&message_w), w!("LumenWall"), MB_OK | MB_ICONERROR);
            destroy_app_icons();
            if high_resolution_timer {
                let _ = timeEndPeriod(1);
            }
            if media_foundation_started {
                let _ = windows::Win32::Media::MediaFoundation::MFShutdown();
            }
            if com_result.is_ok() {
                CoUninitialize();
            }
            return 1;
        }

        app.main_window = create_main_window(instance);
        if app.main_window.is_none() {
            dialogs::show_error("Could not create the LumenWall control panel window.");
            let _ = DestroyWindow(app.control_window.unwrap());
            destroy_app_icons();
            if high_resolution_timer {
                let _ = timeEndPeriod(1);
            }
            if media_foundation_started {
                let _ = windows::Win32::Media::MediaFoundation::MFShutdown();
            }
            if com_result.is_ok() {
                CoUninitialize();
            }
            return 1;
        }

        refresh_library(&mut app.library);

        app.last_attach_attempt = tick_count64();
        if let Err(attach_error) = app.try_attach_wallpaper() {
            if !attach_error.is_empty() && !attach_error.starts_with("Waiting") {
                dialogs::show_error(&attach_error);
            }
        }

        add_tray_icon(app.control_window.unwrap());
        let control = app.control_window.unwrap();
        SetTimer(Some(control), K_WATCHDOG_TIMER, K_WATCHDOG_INTERVAL_MS, None);
        if app.auto_update_check {
            SetTimer(Some(control), K_STARTUP_UPDATE_TIMER, 3500, None);
        }

        let mut requested_path = get_command_line_wallpaper();
        if requested_path.is_empty() {
            requested_path = app.read_setting("Wallpaper", "LastImage");
        }
        if !requested_path.is_empty() && std::path::Path::new(&requested_path).exists() {
            app.apply_media(&requested_path, true);
        }

        app.show_main_window();

        let mut message = MSG::default();
        while GetMessageW(&mut message, None, 0, 0).as_bool() {
            let _ = TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        if let Some(control) = app.control_window {
            if IsWindow(Some(control)).as_bool() {
                let _ = DestroyWindow(control);
            }
        }
        destroy_app_icons();
        if let Some(mutex) = instance_mutex {
            let _ = CloseHandle(mutex);
        }
        if high_resolution_timer {
            let _ = timeEndPeriod(1);
        }
        if media_foundation_started {
            let _ = windows::Win32::Media::MediaFoundation::MFShutdown();
        }
        if com_result.is_ok() {
            CoUninitialize();
        }
        message.wParam.0 as i32
    }
}
