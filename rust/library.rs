use crate::media_file::{is_supported_media_path, is_video_file_path};
use crate::util::{
    directory_from_path, file_name_from_path, from_wide, ieq, pcwstr, trim_whitespace, wide,
};
use windows::Win32::Graphics::Gdi::{DeleteObject, HBITMAP, HGDIOBJ};
use windows::Win32::Storage::FileSystem::{
    GetFileAttributesW, MoveFileExW, FILE_ATTRIBUTE_READONLY, INVALID_FILE_ATTRIBUTES,
};
use windows::Win32::UI::Shell::{
    IShellItemImageFactory, SHCreateItemFromParsingName, SHGetKnownFolderPath, FOLDERID_LocalAppData,
    KF_FLAG_CREATE, SIIGBF_BIGGERSIZEOK, SIIGBF_RESIZETOFIT, SIIGBF_THUMBNAILONLY,
};
use windows::Win32::System::Com::CoTaskMemFree;

pub struct LibraryItem {
    pub path: String,
    pub name: String,
    pub is_video: bool,
    pub thumbnail: Option<HBITMAP>,
}

impl Drop for LibraryItem {
    fn drop(&mut self) {
        if let Some(bitmap) = self.thumbnail.take() {
            unsafe {
                let _ = DeleteObject(HGDIOBJ(bitmap.0));
            }
        }
    }
}

fn normalize_path(path: &str) -> String {
    let path_w = wide(path);
    let mut buffer = vec![0u16; 32768];
    let length = unsafe {
        windows::Win32::Storage::FileSystem::GetFullPathNameW(
            pcwstr(&path_w),
            Some(&mut buffer),
            None,
        )
    };
    if length == 0 || length as usize >= buffer.len() {
        return path.to_string();
    }
    from_wide(&buffer[..length as usize])
}

pub fn get_library_directory() -> String {
    unsafe {
        let Ok(path) = SHGetKnownFolderPath(&FOLDERID_LocalAppData, KF_FLAG_CREATE, None) else {
            return String::new();
        };
        let base_path = from_wide(std::slice::from_raw_parts(path.0, {
            let mut len = 0usize;
            while *path.0.add(len) != 0 {
                len += 1;
            }
            len
        }));
        CoTaskMemFree(Some(path.0 as *const core::ffi::c_void));
        let base = format!("{}\\LumenWall", base_path);
        let base_w = wide(&base);
        let _ = windows::Win32::Storage::FileSystem::CreateDirectoryW(pcwstr(&base_w), None);
        let library = format!("{}\\Library", base);
        let library_w = wide(&library);
        let _ = windows::Win32::Storage::FileSystem::CreateDirectoryW(pcwstr(&library_w), None);
        library
    }
}

pub fn is_path_inside_library(path: &str) -> bool {
    let directory = get_library_directory();
    if directory.is_empty() {
        return false;
    }
    let normalized_directory = format!("{}\\", normalize_path(&directory).to_lowercase());
    let normalized_path = normalize_path(path).to_lowercase();
    normalized_path.starts_with(&normalized_directory)
}

pub fn import_into_library(source_path: &str) -> String {
    if source_path.is_empty() {
        return String::new();
    }
    if is_path_inside_library(source_path) {
        return normalize_path(source_path);
    }

    let directory = get_library_directory();
    if directory.is_empty() {
        return String::new();
    }
    let source_w = wide(source_path);
    if unsafe { GetFileAttributesW(pcwstr(&source_w)) } == INVALID_FILE_ATTRIBUTES {
        return String::new();
    }

    let file_name = file_name_from_path(source_path);
    if file_name.is_empty() {
        return String::new();
    }
    let (stem, extension) = match file_name.rfind('.') {
        Some(dot) => (&file_name[..dot], &file_name[dot..]),
        None => (file_name, ""),
    };

    let mut destination = format!("{}\\{}", directory, file_name);
    let mut suffix = 2;
    loop {
        let destination_w = wide(&destination);
        if unsafe { GetFileAttributesW(pcwstr(&destination_w)) } == INVALID_FILE_ATTRIBUTES {
            break;
        }
        if suffix > 9999 {
            return String::new();
        }
        destination = format!("{}\\{} ({}){}", directory, stem, suffix, extension);
        suffix += 1;
    }

    match std::fs::copy(source_path, &destination) {
        Ok(_) => destination,
        Err(_) => String::new(),
    }
}

pub fn is_valid_library_name_input(input: &str) -> Result<(), String> {
    let name = trim_whitespace(input);
    if name.is_empty() {
        return Err("Enter a name for the wallpaper.".into());
    }
    if name == "." || name == ".." {
        return Err("That name is not valid for a wallpaper.".into());
    }
    for ch in name.chars() {
        if (ch as u32) < 32 || "<>:\"/\\|?*".contains(ch) {
            return Err("A name cannot contain any of these characters: < > : \" / \\ | ? *".into());
        }
    }
    if name.ends_with('.') || name.ends_with(' ') {
        return Err("A name cannot end with a dot or a space.".into());
    }
    Ok(())
}

fn clear_readonly(path: &str) {
    let path_w = wide(path);
    unsafe {
        let attributes = GetFileAttributesW(pcwstr(&path_w));
        if attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY.0) != 0 {
            let _ = windows::Win32::Storage::FileSystem::SetFileAttributesW(
                pcwstr(&path_w),
                windows::Win32::Storage::FileSystem::FILE_FLAGS_AND_ATTRIBUTES(
                    attributes & !FILE_ATTRIBUTE_READONLY.0,
                ),
            );
        }
    }
}

pub fn delete_library_item(path: &str) -> Result<(), String> {
    if !is_path_inside_library(path) {
        return Err("That file is not inside the LumenWall library.".into());
    }
    let delete = || -> std::io::Result<()> { std::fs::remove_file(path) };
    if let Err(error) = delete() {
        if error.kind() == std::io::ErrorKind::PermissionDenied {
            clear_readonly(path);
            if delete().is_ok() {
                return Ok(());
            }
        }
        let final_error = delete().err().unwrap_or(error);
        return Err(format!(
            "Windows could not delete this wallpaper.\n\n{}",
            final_error
        ));
    }
    Ok(())
}

pub fn rename_library_item(path: &str, new_name: &str) -> Result<String, String> {
    if !is_path_inside_library(path) {
        return Err("That file is not inside the LumenWall library.".into());
    }
    let directory = directory_from_path(path);
    let file_name = file_name_from_path(path);
    let (_, extension) = crate::util::split_file_name(file_name);

    let mut input = trim_whitespace(new_name).to_string();
    if !extension.is_empty() && input.len() > extension.len() {
        let tail = &input[input.len() - extension.len()..];
        if ieq(tail, extension) {
            input = trim_whitespace(&input[..input.len() - extension.len()]).to_string();
        }
    }
    is_valid_library_name_input(&input)?;

    let destination = format!("{}\\{}{}", directory, input, extension);
    if destination == path {
        return Ok(path.to_string());
    }
    let destination_w = wide(&destination);
    if !ieq(&destination, path)
        && unsafe { GetFileAttributesW(pcwstr(&destination_w)) } != INVALID_FILE_ATTRIBUTES
    {
        return Err(format!(
            "A wallpaper named \"{}{}\" already exists in the library.",
            input, extension
        ));
    }

    let path_w = wide(path);
    let move_file = || -> bool {
        unsafe { MoveFileExW(pcwstr(&path_w), pcwstr(&destination_w), Default::default()).is_ok() }
    };
    if !move_file() {
        clear_readonly(path);
        if !move_file() {
            return Err(format!(
                "Windows could not rename this wallpaper.\n\n{}",
                std::io::Error::last_os_error()
            ));
        }
    }
    Ok(destination)
}

pub fn create_shell_thumbnail(path: &str, width: i32, height: i32) -> Option<HBITMAP> {
    use windows::Win32::Foundation::SIZE;
    if path.is_empty() || width <= 0 || height <= 0 {
        return None;
    }
    let path_w = wide(path);
    unsafe {
        let factory: IShellItemImageFactory =
            SHCreateItemFromParsingName(pcwstr(&path_w), None).ok()?;
        let size = SIZE { cx: width, cy: height };
        factory
            .GetImage(size, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT)
            .or_else(|_| factory.GetImage(size, SIIGBF_RESIZETOFIT | SIIGBF_BIGGERSIZEOK))
            .ok()
    }
}

pub fn refresh_library(items: &mut Vec<LibraryItem>) {
    let directory = get_library_directory();
    if directory.is_empty() {
        return;
    }
    let mut previous = std::mem::take(items);
    let Ok(entries) = std::fs::read_dir(&directory) else {
        return;
    };
    let mut names: Vec<String> = Vec::new();
    for entry in entries.flatten() {
        let name = entry.file_name().to_string_lossy().into_owned();
        let path = format!("{}\\{}", directory, name);
        if !is_supported_media_path(&path) {
            continue;
        }
        names.push(name);
    }

    let mut result: Vec<LibraryItem> = Vec::new();
    for name in names {
        let path = format!("{}\\{}", directory, name);
        let mut item = LibraryItem {
            path: path.clone(),
            name,
            is_video: is_video_file_path(&path),
            thumbnail: None,
        };
        if let Some(old) = previous.iter_mut().find(|old| ieq(&old.path, &path)) {
            item.thumbnail = old.thumbnail.take();
        }
        if item.thumbnail.is_none() {
            item.thumbnail = create_shell_thumbnail(&path, 360, 220);
        }
        result.push(item);
    }
    // Old items still holding thumbnails are dropped here (freeing them).
    drop(previous);
    result.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    *items = result;
}

#[allow(dead_code)]
pub fn clear_library_thumbnails(items: &mut Vec<LibraryItem>) {
    items.clear();
}
