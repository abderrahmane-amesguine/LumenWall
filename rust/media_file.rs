pub fn lower_file_extension(path: &str) -> String {
    let dot = path.rfind('.');
    let slash = path.rfind(['\\', '/']);
    match dot {
        Some(dot) if slash.map_or(true, |slash| dot > slash) => path[dot..].to_lowercase(),
        _ => String::new(),
    }
}

pub fn is_video_file_path(path: &str) -> bool {
    matches!(
        lower_file_extension(path).as_str(),
        ".mp4" | ".m4v" | ".mov" | ".wmv" | ".avi" | ".mkv" | ".webm" | ".mpg" | ".mpeg"
    )
}

pub fn is_image_file_path(path: &str) -> bool {
    matches!(
        lower_file_extension(path).as_str(),
        ".png" | ".jpg" | ".jpeg" | ".bmp" | ".gif" | ".tif" | ".tiff" | ".webp"
    )
}

pub fn is_supported_media_path(path: &str) -> bool {
    is_image_file_path(path) || is_video_file_path(path)
}
