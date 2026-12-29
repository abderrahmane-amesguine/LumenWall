use crate::util::{pcwstr, trim_whitespace, wide};

#[derive(Clone, Default, Debug)]
pub struct Playlist {
    pub id: String,
    pub name: String,
    pub items: Vec<String>,
}

#[derive(Clone, Debug)]
pub struct RotationSettings {
    pub enabled: bool,
    pub interval_minutes: i32,
    pub shuffle: bool,
    pub schedule_enabled: bool,
    pub schedule_start_minutes: i32,
    pub schedule_end_minutes: i32,
    pub schedule_days_mask: u32,
    pub active_playlist_id: String,
}

impl Default for RotationSettings {
    fn default() -> Self {
        Self {
            enabled: false,
            interval_minutes: 30,
            shuffle: false,
            schedule_enabled: false,
            schedule_start_minutes: 8 * 60,
            schedule_end_minutes: 22 * 60,
            schedule_days_mask: 0x7F,
            active_playlist_id: String::new(),
        }
    }
}

pub fn is_valid_playlist_name_input(input: &str) -> Result<(), String> {
    let name = trim_whitespace(input);
    if name.is_empty() {
        return Err("Enter a name for the playlist.".into());
    }
    if name.chars().count() > 80 {
        return Err("Keep the playlist name under 80 characters.".into());
    }
    if name.chars().any(|ch| (ch as u32) < 32) {
        return Err("A playlist name cannot contain control characters.".into());
    }
    Ok(())
}

fn read_profile_string(section: &str, key: &str, file_path: &str) -> String {
    let section_w = wide(section);
    let key_w = wide(key);
    let file_w = wide(file_path);
    let mut buffer = vec![0u16; 32768];
    unsafe {
        windows::Win32::System::WindowsProgramming::GetPrivateProfileStringW(
            pcwstr(&section_w),
            pcwstr(&key_w),
            windows::core::w!(""),
            Some(&mut buffer),
            pcwstr(&file_w),
        );
    }
    crate::util::from_wide(&buffer)
}

fn read_profile_int(section: &str, key: &str, default: i32, file_path: &str) -> i32 {
    let section_w = wide(section);
    let key_w = wide(key);
    let file_w = wide(file_path);
    unsafe {
        windows::Win32::System::WindowsProgramming::GetPrivateProfileIntW(
            pcwstr(&section_w),
            pcwstr(&key_w),
            default,
            pcwstr(&file_w),
        )
    }
}

pub fn load_playlists(file_path: &str) -> (Vec<Playlist>, bool) {
    let mut playlists = Vec::new();
    if file_path.is_empty() {
        return (playlists, false);
    }
    let file_w = wide(file_path);
    let attributes = unsafe { windows::Win32::Storage::FileSystem::GetFileAttributesW(pcwstr(&file_w)) };
    if attributes == windows::Win32::Storage::FileSystem::INVALID_FILE_ATTRIBUTES {
        return (playlists, true);
    }

    let count = read_profile_int("Meta", "Count", 0, file_path).clamp(0, 512);
    for index in 0..count {
        let section = format!("Playlist{}", index);
        let id = trim_whitespace(&read_profile_string(&section, "Id", file_path)).to_string();
        let name = trim_whitespace(&read_profile_string(&section, "Name", file_path)).to_string();
        if id.is_empty() || name.is_empty() {
            continue;
        }
        let item_count = read_profile_int(&section, "Items", 0, file_path).clamp(0, 10000);
        let mut items = Vec::with_capacity(item_count as usize);
        for item_index in 0..item_count {
            let key = format!("Item{}", item_index);
            let path = trim_whitespace(&read_profile_string(&section, &key, file_path)).to_string();
            if !path.is_empty() {
                items.push(path);
            }
        }
        playlists.push(Playlist { id, name, items });
    }
    (playlists, true)
}

pub fn save_playlists(file_path: &str, playlists: &[Playlist]) -> bool {
    if file_path.is_empty() {
        return false;
    }
    if let Some(separator) = file_path.rfind(['\\', '/']) {
        let directory = wide(&file_path[..separator]);
        unsafe {
            let _ = windows::Win32::Storage::FileSystem::CreateDirectoryW(pcwstr(&directory), None);
        }
    }

    let mut content = String::new();
    content.push_str("[Meta]\r\n");
    content.push_str(&format!("Count={}\r\n", playlists.len()));
    for (index, playlist) in playlists.iter().enumerate() {
        content.push_str(&format!("\r\n[Playlist{}]\r\n", index));
        content.push_str(&format!("Id={}\r\n", playlist.id));
        content.push_str(&format!("Name={}\r\n", playlist.name));
        content.push_str(&format!("Items={}\r\n", playlist.items.len()));
        for (item_index, item) in playlist.items.iter().enumerate() {
            content.push_str(&format!("Item{}={}\r\n", item_index, item));
        }
    }

    let mut bytes: Vec<u8> = vec![0xFF, 0xFE];
    for unit in content.encode_utf16() {
        bytes.extend_from_slice(&unit.to_le_bytes());
    }
    std::fs::write(file_path, bytes).is_ok()
}

pub fn generate_playlist_id() -> String {
    use std::sync::atomic::{AtomicU64, Ordering};
    static COUNTER: AtomicU64 = AtomicU64::new(0);
    let counter = COUNTER.fetch_add(1, Ordering::Relaxed) + 1;
    format!("pl_{}_{}", crate::util::tick_count64(), counter)
}

pub fn rotation_interval_presets() -> [i32; 11] {
    [1, 5, 10, 15, 30, 60, 120, 240, 360, 720, 1440]
}

pub fn clamp_rotation_interval(minutes: i32) -> i32 {
    minutes.clamp(1, 1440)
}

pub fn step_rotation_interval(current_minutes: i32, direction: i32) -> i32 {
    let presets = rotation_interval_presets();
    let current = clamp_rotation_interval(current_minutes);
    if direction < 0 {
        let mut result = presets[0];
        for &preset in &presets {
            if preset < current {
                result = preset;
            }
        }
        return result;
    }
    for &preset in &presets {
        if preset > current {
            return preset;
        }
    }
    *presets.last().unwrap()
}

pub fn adjust_minutes_of_day(minutes: i32, delta: i32) -> i32 {
    const DAY: i32 = 24 * 60;
    let mut value = (minutes + delta) % DAY;
    if value < 0 {
        value += DAY;
    }
    value
}

pub fn day_bit_index_from_day_of_week(day_of_week: i32) -> i32 {
    (day_of_week + 6) % 7
}

pub fn is_within_schedule(settings: &RotationSettings, minute_of_day: i32, day_of_week: i32) -> bool {
    if !settings.schedule_enabled {
        return true;
    }
    if settings.schedule_days_mask == 0 {
        return false;
    }

    let minute_of_day = minute_of_day.clamp(0, 24 * 60 - 1);
    let current_bit = day_bit_index_from_day_of_week(day_of_week);
    let previous_bit = (current_bit + 6) % 7;
    let current_day_enabled = (settings.schedule_days_mask & (1u32 << current_bit)) != 0;
    let previous_day_enabled = (settings.schedule_days_mask & (1u32 << previous_bit)) != 0;

    let start = settings.schedule_start_minutes.clamp(0, 24 * 60 - 1);
    let end = settings.schedule_end_minutes.clamp(0, 24 * 60 - 1);
    if start == end {
        return current_day_enabled;
    }
    if start < end {
        return current_day_enabled && minute_of_day >= start && minute_of_day < end;
    }
    if minute_of_day >= start {
        return current_day_enabled;
    }
    if minute_of_day < end {
        return previous_day_enabled;
    }
    false
}

pub fn minute_of_day_from_system_time(hour: u16, minute: u16) -> i32 {
    hour as i32 * 60 + minute as i32
}

pub fn format_time_of_day(minutes: i32) -> String {
    let minutes = minutes.clamp(0, 24 * 60 - 1);
    format!("{:02}:{:02}", minutes / 60, minutes % 60)
}

pub fn parse_time_of_day(text: &str, fallback_minutes: i32) -> i32 {
    let mut parts = text.trim().split(':');
    let hours = match parts.next().and_then(|part| part.trim().parse::<i32>().ok()) {
        Some(value) => value,
        None => return fallback_minutes,
    };
    let minutes = match parts.next().and_then(|part| part.trim().parse::<i32>().ok()) {
        Some(value) => value,
        None => return fallback_minutes,
    };
    if !(0..=23).contains(&hours) || !(0..=59).contains(&minutes) {
        return fallback_minutes;
    }
    hours * 60 + minutes
}

pub fn format_interval_label(minutes: i32) -> String {
    let minutes = clamp_rotation_interval(minutes);
    if minutes < 60 {
        return if minutes == 1 {
            "1 minute".into()
        } else {
            format!("{} minutes", minutes)
        };
    }
    if minutes == 60 {
        return "1 hour".into();
    }
    if minutes % 60 == 0 {
        return format!("{} hours", minutes / 60);
    }
    format!("{} h {} min", minutes / 60, minutes % 60)
}

pub fn format_days_label(mask: u32) -> String {
    let mask = mask & 0x7F;
    if mask == 0 {
        return "No days".into();
    }
    if mask == 0x7F {
        return "Every day".into();
    }
    if mask == 0x1F {
        return "Weekdays".into();
    }
    if mask == 0x60 {
        return "Weekends".into();
    }
    const NAMES: [&str; 7] = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"];
    let mut label = String::new();
    for bit in 0..7 {
        if mask & (1u32 << bit) == 0 {
            continue;
        }
        if !label.is_empty() {
            label.push_str(", ");
        }
        label.push_str(NAMES[bit]);
    }
    label
}
