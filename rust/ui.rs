use crate::app::{app, App};
use crate::media_file::is_video_file_path;
use crate::playlist::{
    adjust_minutes_of_day, format_days_label, format_interval_label, format_time_of_day,
    is_within_schedule, minute_of_day_from_system_time, RotationSettings,
};
use crate::util::{file_name_from_path, ieq, tick_count64, wide};
use windows::core::{BOOL, PCWSTR};
use windows::Win32::Foundation::{COLORREF, HWND, POINT, RECT};
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::UI::Controls::{DRAWITEMSTRUCT, ODS_FOCUS, ODS_SELECTED};
use windows::Win32::UI::WindowsAndMessaging::*;

pub const K_SIDEBAR_WIDTH: i32 = 230;
pub const K_CONTENT_LEFT: i32 = 252;
pub const K_CONTENT_RIGHT_PADDING: i32 = 28;
pub const K_PLAYLIST_ROW_HEIGHT: i32 = 38;
pub const K_PLAYLIST_ROW_GAP: i32 = 4;
pub const K_PLAYLIST_ITEM_ROW_HEIGHT: i32 = 40;
pub const K_PLAYLIST_ITEM_ROW_GAP: i32 = 4;

pub const fn rgb(r: u8, g: u8, b: u8) -> COLORREF {
    COLORREF((r as u32) | ((g as u32) << 8) | ((b as u32) << 16))
}

pub const K_WINDOW_BACKGROUND: COLORREF = rgb(18, 20, 25);
pub const K_SIDEBAR_BACKGROUND: COLORREF = rgb(22, 25, 31);
pub const K_CARD_BACKGROUND: COLORREF = rgb(29, 33, 41);
pub const K_CARD_BORDER: COLORREF = rgb(48, 54, 65);
pub const K_INPUT_BACKGROUND: COLORREF = rgb(15, 17, 22);
pub const K_TEXT_PRIMARY: COLORREF = rgb(238, 241, 247);
pub const K_TEXT_SECONDARY: COLORREF = rgb(151, 160, 175);
pub const K_ACCENT: COLORREF = rgb(91, 151, 255);
pub const K_ACCENT_PRESSED: COLORREF = rgb(64, 119, 213);
pub const K_BUTTON_SECONDARY: COLORREF = rgb(48, 55, 67);
pub const K_DANGER: COLORREF = rgb(196, 67, 78);
pub const K_DANGER_PRESSED: COLORREF = rgb(166, 52, 62);
pub const K_DANGER_TEXT: COLORREF = rgb(255, 140, 140);
pub const K_WARNING_TEXT: COLORREF = rgb(238, 198, 122);
pub const K_SUCCESS_TEXT: COLORREF = rgb(145, 230, 177);
pub const K_MUTED_TEXT: COLORREF = rgb(111, 120, 135);

pub const DT_DEFAULT: DRAW_TEXT_FORMAT =
    DRAW_TEXT_FORMAT(DT_LEFT.0 | DT_VCENTER.0 | DT_SINGLELINE.0 | DT_END_ELLIPSIS.0);
pub const DT_CENTER_ONLY: DRAW_TEXT_FORMAT = DRAW_TEXT_FORMAT(DT_CENTER.0 | DT_VCENTER.0 | DT_SINGLELINE.0);
pub const DT_RIGHT_ONLY: DRAW_TEXT_FORMAT =
    DRAW_TEXT_FORMAT(DT_RIGHT.0 | DT_VCENTER.0 | DT_SINGLELINE.0 | DT_END_ELLIPSIS.0);
pub const DT_WRAP_TOP: DRAW_TEXT_FORMAT =
    DRAW_TEXT_FORMAT(DT_LEFT.0 | DT_TOP.0 | DT_WORDBREAK.0 | DT_END_ELLIPSIS.0);

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum View {
    Overview,
    Library,
    Playlist,
    Settings,
}

impl View {
    pub fn from_index(index: i32) -> View {
        match index {
            1 => View::Library,
            2 => View::Playlist,
            3 => View::Settings,
            _ => View::Overview,
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum ButtonTone {
    Primary,
    Secondary,
    Danger,
}

#[derive(Clone, Copy, PartialEq, Eq, Default)]
pub enum PlaylistHitKind {
    #[default]
    None,
    PlaylistRow,
    ItemRow,
    ItemUp,
    ItemDown,
    ItemRemove,
}

#[derive(Clone, Copy, PartialEq, Eq, Default)]
pub struct PlaylistHit {
    pub playlist_index: i32,
    pub item_index: i32,
    pub kind: PlaylistHitKind,
}

#[derive(Clone, Copy, PartialEq, Eq, Default)]
pub enum LibraryHitKind {
    #[default]
    None,
    Tile,
    Delete,
    Rename,
}

#[derive(Clone, Copy, PartialEq, Eq, Default)]
pub struct LibraryHit {
    pub index: i32,
    pub kind: LibraryHitKind,
}

pub fn rect(left: i32, top: i32, right: i32, bottom: i32) -> RECT {
    RECT {
        left,
        top,
        right,
        bottom,
    }
}

pub fn contains(rect: &RECT, point: POINT) -> bool {
    point.x >= rect.left && point.x < rect.right && point.y >= rect.top && point.y < rect.bottom
}

pub fn intersect(a: &RECT, b: &RECT) -> Option<RECT> {
    let left = a.left.max(b.left);
    let top = a.top.max(b.top);
    let right = a.right.min(b.right);
    let bottom = a.bottom.min(b.bottom);
    if left < right && top < bottom {
        Some(rect(left, top, right, bottom))
    } else {
        None
    }
}

pub fn content_right(client: &RECT) -> i32 {
    client.right - K_CONTENT_RIGHT_PADDING
}

pub fn get_sidebar_nav_rect(index: i32) -> RECT {
    let top = 122 + index * 52;
    rect(14, top, K_SIDEBAR_WIDTH - 16, top + 44)
}

pub fn hit_sidebar_nav(point: POINT) -> i32 {
    for index in 0..4 {
        if contains(&get_sidebar_nav_rect(index), point) {
            return index;
        }
    }
    -1
}

// ---------------------------------------------------------------- drawing helpers

pub unsafe fn draw_rounded_panel(dc: HDC, r: &RECT, fill: COLORREF, border: COLORREF, radius: i32) {
    let brush = CreateSolidBrush(fill);
    let pen = CreatePen(PS_SOLID, 1, border);
    let old_brush = SelectObject(dc, brush.into());
    let old_pen = SelectObject(dc, pen.into());
    let _ = RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    let _ = DeleteObject(brush.into());
    let _ = DeleteObject(pen.into());
}

pub unsafe fn fill_solid_rect(dc: HDC, r: &RECT, color: COLORREF) {
    let brush = CreateSolidBrush(color);
    let _ = FillRect(dc, r, brush);
    let _ = DeleteObject(brush.into());
}

pub unsafe fn draw_text_line(
    dc: HDC,
    text: &str,
    mut r: RECT,
    font: Option<HFONT>,
    color: COLORREF,
    format: DRAW_TEXT_FORMAT,
) {
    let old_font = font.map(|font| SelectObject(dc, font.into()));
    let _ = SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    let mut units: Vec<u16> = text.encode_utf16().collect();
    if units.is_empty() {
        units.push(0);
    }
    let _ = DrawTextW(dc, &mut units, &mut r, format | DT_NOPREFIX);
    if let Some(old_font) = old_font {
        SelectObject(dc, old_font);
    }
}

pub unsafe fn draw_bitmap_cover(dc: HDC, bitmap: Option<HBITMAP>, destination: &RECT) {
    let Some(bitmap) = bitmap else {
        return;
    };
    let mut info = BITMAP::default();
    if GetObjectW(
        bitmap.into(),
        std::mem::size_of::<BITMAP>() as i32,
        Some(&mut info as *mut _ as *mut core::ffi::c_void),
    ) != std::mem::size_of::<BITMAP>() as i32
        || info.bmWidth <= 0
        || info.bmHeight <= 0
    {
        return;
    }
    let dst_width = destination.right - destination.left;
    let dst_height = destination.bottom - destination.top;
    if dst_width <= 0 || dst_height <= 0 {
        return;
    }
    let src_aspect = info.bmWidth as f64 / info.bmHeight as f64;
    let dst_aspect = dst_width as f64 / dst_height as f64;
    let mut src_width = info.bmWidth;
    let mut src_height = info.bmHeight;
    let mut src_x = 0;
    let mut src_y = 0;
    if src_aspect > dst_aspect {
        src_width = (info.bmHeight as f64 * dst_aspect + 0.5) as i32;
        src_x = (info.bmWidth - src_width) / 2;
    } else {
        src_height = (info.bmWidth as f64 / dst_aspect + 0.5) as i32;
        src_y = (info.bmHeight - src_height) / 2;
    }
    let memory_dc = CreateCompatibleDC(Some(dc));
    if memory_dc.0.is_null() {
        return;
    }
    let old_bitmap = SelectObject(memory_dc, bitmap.into());
    let _ = SetStretchBltMode(dc, HALFTONE);
    let _ = SetBrushOrgEx(dc, destination.left, destination.top, None);
    let _ = StretchBlt(
        dc,
        destination.left,
        destination.top,
        dst_width,
        dst_height,
        Some(memory_dc),
        src_x,
        src_y,
        src_width,
        src_height,
        SRCCOPY,
    );
    SelectObject(memory_dc, old_bitmap);
    let _ = DeleteDC(memory_dc);
}

pub unsafe fn draw_alpha_bitmap(
    dc: HDC,
    bitmap: Option<HBITMAP>,
    source_width: i32,
    source_height: i32,
    destination: &RECT,
) {
    let Some(bitmap) = bitmap else {
        return;
    };
    if source_width <= 0 || source_height <= 0 {
        return;
    }
    let dest_width = destination.right - destination.left;
    let dest_height = destination.bottom - destination.top;
    if dest_width <= 0 || dest_height <= 0 {
        return;
    }
    let scale = (dest_width as f64 / source_width as f64)
        .min(dest_height as f64 / source_height as f64);
    let draw_width = ((source_width as f64 * scale + 0.5) as i32).max(1);
    let draw_height = ((source_height as f64 * scale + 0.5) as i32).max(1);
    let draw_x = destination.left + (dest_width - draw_width) / 2;
    let draw_y = destination.top + (dest_height - draw_height) / 2;
    let memory_dc = CreateCompatibleDC(Some(dc));
    if memory_dc.0.is_null() {
        return;
    }
    let old_bitmap = SelectObject(memory_dc, bitmap.into());
    let _ = SetStretchBltMode(dc, HALFTONE);
    let _ = SetBrushOrgEx(dc, draw_x, draw_y, None);
    let blend = BLENDFUNCTION {
        BlendOp: 0, // AC_SRC_OVER
        BlendFlags: 0,
        SourceConstantAlpha: 255,
        AlphaFormat: 1, // AC_SRC_ALPHA
    };
    let _ = AlphaBlend(
        dc,
        draw_x,
        draw_y,
        draw_width,
        draw_height,
        memory_dc,
        0,
        0,
        source_width,
        source_height,
        blend,
    );
    SelectObject(memory_dc, old_bitmap);
    let _ = DeleteDC(memory_dc);
}

pub unsafe fn draw_styled_button(
    item: &DRAWITEMSTRUCT,
    label: &str,
    backdrop_color: COLORREF,
    tone: ButtonTone,
) {
    let pressed = (item.itemState.0 & ODS_SELECTED.0) != 0;
    let focused = (item.itemState.0 & ODS_FOCUS.0) != 0;

    let mut fill = if pressed { rgb(39, 46, 57) } else { K_BUTTON_SECONDARY };
    match tone {
        ButtonTone::Primary => fill = if pressed { K_ACCENT_PRESSED } else { K_ACCENT },
        ButtonTone::Danger => fill = if pressed { K_DANGER_PRESSED } else { K_DANGER },
        ButtonTone::Secondary => {}
    }

    fill_solid_rect(item.hDC, &item.rcItem, backdrop_color);

    let brush = CreateSolidBrush(fill);
    let pen = CreatePen(PS_SOLID, 1, fill);
    let old_brush = SelectObject(item.hDC, brush.into());
    let old_pen = SelectObject(item.hDC, pen.into());
    let _ = RoundRect(
        item.hDC,
        item.rcItem.left,
        item.rcItem.top,
        item.rcItem.right,
        item.rcItem.bottom,
        9,
        9,
    );
    SelectObject(item.hDC, old_brush);
    SelectObject(item.hDC, old_pen);
    let _ = DeleteObject(brush.into());
    let _ = DeleteObject(pen.into());

    let _ = SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, rgb(255, 255, 255));
    let old_font = app().button_font.map(|font| SelectObject(item.hDC, font.into()));
    let mut text_rect = item.rcItem;
    let mut units: Vec<u16> = label.encode_utf16().collect();
    if units.is_empty() {
        units.push(0);
    }
    let _ = DrawTextW(
        item.hDC,
        &mut units,
        &mut text_rect,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX,
    );
    if let Some(old_font) = old_font {
        SelectObject(item.hDC, old_font);
    }

    if focused {
        let mut focus_rect = item.rcItem;
        let _ = InflateRect(&mut focus_rect, -5, -5);
        let _ = DrawFocusRect(item.hDC, &focus_rect);
    }
}

// ---------------------------------------------------------------- layout pieces

pub struct OverviewMetrics {
    pub hero: RECT,
    pub render_card: RECT,
    pub playback_card: RECT,
}

pub fn get_overview_metrics(client: &RECT) -> OverviewMetrics {
    let width = client.right - client.left;
    let height = client.bottom - client.top;
    let right = width - K_CONTENT_RIGHT_PADDING;
    let content_bottom = height - 46;
    let bottom_card_height = 140;
    let bottom_top = content_bottom - bottom_card_height;
    let hero_top = 108;
    let hero_bottom = bottom_top - 16;
    let hero = rect(K_CONTENT_LEFT, hero_top, right, hero_bottom);
    let gap = 16;
    let card_width = (right - K_CONTENT_LEFT - gap) / 2;
    OverviewMetrics {
        hero,
        render_card: rect(K_CONTENT_LEFT, bottom_top, K_CONTENT_LEFT + card_width, bottom_top + bottom_card_height),
        playback_card: rect(K_CONTENT_LEFT + card_width + gap, bottom_top, right, bottom_top + bottom_card_height),
    }
}

#[derive(Clone, Copy, Default)]
pub struct LibraryLayout {
    pub left: i32,
    pub right: i32,
    pub top: i32,
    pub bottom: i32,
    pub gap: i32,
    pub columns: i32,
    pub tile_width: i32,
    pub thumb_height: i32,
    pub tile_height: i32,
}

pub fn get_library_layout(client: &RECT) -> LibraryLayout {
    let mut layout = LibraryLayout {
        left: K_CONTENT_LEFT,
        right: client.right - K_CONTENT_RIGHT_PADDING,
        top: 104,
        bottom: client.bottom - 48,
        gap: 16,
        columns: 3,
        ..Default::default()
    };
    let available_width = layout.right - layout.left - layout.gap * (layout.columns - 1);
    layout.tile_width = available_width / layout.columns;
    layout.thumb_height = (layout.tile_width * 9) / 16;
    layout.tile_height = layout.thumb_height + 44;
    layout
}

pub fn get_library_tile_rect(layout: &LibraryLayout, scroll: i32, index: usize) -> RECT {
    let row = index as i32 / layout.columns;
    let column = index as i32 % layout.columns;
    let x = layout.left + column * (layout.tile_width + layout.gap);
    let y = layout.top + row * (layout.tile_height + layout.gap) - scroll;
    rect(x, y, x + layout.tile_width, y + layout.tile_height)
}

pub fn get_library_thumb_rect(layout: &LibraryLayout, tile: &RECT) -> RECT {
    rect(tile.left + 8, tile.top + 8, tile.right - 8, tile.top + 8 + layout.thumb_height)
}

pub fn get_library_delete_rect(layout: &LibraryLayout, tile: &RECT) -> RECT {
    let thumb = get_library_thumb_rect(layout, tile);
    rect(thumb.right - 32, thumb.top + 8, thumb.right - 8, thumb.top + 32)
}

pub fn get_library_rename_rect(layout: &LibraryLayout, tile: &RECT) -> RECT {
    let thumb = get_library_thumb_rect(layout, tile);
    rect(tile.right - 70, thumb.bottom + 8, tile.right - 12, thumb.bottom + 30)
}

pub fn hit_library_item(client: &RECT, point: POINT, library_len: usize, scroll: i32) -> LibraryHit {
    let layout = get_library_layout(client);
    if point.x < layout.left || point.x >= layout.right || point.y < layout.top || point.y >= layout.bottom {
        return LibraryHit::default();
    }
    for index in 0..library_len {
        let tile = get_library_tile_rect(&layout, scroll, index);
        if !contains(&tile, point) {
            continue;
        }
        if contains(&get_library_delete_rect(&layout, &tile), point) {
            return LibraryHit {
                index: index as i32,
                kind: LibraryHitKind::Delete,
            };
        }
        if contains(&get_library_rename_rect(&layout, &tile), point) {
            return LibraryHit {
                index: index as i32,
                kind: LibraryHitKind::Rename,
            };
        }
        return LibraryHit {
            index: index as i32,
            kind: LibraryHitKind::Tile,
        };
    }
    LibraryHit::default()
}

#[derive(Clone, Copy, Default)]
pub struct SettingsLayout {
    pub fit_card: RECT,
    pub startup_card: RECT,
    pub playback_card: RECT,
    pub update_card: RECT,
    pub fill_button: RECT,
    pub fit_button: RECT,
    pub startup_button: RECT,
    pub update_check_button: RECT,
    pub update_install_button: RECT,
    pub update_auto_button: RECT,
    pub mute_button: RECT,
    pub settings_folder_button: RECT,
    pub library_folder_button: RECT,
}

pub fn get_settings_layout(client: &RECT) -> SettingsLayout {
    let mut layout = SettingsLayout::default();
    let left = K_CONTENT_LEFT;
    let right = content_right(client);
    let gap = 14;
    let total_width = (right - left).max(400);
    let col_width = (total_width - gap) / 2;
    let right_col_left = left + col_width + gap;

    layout.fit_card = rect(left, 104, left + col_width, 284);
    layout.startup_card = rect(right_col_left, 104, right, 284);
    layout.playback_card = rect(left, 300, left + col_width, 518);
    layout.update_card = rect(right_col_left, 300, right, 518);

    let fit_btn_width = ((col_width - 48 - 10) / 2).max(115);
    layout.fill_button = rect(layout.fit_card.left + 24, 214, layout.fit_card.left + 24 + fit_btn_width, 252);
    layout.fit_button = rect(
        layout.fill_button.right + 10,
        214,
        layout.fill_button.right + 10 + fit_btn_width,
        252,
    );

    let startup_width = 270.min(col_width - 48);
    layout.startup_button = rect(
        layout.startup_card.left + 24,
        214,
        layout.startup_card.left + 24 + startup_width,
        252,
    );

    let update_action_width = ((col_width - 48 - 10) / 2).max(120);
    layout.update_check_button = rect(
        layout.update_card.left + 24,
        418,
        layout.update_card.left + 24 + update_action_width,
        454,
    );
    layout.update_install_button = rect(
        layout.update_check_button.right + 10,
        418,
        layout.update_check_button.right + 10 + update_action_width,
        454,
    );
    layout.update_auto_button = rect(
        layout.update_card.left + 24,
        464,
        layout.update_card.left + 24 + 260.min(col_width - 48),
        498,
    );
    layout.mute_button = rect(
        layout.playback_card.left + 24,
        layout.playback_card.top + 180,
        layout.playback_card.left + 24 + 220.min(col_width - 48),
        layout.playback_card.top + 212,
    );
    layout.settings_folder_button = rect(left, 536, left + 190, 576);
    layout.library_folder_button = rect(left + 202, 536, left + 392, 576);
    layout
}

#[derive(Clone, Copy, Default)]
pub struct PlaylistLayout {
    pub playlists_card: RECT,
    pub items_card: RECT,
    pub rotation_card: RECT,
    pub schedule_card: RECT,
}

pub fn get_playlist_layout(client: &RECT) -> PlaylistLayout {
    let left = K_CONTENT_LEFT;
    let right = client.right - K_CONTENT_RIGHT_PADDING;
    let top = 104;
    let content_bottom = client.bottom - 46;
    let column_gap = 14;
    let vertical_gap = 16;
    let available_height = (content_bottom - top).max(0);
    let top_height = (((available_height - vertical_gap) * 47) / 100).clamp(224, 306);
    let bottom_top = top + top_height + vertical_gap;
    let bottom_height = (content_bottom - bottom_top).max(210);
    let playlists_width = (((right - left) * 36) / 100).clamp(286, 320);

    let playlists_card = rect(left, top, left + playlists_width, top + top_height);
    let items_card = rect(playlists_card.right + column_gap, top, right, top + top_height);
    let bottom_width = right - left;
    let rotation_width = ((bottom_width - column_gap) * 56) / 100;
    let rotation_card = rect(left, bottom_top, left + rotation_width, bottom_top + bottom_height);
    let schedule_card = rect(rotation_card.right + column_gap, bottom_top, right, bottom_top + bottom_height);
    PlaylistLayout {
        playlists_card,
        items_card,
        rotation_card,
        schedule_card,
    }
}

pub fn get_playlist_list_rect(layout: &PlaylistLayout) -> RECT {
    let card = layout.playlists_card;
    rect(card.left + 10, card.top + 40, card.right - 10, card.bottom - 46)
}

pub fn get_playlist_row_rect(layout: &PlaylistLayout, scroll: i32, index: usize) -> RECT {
    let list = get_playlist_list_rect(layout);
    let y = list.top + index as i32 * (K_PLAYLIST_ROW_HEIGHT + K_PLAYLIST_ROW_GAP) - scroll;
    rect(list.left, y, list.right, y + K_PLAYLIST_ROW_HEIGHT)
}

pub fn get_playlist_action_rects(layout: &PlaylistLayout) -> (RECT, RECT, RECT) {
    let card = layout.playlists_card;
    let y = card.bottom - 42;
    let left = card.left + 12;
    let right = card.right - 12;
    let gap = 6;
    let width = (right - left - gap * 2) / 3;
    let new_rect = rect(left, y, left + width, y + 32);
    let rename_rect = rect(new_rect.right + gap, y, new_rect.right + gap + width, y + 32);
    let delete_rect = rect(rename_rect.right + gap, y, right, y + 32);
    (new_rect, rename_rect, delete_rect)
}

pub fn get_playlist_items_list_rect(layout: &PlaylistLayout) -> RECT {
    let card = layout.items_card;
    rect(card.left + 10, card.top + 62, card.right - 10, card.bottom - 46)
}

pub fn get_playlist_item_row_rect(layout: &PlaylistLayout, scroll: i32, index: usize) -> RECT {
    let list = get_playlist_items_list_rect(layout);
    let y = list.top + index as i32 * (K_PLAYLIST_ITEM_ROW_HEIGHT + K_PLAYLIST_ITEM_ROW_GAP) - scroll;
    rect(list.left, y, list.right, y + K_PLAYLIST_ITEM_ROW_HEIGHT)
}

pub fn get_playlist_item_button_rects(row: &RECT) -> (RECT, RECT, RECT) {
    let size = 24;
    let right = row.right - 6;
    let y = row.top + ((row.bottom - row.top) - size) / 2;
    let remove_rect = rect(right - size, y, right, y + size);
    let down_rect = rect(remove_rect.left - 4 - size, y, remove_rect.left - 4, y + size);
    let up_rect = rect(down_rect.left - 4 - size, y, down_rect.left - 4, y + size);
    (up_rect, down_rect, remove_rect)
}

pub fn get_playlist_items_action_rects(layout: &PlaylistLayout) -> (RECT, RECT) {
    let card = layout.items_card;
    let y = card.bottom - 42;
    let left = card.left + 12;
    let right = card.right - 12;
    let add_width = (((right - left) * 30) / 100).clamp(112, 140);
    let add_rect = rect(left, y, left + add_width, y + 32);
    let active_rect = rect(add_rect.right + 8, y, right, y + 32);
    (add_rect, active_rect)
}

pub struct RotationLayout {
    pub header: RECT,
    pub status: RECT,
    pub rot_enabled: RECT,
    pub shuffle: RECT,
    pub next: RECT,
    pub interval_label: RECT,
    pub interval_down: RECT,
    pub interval_value: RECT,
    pub interval_up: RECT,
    pub next_info: RECT,
    pub info: RECT,
}

pub fn get_rotation_layout(layout: &PlaylistLayout) -> RotationLayout {
    let card = layout.rotation_card;
    let inner_left = card.left + 16;
    let inner_right = card.right - 16;
    let gap = 8;
    let row_y = card.top + 66;
    let button_height = 34;
    let available = (inner_right - inner_left) - gap * 2;
    let rot_width = (available * 42) / 100;
    let shuffle_width = (available * 32) / 100;
    let rot_enabled = rect(inner_left, row_y, inner_left + rot_width, row_y + button_height);
    let shuffle = rect(rot_enabled.right + gap, row_y, rot_enabled.right + gap + shuffle_width, row_y + button_height);
    let next = rect(shuffle.right + gap, row_y, inner_right, row_y + button_height);
    let interval_label = rect(inner_left, card.top + 112, inner_right, card.top + 130);
    let interval_y = card.top + 134;
    let small_height = 32;
    let interval_down = rect(inner_left, interval_y, inner_left + 36, interval_y + small_height);
    let interval_value = rect(interval_down.right + 6, interval_y, interval_down.right + 6 + 150, interval_y + small_height);
    let interval_up = rect(interval_value.right + 6, interval_y, interval_value.right + 6 + 36, interval_y + small_height);
    let next_info = rect(interval_up.right + 10, interval_y, inner_right, interval_y + small_height);
    let info = rect(inner_left, card.bottom - 28, inner_right, card.bottom - 10);
    RotationLayout {
        header: rect(inner_left, card.top + 12, inner_right, card.top + 32),
        status: rect(inner_left, card.top + 36, inner_right, card.top + 58),
        rot_enabled,
        shuffle,
        next,
        interval_label,
        interval_down,
        interval_value,
        interval_up,
        next_info,
        info,
    }
}

pub struct ScheduleLayout {
    pub header: RECT,
    pub status: RECT,
    pub toggle: RECT,
    pub start_label: RECT,
    pub start_value: RECT,
    pub start_down: RECT,
    pub start_up: RECT,
    pub end_label: RECT,
    pub end_value: RECT,
    pub end_down: RECT,
    pub end_up: RECT,
    pub days_label: RECT,
    pub day_buttons: [RECT; 7],
}

pub fn get_schedule_layout(layout: &PlaylistLayout) -> ScheduleLayout {
    let card = layout.schedule_card;
    let inner_left = card.left + 16;
    let inner_right = card.right - 16;
    let row_height = 32;
    let toggle = rect(inner_left, card.top + 64, inner_left + 160, card.top + 96);

    let time_row = |y: i32| -> (RECT, RECT, RECT, RECT) {
        let label = rect(inner_left, y, inner_left + 48, y + row_height);
        let value = rect(inner_left + 52, y, inner_left + 52 + 74, y + row_height);
        let down = rect(value.right + 6, y, value.right + 6 + 32, y + row_height);
        let up = rect(down.right + 5, y, down.right + 5 + 32, y + row_height);
        (label, value, down, up)
    };
    let (start_label, start_value, start_down, start_up) = time_row(card.top + 104);
    let (end_label, end_value, end_down, end_up) = time_row(card.top + 140);
    let days_label = rect(inner_left, card.top + 178, inner_right, card.top + 194);
    let day_width = 40.min(((inner_right - inner_left) - 6 * 4) / 7);
    let mut day_buttons = [RECT::default(); 7];
    for (index, slot) in day_buttons.iter_mut().enumerate() {
        let x = inner_left + index as i32 * (day_width + 4);
        *slot = rect(x, card.top + 196, x + day_width, card.top + 226);
    }
    ScheduleLayout {
        header: rect(inner_left, card.top + 12, inner_right, card.top + 32),
        status: rect(inner_left, card.top + 36, inner_right, card.top + 58),
        toggle,
        start_label,
        start_value,
        start_down,
        start_up,
        end_label,
        end_value,
        end_down,
        end_up,
        days_label,
        day_buttons,
    }
}

pub struct AddWallpapersLayout {
    pub grid: RECT,
    pub columns: i32,
    pub gap: i32,
    pub tile_width: i32,
    pub thumb_height: i32,
    pub tile_height: i32,
}

pub fn get_add_wallpapers_layout(client: &RECT) -> AddWallpapersLayout {
    let grid = rect(34, 102, client.right - 34, client.bottom - 68);
    let columns = 4;
    let gap = 12;
    let available_width = (grid.right - grid.left) - gap * (columns - 1);
    let tile_width = available_width / columns;
    let thumb_height = ((tile_width - 16) * 9) / 16;
    let tile_height = thumb_height + 42;
    AddWallpapersLayout {
        grid,
        columns,
        gap,
        tile_width,
        thumb_height,
        tile_height,
    }
}

pub fn get_add_wallpaper_tile_rect(layout: &AddWallpapersLayout, scroll: i32, index: usize) -> RECT {
    let row = index as i32 / layout.columns;
    let column = index as i32 % layout.columns;
    let x = layout.grid.left + column * (layout.tile_width + layout.gap);
    let y = layout.grid.top + row * (layout.tile_height + layout.gap) - scroll;
    rect(x, y, x + layout.tile_width, y + layout.tile_height)
}

pub fn get_add_wallpapers_max_scroll(layout: &AddWallpapersLayout, count: usize) -> i32 {
    let rows = (count as i32 + layout.columns - 1) / layout.columns;
    let content_height = if rows == 0 {
        0
    } else {
        rows * layout.tile_height + (rows - 1) * layout.gap
    };
    let view_height = layout.grid.bottom - layout.grid.top;
    (content_height - view_height).max(0)
}

// ---------------------------------------------------------------- screen drawing

unsafe fn draw_preview(app: &App, dc: HDC, r: &RECT) {
    draw_rounded_panel(dc, r, K_INPUT_BACKGROUND, K_CARD_BORDER, 10);
    let inset = 8;
    let inner = rect(r.left + inset, r.top + inset, r.right - inset, r.bottom - inset);
    if app.preview_bitmap.is_none() {
        let video = is_video_file_path(&app.current_wallpaper);
        draw_text_line(
            dc,
            if app.current_wallpaper.is_empty() {
                "NO PREVIEW"
            } else if video {
                "VIDEO"
            } else {
                "NO PREVIEW"
            },
            inner,
            app.card_title_font,
            K_TEXT_SECONDARY,
            DT_CENTER_ONLY,
        );
        return;
    }
    let saved = SaveDC(dc);
    if saved != 0 {
        let _ = IntersectClipRect(dc, inner.left, inner.top, inner.right, inner.bottom);
        draw_bitmap_cover(dc, app.preview_bitmap, &inner);
        let _ = RestoreDC(dc, saved);
    }
}

unsafe fn draw_sidebar(app: &App, dc: HDC, client: &RECT) {
    let height = client.bottom - client.top;
    let sidebar = rect(0, 0, K_SIDEBAR_WIDTH, height);
    fill_solid_rect(dc, &sidebar, K_SIDEBAR_BACKGROUND);

    let logo_rect = rect(22, 22, K_SIDEBAR_WIDTH - 20, 78);
    if app.branding_logo.is_some() {
        draw_alpha_bitmap(
            dc,
            app.branding_logo,
            app.branding_logo_width as i32,
            app.branding_logo_height as i32,
            &logo_rect,
        );
    } else {
        draw_text_line(
            dc,
            "LumenWall",
            rect(26, 24, K_SIDEBAR_WIDTH - 16, 56),
            app.title_font,
            K_TEXT_PRIMARY,
            DT_DEFAULT,
        );
    }
    draw_text_line(
        dc,
        "LIGHTWEIGHT WALLPAPER",
        rect(26, 82, K_SIDEBAR_WIDTH - 16, 102),
        app.small_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    let labels = ["Overview", "Library", "Playlist", "Settings"];
    for index in 0..4 {
        let r = get_sidebar_nav_rect(index);
        let active = app.current_view as i32 == index;
        if active {
            draw_rounded_panel(dc, &r, rgb(36, 43, 55), rgb(36, 43, 55), 9);
            let marker = rect(r.left, r.top + 9, r.left + 3, r.bottom - 9);
            fill_solid_rect(dc, &marker, K_ACCENT);
        }
        let text_rect = rect(r.left + 18, r.top, r.right - 10, r.bottom);
        draw_text_line(
            dc,
            labels[index as usize],
            text_rect,
            app.button_font,
            if active { rgb(235, 242, 255) } else { K_TEXT_SECONDARY },
            DT_DEFAULT,
        );
    }

    draw_text_line(
        dc,
        "IMAGES & VIDEO",
        rect(26, height - 122, K_SIDEBAR_WIDTH - 14, height - 102),
        app.small_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Direct3D 11",
        rect(26, height - 96, K_SIDEBAR_WIDTH - 14, height - 74),
        app.body_font,
        K_TEXT_PRIMARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Media Foundation",
        rect(26, height - 74, K_SIDEBAR_WIDTH - 14, height - 52),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    let version_text = format!("v{}  /  Phase 3", crate::app::APP_VERSION);
    draw_text_line(
        dc,
        &version_text,
        rect(26, height - 40, K_SIDEBAR_WIDTH - 14, height - 20),
        app.small_font,
        K_MUTED_TEXT,
        DT_DEFAULT,
    );
}

unsafe fn draw_overview(app: &App, dc: HDC, client: &RECT) {
    let metrics = get_overview_metrics(client);
    let (hero, render_card, playback_card) = (metrics.hero, metrics.render_card, metrics.playback_card);
    draw_rounded_panel(dc, &hero, K_CARD_BACKGROUND, K_CARD_BORDER, 16);

    let left = hero.left + 28;
    draw_text_line(
        dc,
        "CURRENT WALLPAPER",
        rect(left, hero.top + 22, left + 280, hero.top + 48),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Desktop surface",
        rect(left, hero.top + 52, left + 260, hero.top + 78),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    let name = if app.current_wallpaper.is_empty() {
        "No wallpaper selected".to_string()
    } else {
        file_name_from_path(&app.current_wallpaper).to_string()
    };
    draw_text_line(
        dc,
        &name,
        rect(left, hero.top + 82, hero.right - 360, hero.top + 126),
        app.heading_font,
        K_TEXT_PRIMARY,
        DT_DEFAULT,
    );
    let path = if app.current_wallpaper.is_empty() {
        "Choose an image or video to get started.".to_string()
    } else {
        app.current_wallpaper.clone()
    };
    draw_text_line(
        dc,
        &path,
        rect(left, hero.top + 126, hero.right - 360, hero.top + 154),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    let mut pill_text;
    let mut pill_fill = rgb(62, 55, 42);
    let mut pill_border = rgb(90, 76, 52);
    let mut pill_text_color = K_WARNING_TEXT;
    if app.current_wallpaper.is_empty() {
        pill_text = "WAITING FOR WALLPAPER".to_string();
    } else if app.paused {
        pill_text = "PAUSED - FULLSCREEN APP ACTIVE".to_string();
    } else if is_video_file_path(&app.current_wallpaper) {
        pill_text = "VIDEO WALLPAPER ACTIVE".to_string();
        pill_fill = rgb(31, 65, 51);
        pill_border = rgb(42, 91, 68);
        pill_text_color = K_SUCCESS_TEXT;
    } else {
        pill_text = "DESKTOP WALLPAPER ACTIVE".to_string();
        pill_fill = rgb(31, 65, 51);
        pill_border = rgb(42, 91, 68);
        pill_text_color = K_SUCCESS_TEXT;
    }

    let active_pill = rect(left, hero.top + 168, left + 300, hero.top + 192);
    draw_rounded_panel(dc, &active_pill, pill_fill, pill_border, 12);
    draw_text_line(dc, &pill_text, active_pill, app.small_font, pill_text_color, DT_CENTER_ONLY);

    let preview_rect = rect(hero.right - 328, hero.top + 28, hero.right - 28, hero.top + 198);
    draw_preview(app, dc, &preview_rect);

    draw_rounded_panel(dc, &render_card, K_CARD_BACKGROUND, K_CARD_BORDER, 14);
    draw_rounded_panel(dc, &playback_card, K_CARD_BACKGROUND, K_CARD_BORDER, 14);

    draw_text_line(
        dc,
        "RENDERER",
        rect(render_card.left + 22, render_card.top + 16, render_card.right - 16, render_card.top + 40),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Direct3D 11",
        rect(render_card.left + 22, render_card.top + 44, render_card.right - 16, render_card.top + 74),
        app.heading_font,
        K_TEXT_PRIMARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Images via WIC, videos via Media Foundation.",
        rect(render_card.left + 22, render_card.top + 82, render_card.right - 16, render_card.top + 108),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    draw_text_line(
        dc,
        "PLAYBACK",
        rect(playback_card.left + 22, playback_card.top + 16, playback_card.right - 16, playback_card.top + 40),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Auto-pause",
        rect(playback_card.left + 22, playback_card.top + 44, playback_card.right - 16, playback_card.top + 74),
        app.heading_font,
        K_TEXT_PRIMARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Pauses video while a fullscreen app or game is open.",
        rect(playback_card.left + 22, playback_card.top + 82, playback_card.right - 16, playback_card.top + 108),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    let width = client.right - client.left;
    let height = client.bottom - client.top;
    let footer = format!("LUMENWALL {}  /  IMAGES & VIDEO", crate::app::APP_VERSION);
    draw_text_line(
        dc,
        &footer,
        rect(K_CONTENT_LEFT, height - 32, width - K_CONTENT_RIGHT_PADDING, height - 12),
        app.small_font,
        K_MUTED_TEXT,
        DT_DEFAULT,
    );
}

unsafe fn draw_library(app: &App, dc: HDC, client: &RECT) {
    let width = client.right - client.left;
    let height = client.bottom - client.top;
    let layout = get_library_layout(client);

    draw_text_line(dc, "Your library", rect(K_CONTENT_LEFT, 22, width - 220, 58), app.heading_font, K_TEXT_PRIMARY, DT_DEFAULT);
    draw_text_line(
        dc,
        "Saved wallpapers. Click one to apply it, Rename to change its name, or \u{00D7} to delete.",
        rect(K_CONTENT_LEFT, 60, width - K_CONTENT_RIGHT_PADDING, 86),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    let saved = SaveDC(dc);
    if saved != 0 {
        let _ = IntersectClipRect(dc, layout.left, layout.top, layout.right, layout.bottom);
        if app.library.is_empty() {
            let empty_rect = rect(layout.left, layout.top, layout.right, layout.top + 180);
            draw_text_line(dc, "Your library is empty", empty_rect, app.heading_font, K_TEXT_SECONDARY, DT_CENTER_ONLY);
            let hint_rect = rect(layout.left, layout.top + 58, layout.right, layout.top + 88);
            draw_text_line(
                dc,
                "Choose a wallpaper from Overview and it will be saved here automatically.",
                hint_rect,
                app.body_font,
                K_TEXT_SECONDARY,
                DT_CENTER_ONLY,
            );
        }

        for (index, item) in app.library.iter().enumerate() {
            let tile = get_library_tile_rect(&layout, app.library_scroll, index);
            if tile.bottom < layout.top || tile.top > layout.bottom {
                continue;
            }
            let current = !app.current_wallpaper.is_empty() && ieq(&app.current_wallpaper, &item.path);
            let hovered_item = app.hovered_library_hit.index == index as i32;
            let hovered_delete = hovered_item && app.hovered_library_hit.kind == LibraryHitKind::Delete;
            let hovered_rename = hovered_item && app.hovered_library_hit.kind == LibraryHitKind::Rename;
            let tile_border = if current {
                K_ACCENT
            } else if hovered_item {
                rgb(74, 84, 102)
            } else {
                K_CARD_BORDER
            };
            draw_rounded_panel(dc, &tile, K_CARD_BACKGROUND, tile_border, 12);

            let thumb = get_library_thumb_rect(&layout, &tile);
            fill_solid_rect(dc, &thumb, K_INPUT_BACKGROUND);
            if item.thumbnail.is_some() {
                let thumb_saved = SaveDC(dc);
                if thumb_saved != 0 {
                    let _ = IntersectClipRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom);
                    draw_bitmap_cover(dc, item.thumbnail, &thumb);
                    let _ = RestoreDC(dc, thumb_saved);
                }
            } else {
                draw_text_line(
                    dc,
                    if item.is_video { "VIDEO" } else { "IMAGE" },
                    thumb,
                    app.card_title_font,
                    K_TEXT_SECONDARY,
                    DT_CENTER_ONLY,
                );
            }

            if item.is_video {
                let badge = rect(thumb.left + 8, thumb.top + 8, thumb.left + 58, thumb.top + 26);
                draw_rounded_panel(dc, &badge, K_WINDOW_BACKGROUND, K_CARD_BORDER, 7);
                draw_text_line(dc, "VIDEO", badge, app.small_font, K_TEXT_PRIMARY, DT_CENTER_ONLY);
            }

            let delete_rect = get_library_delete_rect(&layout, &tile);
            draw_rounded_panel(
                dc,
                &delete_rect,
                if hovered_delete { K_DANGER } else { K_WINDOW_BACKGROUND },
                if hovered_delete { rgb(224, 96, 107) } else { rgb(96, 56, 62) },
                8,
            );
            draw_text_line(
                dc,
                "\u{00D7}",
                delete_rect,
                app.button_font,
                if hovered_delete { rgb(255, 255, 255) } else { K_DANGER_TEXT },
                DT_CENTER_ONLY,
            );

            let rename_rect = get_library_rename_rect(&layout, &tile);
            draw_rounded_panel(
                dc,
                &rename_rect,
                if hovered_rename { K_BUTTON_SECONDARY } else { rgb(39, 46, 57) },
                if hovered_rename { K_ACCENT } else { K_CARD_BORDER },
                7,
            );
            draw_text_line(
                dc,
                "Rename",
                rename_rect,
                app.small_font,
                if hovered_rename { rgb(255, 255, 255) } else { K_TEXT_PRIMARY },
                DT_CENTER_ONLY,
            );

            let name_rect = rect(tile.left + 12, thumb.bottom + 4, rename_rect.left - 8, tile.bottom - 4);
            draw_text_line(
                dc,
                &item.name,
                name_rect,
                app.body_font,
                if current { K_TEXT_PRIMARY } else { K_TEXT_SECONDARY },
                DT_DEFAULT,
            );
        }
        let _ = RestoreDC(dc, saved);
    }

    let track_height = layout.bottom - layout.top;
    if app.library_max_scroll > 0 && track_height > 0 && track_height + app.library_max_scroll > 0 {
        let raw_thumb_height = track_height * track_height / (track_height + app.library_max_scroll);
        let thumb_height = raw_thumb_height.max(28);
        let thumb_top = layout.top
            + (track_height - thumb_height) * app.library_scroll.min(app.library_max_scroll) / app.library_max_scroll;
        let track = rect(layout.right + 10, layout.top, layout.right + 15, layout.bottom);
        let thumb = rect(track.left, thumb_top, track.right, thumb_top + thumb_height);
        fill_solid_rect(dc, &track, rgb(31, 35, 44));
        fill_solid_rect(dc, &thumb, rgb(78, 91, 114));
    }

    let footer = format!("LUMENWALL {}  /  LIBRARY", crate::app::APP_VERSION);
    draw_text_line(
        dc,
        &footer,
        rect(K_CONTENT_LEFT, height - 32, width - K_CONTENT_RIGHT_PADDING, height - 12),
        app.small_font,
        K_MUTED_TEXT,
        DT_DEFAULT,
    );
}

unsafe fn draw_settings(app: &App, dc: HDC, client: &RECT) {
    let height = client.bottom - client.top;
    let right = content_right(client);
    let layout = get_settings_layout(client);

    draw_text_line(dc, "Settings", rect(K_CONTENT_LEFT, 22, right, 58), app.heading_font, K_TEXT_PRIMARY, DT_DEFAULT);
    draw_text_line(
        dc,
        "Tune how wallpapers fill the screen, startup behavior, and updates.",
        rect(K_CONTENT_LEFT, 60, right, 86),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    for card in [&layout.fit_card, &layout.startup_card, &layout.playback_card, &layout.update_card] {
        draw_rounded_panel(dc, card, K_CARD_BACKGROUND, K_CARD_BORDER, 14);
    }

    draw_text_line(
        dc,
        "WALLPAPER FIT",
        rect(layout.fit_card.left + 24, layout.fit_card.top + 16, layout.fit_card.right - 24, layout.fit_card.top + 40),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Fill crops to cover every pixel; Fit shows the whole wallpaper with black bars.",
        rect(layout.fit_card.left + 24, layout.fit_card.top + 46, layout.fit_card.right - 24, layout.fit_card.top + 96),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_WRAP_TOP,
    );

    draw_text_line(
        dc,
        "STARTUP",
        rect(layout.startup_card.left + 24, layout.startup_card.top + 16, layout.startup_card.right - 24, layout.startup_card.top + 40),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Launch with Windows",
        rect(layout.startup_card.left + 24, layout.startup_card.top + 42, layout.startup_card.right - 24, layout.startup_card.top + 72),
        app.heading_font,
        K_TEXT_PRIMARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Start LumenWall automatically when you sign in.",
        rect(layout.startup_card.left + 24, layout.startup_card.top + 76, layout.startup_card.right - 24, layout.startup_card.top + 104),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_WRAP_TOP,
    );

    draw_text_line(
        dc,
        "AUTO-PAUSE",
        rect(layout.playback_card.left + 24, layout.playback_card.top + 16, layout.playback_card.right - 24, layout.playback_card.top + 40),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Fullscreen aware",
        rect(layout.playback_card.left + 24, layout.playback_card.top + 42, layout.playback_card.right - 24, layout.playback_card.top + 72),
        app.heading_font,
        K_TEXT_PRIMARY,
        DT_DEFAULT,
    );
    draw_text_line(
        dc,
        "Video decoding pauses automatically when a fullscreen app or game covers the desktop.",
        rect(layout.playback_card.left + 24, layout.playback_card.top + 76, layout.playback_card.right - 24, layout.playback_card.top + 132),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_WRAP_TOP,
    );
    draw_text_line(
        dc,
        if app.paused {
            "Status: paused by a fullscreen app"
        } else {
            "Status: monitoring the foreground window"
        },
        rect(layout.playback_card.left + 24, layout.playback_card.top + 146, layout.playback_card.right - 24, layout.playback_card.top + 172),
        app.small_font,
        if app.paused { K_WARNING_TEXT } else { K_SUCCESS_TEXT },
        DT_DEFAULT,
    );

    draw_text_line(
        dc,
        "UPDATES",
        rect(layout.update_card.left + 24, layout.update_card.top + 16, layout.update_card.right - 24, layout.update_card.top + 40),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    let version_label = format!("Version {}", crate::app::APP_VERSION);
    draw_text_line(
        dc,
        &version_label,
        rect(layout.update_card.left + 24, layout.update_card.top + 42, layout.update_card.right - 24, layout.update_card.top + 72),
        app.heading_font,
        K_TEXT_PRIMARY,
        DT_DEFAULT,
    );
    let update_color = if app.update_info.update_available { K_SUCCESS_TEXT } else { K_TEXT_SECONDARY };
    draw_text_line(
        dc,
        &app.update_status_text,
        rect(layout.update_card.left + 24, layout.update_card.top + 76, layout.update_card.right - 24, layout.update_card.top + 116),
        app.body_font,
        update_color,
        DT_WRAP_TOP,
    );

    let footer = format!("LUMENWALL {}  /  SETTINGS", crate::app::APP_VERSION);
    draw_text_line(
        dc,
        &footer,
        rect(K_CONTENT_LEFT, height - 32, right, height - 12),
        app.small_font,
        K_MUTED_TEXT,
        DT_DEFAULT,
    );
}

pub fn rotation_status_text(app: &App) -> (String, COLORREF) {
    let now = crate::app::local_system_time();
    let in_window = !app.rotation.schedule_enabled
        || is_within_schedule(
            &app.rotation,
            minute_of_day_from_system_time(now.wHour, now.wMinute),
            now.wDayOfWeek as i32,
        );
    let active_index = app.find_active_playlist_index();
    if !app.rotation.enabled {
        if app.playlists.is_empty() {
            return ("Create a playlist, add wallpapers, then turn rotation on.".into(), K_TEXT_SECONDARY);
        }
        if active_index < 0 {
            return ("Rotation is off. Select a playlist with \"Use for rotation\".".into(), K_TEXT_SECONDARY);
        }
        return ("Rotation is off. Turn it on to cycle the active playlist automatically.".into(), K_TEXT_SECONDARY);
    }
    if app.playlists.is_empty() {
        return ("Create a playlist to start rotating wallpapers.".into(), K_WARNING_TEXT);
    }
    if active_index < 0 {
        return ("No playlist selected for rotation. Use \"Use for rotation\".".into(), K_WARNING_TEXT);
    }
    let playlist = &app.playlists[active_index as usize];
    if playlist.items.is_empty() {
        return (
            format!("Active playlist \"{}\" is empty. Add wallpapers to it.", playlist.name),
            K_WARNING_TEXT,
        );
    }
    if !in_window {
        return (
            "Schedule active - rotation is paused outside the scheduled window.".into(),
            K_WARNING_TEXT,
        );
    }
    let mut text = format!("Active playlist: \"{}\"", playlist.name);
    if app.rotation.schedule_enabled {
        text.push_str(" (inside schedule)");
    }
    (text, K_SUCCESS_TEXT)
}

pub fn schedule_status_text(app: &App) -> (String, COLORREF) {
    let now = crate::app::local_system_time();
    if !app.rotation.schedule_enabled {
        return ("Schedule is off - rotation can run at any time.".into(), K_TEXT_SECONDARY);
    }
    if app.rotation.schedule_days_mask == 0 {
        return ("No days selected - rotation stays paused.".into(), K_WARNING_TEXT);
    }
    let minute = minute_of_day_from_system_time(now.wHour, now.wMinute);
    let in_window = is_within_schedule(&app.rotation, minute, now.wDayOfWeek as i32);
    let range = format!(
        "{} - {}",
        format_time_of_day(app.rotation.schedule_start_minutes),
        format_time_of_day(app.rotation.schedule_end_minutes)
    );
    if in_window {
        return (format!("Inside schedule ({}) - rotation allowed.", range), K_SUCCESS_TEXT);
    }
    (format!("Outside schedule ({}) - rotation paused.", range), K_WARNING_TEXT)
}

unsafe fn draw_playlist_scrollbar(dc: HDC, view_rect: &RECT, scroll: i32, max_scroll: i32) {
    let track_height = view_rect.bottom - view_rect.top;
    if max_scroll <= 0 || track_height <= 0 {
        return;
    }
    let thumb_height = (track_height * track_height / (track_height + max_scroll)).max(28);
    let thumb_top = view_rect.top + (track_height - thumb_height) * scroll.min(max_scroll) / max_scroll;
    let track = rect(view_rect.right + 2, view_rect.top, view_rect.right + 5, view_rect.bottom);
    let thumb = rect(track.left, thumb_top, track.right, thumb_top + thumb_height);
    fill_solid_rect(dc, &track, rgb(31, 35, 44));
    fill_solid_rect(dc, &thumb, rgb(78, 91, 114));
}

unsafe fn draw_playlist(app: &App, dc: HDC, client: &RECT) {
    let width = client.right - client.left;
    let height = client.bottom - client.top;
    let layout = get_playlist_layout(client);

    draw_text_line(dc, "Playlists & rotation", rect(K_CONTENT_LEFT, 22, width - 220, 58), app.heading_font, K_TEXT_PRIMARY, DT_DEFAULT);
    draw_text_line(
        dc,
        "Build playlists, rotate wallpapers on a timer and limit rotation to a schedule.",
        rect(K_CONTENT_LEFT, 60, width - K_CONTENT_RIGHT_PADDING, 86),
        app.body_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    for card in [&layout.playlists_card, &layout.items_card, &layout.rotation_card, &layout.schedule_card] {
        draw_rounded_panel(dc, card, K_CARD_BACKGROUND, K_CARD_BORDER, 14);
    }

    let playlists_card = layout.playlists_card;
    draw_text_line(
        dc,
        "PLAYLISTS",
        rect(playlists_card.left + 16, playlists_card.top + 12, playlists_card.right - 16, playlists_card.top + 32),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    let playlist_list_rect = get_playlist_list_rect(&layout);
    let active_index = app.find_active_playlist_index();
    let playlist_saved = SaveDC(dc);
    if playlist_saved != 0 {
        let _ = IntersectClipRect(dc, playlist_list_rect.left, playlist_list_rect.top, playlist_list_rect.right, playlist_list_rect.bottom);
        if app.playlists.is_empty() {
            draw_text_line(
                dc,
                "No playlists yet.",
                rect(playlist_list_rect.left, playlist_list_rect.top, playlist_list_rect.right, playlist_list_rect.top + 60),
                app.body_font,
                K_TEXT_SECONDARY,
                DT_CENTER_ONLY,
            );
            draw_text_line(
                dc,
                "Use New to create your first playlist.",
                rect(playlist_list_rect.left, playlist_list_rect.top + 36, playlist_list_rect.right, playlist_list_rect.top + 60),
                app.small_font,
                K_TEXT_SECONDARY,
                DT_CENTER_ONLY,
            );
        }
        for (index, playlist) in app.playlists.iter().enumerate() {
            let row = get_playlist_row_rect(&layout, app.playlist_list_scroll, index);
            if row.bottom < playlist_list_rect.top || row.top > playlist_list_rect.bottom {
                continue;
            }
            let selected = index as i32 == app.selected_playlist_index;
            let hovered = app.hovered_playlist_hit.kind == PlaylistHitKind::PlaylistRow
                && app.hovered_playlist_hit.playlist_index == index as i32;
            let fill = if selected { rgb(35, 45, 63) } else { rgb(25, 29, 36) };
            let border = if selected {
                K_ACCENT
            } else if hovered {
                rgb(74, 84, 102)
            } else {
                K_CARD_BORDER
            };
            draw_rounded_panel(dc, &row, fill, border, 8);

            let active = index as i32 == active_index;
            let name_rect = rect(row.left + 12, row.top, row.right - if active { 80 } else { 10 }, row.bottom);
            draw_text_line(
                dc,
                &playlist.name,
                name_rect,
                app.body_font,
                if selected { K_TEXT_PRIMARY } else { K_TEXT_SECONDARY },
                DT_DEFAULT,
            );
            if active {
                let badge = rect(row.right - 72, row.top + 9, row.right - 8, row.bottom - 9);
                draw_rounded_panel(dc, &badge, rgb(31, 65, 51), rgb(42, 91, 68), 7);
                draw_text_line(dc, "ROTATE", badge, app.small_font, K_SUCCESS_TEXT, DT_CENTER_ONLY);
            }
        }
        let _ = RestoreDC(dc, playlist_saved);
    }
    draw_playlist_scrollbar(dc, &playlist_list_rect, app.playlist_list_scroll, app.playlist_list_max_scroll);

    let items_card = layout.items_card;
    draw_text_line(
        dc,
        "WALLPAPERS IN PLAYLIST",
        rect(items_card.left + 16, items_card.top + 10, items_card.right - 16, items_card.top + 28),
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );
    let selected_playlist = app
        .selected_playlist_index
        .try_into()
        .ok()
        .and_then(|index: usize| app.playlists.get(index));
    draw_text_line(
        dc,
        selected_playlist.map_or("No playlist selected", |playlist| playlist.name.as_str()),
        rect(items_card.left + 16, items_card.top + 28, items_card.right - 16, items_card.top + 56),
        app.heading_font,
        if selected_playlist.is_some() { K_TEXT_PRIMARY } else { K_TEXT_SECONDARY },
        DT_DEFAULT,
    );

    let items_list_rect = get_playlist_items_list_rect(&layout);
    let items_saved = SaveDC(dc);
    if items_saved != 0 {
        let _ = IntersectClipRect(dc, items_list_rect.left, items_list_rect.top, items_list_rect.right, items_list_rect.bottom);
        if selected_playlist.is_none() {
            draw_text_line(
                dc,
                "Create or select a playlist to manage its wallpapers.",
                items_list_rect,
                app.body_font,
                K_TEXT_SECONDARY,
                DT_CENTER_ONLY,
            );
        } else if selected_playlist.unwrap().items.is_empty() {
            draw_text_line(
                dc,
                "This playlist is empty.",
                rect(items_list_rect.left, items_list_rect.top + 24, items_list_rect.right, items_list_rect.top + 56),
                app.body_font,
                K_TEXT_SECONDARY,
                DT_CENTER_ONLY,
            );
            draw_text_line(
                dc,
                "Use Add wallpapers to add wallpapers from your library.",
                rect(items_list_rect.left, items_list_rect.top + 56, items_list_rect.right, items_list_rect.top + 80),
                app.small_font,
                K_TEXT_SECONDARY,
                DT_CENTER_ONLY,
            );
        }
        if let Some(selected_playlist) = selected_playlist {
            for (index, path) in selected_playlist.items.iter().enumerate() {
                let row = get_playlist_item_row_rect(&layout, app.playlist_items_scroll, index);
                if row.bottom < items_list_rect.top || row.top > items_list_rect.bottom {
                    continue;
                }
                let current = !app.current_wallpaper.is_empty() && ieq(&app.current_wallpaper, path);
                let missing = !crate::app::is_available_playlist_item(path);
                let hovered_item = app.hovered_playlist_hit.playlist_index == app.selected_playlist_index
                    && app.hovered_playlist_hit.item_index == index as i32;
                let border = if current {
                    K_ACCENT
                } else if hovered_item && app.hovered_playlist_hit.kind == PlaylistHitKind::ItemRow {
                    rgb(74, 84, 102)
                } else {
                    K_CARD_BORDER
                };
                draw_rounded_panel(dc, &row, rgb(24, 28, 35), border, 8);

                let thumb = rect(row.left + 6, row.top + 4, row.left + 62, row.bottom - 4);
                fill_solid_rect(dc, &thumb, K_INPUT_BACKGROUND);
                let mut thumbnail = None;
                let mut is_video = is_video_file_path(path);
                for library_item in &app.library {
                    if ieq(&library_item.path, path) {
                        thumbnail = library_item.thumbnail;
                        is_video = library_item.is_video;
                        break;
                    }
                }
                if thumbnail.is_some() {
                    let thumb_saved = SaveDC(dc);
                    if thumb_saved != 0 {
                        let _ = IntersectClipRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom);
                        draw_bitmap_cover(dc, thumbnail, &thumb);
                        let _ = RestoreDC(dc, thumb_saved);
                    }
                } else {
                    draw_text_line(
                        dc,
                        if is_video { "VIDEO" } else { "IMAGE" },
                        thumb,
                        app.small_font,
                        K_TEXT_SECONDARY,
                        DT_CENTER_ONLY,
                    );
                }

                let (up_rect, down_rect, remove_rect) = get_playlist_item_button_rects(&row);
                let draw_row_button = |r: &RECT, glyph: &str, enabled: bool, hovered: bool, danger: bool| {
                    let mut fill = rgb(39, 46, 57);
                    let mut button_border = K_CARD_BORDER;
                    let mut text_color = if enabled { K_TEXT_PRIMARY } else { rgb(91, 99, 113) };
                    if enabled && hovered {
                        fill = if danger { K_DANGER } else { K_BUTTON_SECONDARY };
                        button_border = if danger { rgb(224, 96, 107) } else { K_ACCENT };
                        text_color = rgb(255, 255, 255);
                    } else if !enabled && danger {
                        text_color = rgb(91, 99, 113);
                    } else if danger {
                        text_color = K_DANGER_TEXT;
                    }
                    draw_rounded_panel(dc, r, fill, button_border, 6);
                    draw_text_line(dc, glyph, *r, app.small_font, text_color, DT_CENTER_ONLY);
                };
                let last_index = selected_playlist.items.len() as i32 - 1;
                draw_row_button(&up_rect, "\u{2191}", index > 0, hovered_item && app.hovered_playlist_hit.kind == PlaylistHitKind::ItemUp, false);
                draw_row_button(&down_rect, "\u{2193}", (index as i32) < last_index, hovered_item && app.hovered_playlist_hit.kind == PlaylistHitKind::ItemDown, false);
                draw_row_button(&remove_rect, "\u{00D7}", true, hovered_item && app.hovered_playlist_hit.kind == PlaylistHitKind::ItemRemove, true);

                let mut label = file_name_from_path(path).to_string();
                if missing {
                    label.push_str("  (missing)");
                }
                let name_rect = rect(thumb.right + 10, row.top, up_rect.left - 8, row.bottom);
                draw_text_line(
                    dc,
                    &label,
                    name_rect,
                    app.body_font,
                    if missing { K_WARNING_TEXT } else if current { K_TEXT_PRIMARY } else { K_TEXT_SECONDARY },
                    DT_DEFAULT,
                );
            }
        }
        let _ = RestoreDC(dc, items_saved);
    }
    draw_playlist_scrollbar(dc, &items_list_rect, app.playlist_items_scroll, app.playlist_items_max_scroll);

    let rotation_layout = get_rotation_layout(&layout);
    draw_text_line(dc, "AUTOMATIC ROTATION", rotation_layout.header, app.card_title_font, K_TEXT_SECONDARY, DT_DEFAULT);
    let (rotation_status, rotation_status_color) = rotation_status_text(app);
    draw_text_line(dc, &rotation_status, rotation_layout.status, app.small_font, rotation_status_color, DT_DEFAULT);
    draw_text_line(dc, "ROTATION INTERVAL", rotation_layout.interval_label, app.card_title_font, K_TEXT_SECONDARY, DT_DEFAULT);
    draw_rounded_panel(dc, &rotation_layout.interval_value, K_INPUT_BACKGROUND, K_CARD_BORDER, 8);
    draw_text_line(
        dc,
        &format_interval_label(app.rotation.interval_minutes),
        rotation_layout.interval_value,
        app.body_font,
        K_TEXT_PRIMARY,
        DT_CENTER_ONLY,
    );

    let mut next_text = String::new();
    if app.rotation.enabled {
        let now = crate::app::local_system_time();
        let in_window = !app.rotation.schedule_enabled
            || is_within_schedule(
                &app.rotation,
                minute_of_day_from_system_time(now.wHour, now.wMinute),
                now.wDayOfWeek as i32,
            );
        if !in_window {
            next_text = "Paused".into();
        } else if app.next_rotation_at != 0 {
            let now_tick = tick_count64();
            let remaining = app.next_rotation_at.saturating_sub(now_tick);
            let minutes_ahead = ((remaining + 30000) / 60000) as i32;
            let next_minute = adjust_minutes_of_day(
                minute_of_day_from_system_time(now.wHour, now.wMinute) + minutes_ahead,
                0,
            );
            next_text = format!("Next {}", format_time_of_day(next_minute));
        }
    }
    if !next_text.is_empty() {
        draw_text_line(dc, &next_text, rotation_layout.next_info, app.small_font, K_TEXT_SECONDARY, DT_RIGHT_ONLY);
    }
    draw_text_line(
        dc,
        "Each rotation picks the next available wallpaper in the playlist.",
        rotation_layout.info,
        app.small_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    let schedule_layout = get_schedule_layout(&layout);
    draw_text_line(dc, "SCHEDULE", schedule_layout.header, app.card_title_font, K_TEXT_SECONDARY, DT_DEFAULT);
    let (schedule_status, schedule_color) = schedule_status_text(app);
    draw_text_line(dc, &schedule_status, schedule_layout.status, app.small_font, schedule_color, DT_DEFAULT);
    draw_text_line(dc, "Start", schedule_layout.start_label, app.body_font, K_TEXT_SECONDARY, DT_DEFAULT);
    draw_rounded_panel(dc, &schedule_layout.start_value, K_INPUT_BACKGROUND, K_CARD_BORDER, 8);
    draw_text_line(
        dc,
        &format_time_of_day(app.rotation.schedule_start_minutes),
        schedule_layout.start_value,
        app.body_font,
        K_TEXT_PRIMARY,
        DT_CENTER_ONLY,
    );
    draw_text_line(dc, "End", schedule_layout.end_label, app.body_font, K_TEXT_SECONDARY, DT_DEFAULT);
    draw_rounded_panel(dc, &schedule_layout.end_value, K_INPUT_BACKGROUND, K_CARD_BORDER, 8);
    draw_text_line(
        dc,
        &format_time_of_day(app.rotation.schedule_end_minutes),
        schedule_layout.end_value,
        app.body_font,
        K_TEXT_PRIMARY,
        DT_CENTER_ONLY,
    );
    draw_text_line(
        dc,
        &format!("DAYS   {}", format_days_label(app.rotation.schedule_days_mask)),
        schedule_layout.days_label,
        app.card_title_font,
        K_TEXT_SECONDARY,
        DT_DEFAULT,
    );

    let footer = format!("LUMENWALL {}  /  PLAYLISTS & ROTATION", crate::app::APP_VERSION);
    draw_text_line(
        dc,
        &footer,
        rect(K_CONTENT_LEFT, height - 32, width - K_CONTENT_RIGHT_PADDING, height - 12),
        app.small_font,
        K_MUTED_TEXT,
        DT_DEFAULT,
    );
}

pub unsafe fn draw_main_window(app: &App, dc: HDC, client: &RECT) {
    let width = client.right - client.left;
    let height = client.bottom - client.top;
    if width <= 0 || height <= 0 {
        return;
    }
    fill_solid_rect(dc, &rect(0, 0, width, height), K_WINDOW_BACKGROUND);
    draw_sidebar(app, dc, client);
    match app.current_view {
        View::Overview => draw_overview(app, dc, client),
        View::Library => draw_library(app, dc, client),
        View::Playlist => draw_playlist(app, dc, client),
        View::Settings => draw_settings(app, dc, client),
    }
}

pub unsafe fn draw_dialog_background(dc: HDC, client: &RECT) {
    fill_solid_rect(dc, &rect(0, 0, client.right, client.bottom), K_WINDOW_BACKGROUND);
}
