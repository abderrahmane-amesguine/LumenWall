use crate::app::{app, apply_dark_window_frame};
use crate::library::{is_valid_library_name_input, LibraryItem};
use crate::playlist::is_valid_playlist_name_input;
use crate::ui::*;
use crate::util::{from_wide, ieq, pcwstr, trim_whitespace, wide};
use std::ffi::c_void;
use windows::core::{w, PCWSTR};
use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::Storage::FileSystem::{GetFileAttributesW, INVALID_FILE_ATTRIBUTES};
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::UI::Controls::{DRAWITEMSTRUCT, EM_SETSEL};
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::WindowsAndMessaging::*;

const CMD_IDOK: u32 = 1;
const CMD_IDCANCEL: u32 = 2;
const CMD_IDYES: u32 = 6;
const RENAME_EDIT_ID: u32 = 3001;
const PLAYLIST_NAME_EDIT_ID: u32 = 3002;

const ACTION_DEFAULT: DRAW_TEXT_FORMAT = DRAW_TEXT_FORMAT(
    DT_LEFT.0 | DT_VCENTER.0 | DT_SINGLELINE.0 | DT_END_ELLIPSIS.0,
);
const ACTION_CENTER: DRAW_TEXT_FORMAT =
    DRAW_TEXT_FORMAT(DT_CENTER.0 | DT_VCENTER.0 | DT_SINGLELINE.0);
const ACTION_WRAP_LEFT_TOP: DRAW_TEXT_FORMAT =
    DRAW_TEXT_FORMAT(DT_LEFT.0 | DT_TOP.0 | DT_WORDBREAK.0 | DT_END_ELLIPSIS.0);

unsafe fn delete_brush(brush: Option<HBRUSH>) {
    if let Some(brush) = brush {
        if !brush.0.is_null() {
            let _ = DeleteObject(brush.into());
        }
    }
}

unsafe fn close_modal_dialog(dialog: HWND) {
    if let Ok(owner) = GetWindow(dialog, GW_OWNER) {
        if !owner.0.is_null() {
            let _ = EnableWindow(owner, true);
            let _ = SetForegroundWindow(owner);
        }
    }
    let _ = DestroyWindow(dialog);
}

unsafe fn create_modal_dialog_button(parent: HWND, label: &str, id: u32, r: RECT) -> Option<HWND> {
    let label_w = wide(label);
    let instance = app().instance;
    let button = CreateWindowExW(
        WINDOW_EX_STYLE(0),
        w!("BUTTON"),
        pcwstr(&label_w),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WINDOW_STYLE(BS_OWNERDRAW as u32),
        r.left,
        r.top,
        r.right - r.left,
        r.bottom - r.top,
        Some(parent),
        Some(HMENU(id as usize as *mut c_void)),
        Some(instance),
        None,
    )
    .ok()?;
    if let Some(font) = app().button_font {
        SendMessageW(
            button,
            WM_SETFONT,
            Some(WPARAM(font.0 as usize)),
            Some(LPARAM(1)),
        );
    }
    Some(button)
}

fn register_dialog_class(
    class_name: PCWSTR,
    proc: WNDPROC,
) -> bool {
    let app_icons = (app().app_large_icon, app().app_small_icon);
    let icon = app_icons
        .0
        .unwrap_or_else(|| unsafe { LoadIconW(None, IDI_APPLICATION).unwrap_or_default() });
    let small_icon = app_icons.1.unwrap_or(icon);
    let window_class = WNDCLASSEXW {
        cbSize: std::mem::size_of::<WNDCLASSEXW>() as u32,
        style: WNDCLASS_STYLES(0),
        lpfnWndProc: proc,
        cbClsExtra: 0,
        cbWndExtra: 0,
        hInstance: app().instance,
        hIcon: icon,
        hCursor: unsafe { LoadCursorW(None, IDC_ARROW).unwrap_or_default() },
        hbrBackground: HBRUSH::default(),
        lpszMenuName: PCWSTR::null(),
        lpszClassName: class_name,
        hIconSm: small_icon,
    };
    let atom = unsafe { RegisterClassExW(&window_class) };
    atom != 0 || unsafe { GetLastError() } == ERROR_CLASS_ALREADY_EXISTS
}

unsafe fn create_dark_modal_dialog(
    owner: HWND,
    class_name: PCWSTR,
    proc: WNDPROC,
    title: &str,
    client_width: i32,
    client_height: i32,
    param: *const c_void,
) -> Option<HWND> {
    if owner.0.is_null() {
        return None;
    }
    if !register_dialog_class(class_name, proc) {
        return None;
    }

    let mut bounds = RECT {
        left: 0,
        top: 0,
        right: client_width,
        bottom: client_height,
    };
    let style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    let ex_style = WS_EX_DLGMODALFRAME;
    let _ = AdjustWindowRectEx(&mut bounds, style, false, ex_style);
    let width = bounds.right - bounds.left;
    let height = bounds.bottom - bounds.top;

    let mut owner_rect = RECT::default();
    let _ = GetWindowRect(owner, &mut owner_rect);
    let mut x = owner_rect.left + ((owner_rect.right - owner_rect.left) - width) / 2;
    let mut y = owner_rect.top + ((owner_rect.bottom - owner_rect.top) - height) / 2;

    let monitor = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    let mut monitor_info = MONITORINFO {
        cbSize: std::mem::size_of::<MONITORINFO>() as u32,
        ..Default::default()
    };
    if GetMonitorInfoW(monitor, &mut monitor_info).as_bool() {
        let work = monitor_info.rcWork;
        x = x.clamp(work.left, (work.right - width).max(work.left));
        y = y.clamp(work.top, (work.bottom - height).max(work.top));
    }

    let _ = EnableWindow(owner, false);
    let title_w = wide(title);
    let instance = app().instance;
    let dialog = match CreateWindowExW(
        ex_style,
        class_name,
        pcwstr(&title_w),
        style,
        x,
        y,
        width,
        height,
        Some(owner),
        None,
        Some(instance),
        Some(param),
    ) {
        Ok(dialog) => dialog,
        Err(_) => {
            let _ = EnableWindow(owner, true);
            return None;
        }
    };
    apply_dark_window_frame(dialog);
    let _ = ShowWindow(dialog, SW_SHOW);
    let _ = SetForegroundWindow(dialog);
    Some(dialog)
}

unsafe fn run_dark_modal_loop(
    owner: HWND,
    dialog: HWND,
    ok_command: u32,
    cancel_command: u32,
    cancel_control: Option<HWND>,
) {
    let mut message = MSG::default();
    while IsWindow(Some(dialog)).as_bool() {
        let result = GetMessageW(&mut message, None, 0, 0).0;
        if result <= 0 {
            break;
        }
        if message.message == WM_KEYDOWN {
            if message.wParam.0 as u32 == VK_ESCAPE.0 as u32 && cancel_command != 0 {
                let _ = PostMessageW(
                    Some(dialog),
                    WM_COMMAND,
                    WPARAM(cancel_command as usize),
                    LPARAM(0),
                );
                continue;
            }
            if message.wParam.0 as u32 == VK_RETURN.0 as u32 {
                let command = if cancel_control.map_or(false, |control| GetFocus() == control) {
                    cancel_command
                } else {
                    ok_command
                };
                if command != 0 {
                    let _ = PostMessageW(
                        Some(dialog),
                        WM_COMMAND,
                        WPARAM(command as usize),
                        LPARAM(0),
                    );
                    continue;
                }
            }
        }
        if !IsDialogMessageW(dialog, &mut message).as_bool() {
            let _ = TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    let _ = EnableWindow(owner, true);
    let _ = SetForegroundWindow(owner);
}

unsafe fn read_control_text(control: HWND) -> String {
    if control.0.is_null() {
        return String::new();
    }
    let length = GetWindowTextLengthW(control).max(0) as usize;
    let mut buffer = vec![0u16; length + 1];
    let copied = GetWindowTextW(control, &mut buffer).max(0) as usize;
    from_wide(&buffer[..copied.min(buffer.len())])
}

unsafe fn paint_dialog_background(dc: HDC, window: HWND) -> RECT {
    let mut client = RECT::default();
    let _ = GetClientRect(window, &mut client);
    fill_solid_rect(dc, &rect(0, 0, client.right, client.bottom), K_WINDOW_BACKGROUND);
    let card = rect(16, 16, client.right - 16, client.bottom - 16);
    draw_rounded_panel(dc, &card, K_CARD_BACKGROUND, K_CARD_BORDER, 14);
    client
}

// ---------------------------------------------------------------- message / error dialog

struct MessageDialogState {
    message: String,
    ok_button: Option<HWND>,
}

unsafe extern "system" fn message_dialog_proc(window: HWND, message: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    let mut state_ptr = GetWindowLongPtrW(window, GWLP_USERDATA) as *mut MessageDialogState;
    if message == WM_NCCREATE {
        let create = &*(lparam.0 as *const CREATESTRUCTW);
        state_ptr = create.lpCreateParams as *mut MessageDialogState;
        SetWindowLongPtrW(window, GWLP_USERDATA, state_ptr as isize);
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if state_ptr.is_null() {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    let state = &mut *state_ptr;
    match message {
        WM_CREATE => {
            state.ok_button = create_modal_dialog_button(window, "OK", CMD_IDOK, rect(366, 154, 466, 190));
            if let Some(button) = state.ok_button {
                let _ = SetFocus(Some(button));
            }
            LRESULT(0)
        }
        WM_DRAWITEM => {
            let item = &*(lparam.0 as *const DRAWITEMSTRUCT);
            if item.CtlID == CMD_IDOK {
                draw_styled_button(item, "OK", K_CARD_BACKGROUND, ButtonTone::Primary);
                return LRESULT(1);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let dc = BeginPaint(window, &mut paint);
            let client = paint_dialog_background(dc, window);
            let app = app();
            draw_text_line(dc, "NOTICE", rect(34, 30, client.right - 34, 48), app.card_title_font, K_DANGER_TEXT, ACTION_DEFAULT);
            draw_text_line(dc, "Could not complete action", rect(34, 50, client.right - 34, 78), app.heading_font, K_TEXT_PRIMARY, ACTION_DEFAULT);
            draw_text_line(dc, &state.message, rect(34, 84, client.right - 34, 144), app.body_font, K_TEXT_SECONDARY, ACTION_WRAP_LEFT_TOP);
            let _ = EndPaint(window, &paint);
            LRESULT(0)
        }
        WM_ERASEBKGND => LRESULT(1),
        WM_COMMAND => {
            let id = (wparam.0 & 0xFFFF) as u32;
            if id == CMD_IDOK || id == CMD_IDCANCEL {
                close_modal_dialog(window);
                return LRESULT(0);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_CLOSE => {
            close_modal_dialog(window);
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

pub fn show_error(message: &str) {
    unsafe {
        let app = app();
        let owner = match app.main_window {
            Some(main) if IsWindow(Some(main)).as_bool() && IsWindowVisible(main).as_bool() => Some(main),
            _ => None,
        };
        let message_w = wide(message);
        let title_w = wide("LumenWall");
        if owner.is_none() || app.body_font.is_none() || app.button_font.is_none() {
            let parent = app.main_window.or(app.control_window);
            MessageBoxW(parent, pcwstr(&message_w), pcwstr(&title_w), MB_OK | MB_ICONERROR);
            return;
        }
        let owner = owner.unwrap();
        let mut state = MessageDialogState {
            message: message.to_string(),
            ok_button: None,
        };
        let dialog = create_dark_modal_dialog(
            owner,
            w!("LumenWallMessageDialog"),
            Some(message_dialog_proc),
            "LumenWall",
            500,
            224,
            &mut state as *mut _ as *const c_void,
        );
        if let Some(dialog) = dialog {
            run_dark_modal_loop(owner, dialog, CMD_IDOK, CMD_IDOK, state.ok_button);
        } else {
            MessageBoxW(Some(owner), pcwstr(&message_w), pcwstr(&title_w), MB_OK | MB_ICONERROR);
        }
    }
}

// ---------------------------------------------------------------- text entry dialogs

struct RenameDialogState {
    old_path: String,
    initial_name: String,
    extension: String,
    result: String,
    error_message: String,
    accepted: bool,
    edit_focused: bool,
    input_brush: Option<HBRUSH>,
    input_frame: RECT,
    error_rect: RECT,
    cancel_button: Option<HWND>,
}

unsafe extern "system" fn rename_dialog_proc(window: HWND, message: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    let mut state_ptr = GetWindowLongPtrW(window, GWLP_USERDATA) as *mut RenameDialogState;
    if message == WM_NCCREATE {
        let create = &*(lparam.0 as *const CREATESTRUCTW);
        state_ptr = create.lpCreateParams as *mut RenameDialogState;
        SetWindowLongPtrW(window, GWLP_USERDATA, state_ptr as isize);
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if state_ptr.is_null() {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    let state = &mut *state_ptr;
    match message {
        WM_CREATE => {
            state.input_brush = Some(CreateSolidBrush(K_INPUT_BACKGROUND));
            let font = app().body_font.unwrap_or_else(|| HFONT(GetStockObject(DEFAULT_GUI_FONT).0));
            let initial_w = wide(&state.initial_name);
            let instance = app().instance;
            let edit = CreateWindowExW(
                WINDOW_EX_STYLE(0),
                w!("EDIT"),
                pcwstr(&initial_w),
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WINDOW_STYLE(ES_AUTOHSCROLL as u32),
                state.input_frame.left + 12,
                state.input_frame.top + 9,
                (state.input_frame.right - state.input_frame.left) - 24,
                20,
                Some(window),
                Some(HMENU(RENAME_EDIT_ID as usize as *mut c_void)),
                Some(instance),
                None,
            )
            .ok();
            if let Some(edit) = edit {
                SendMessageW(
                    edit,
                    WM_SETFONT,
                    Some(WPARAM(font.0 as usize)),
                    Some(LPARAM(1)),
                );
                SendMessageW(edit, EM_SETSEL, Some(WPARAM(0)), Some(LPARAM(-1)));
                let _ = SetFocus(Some(edit));
            }
            state.cancel_button = create_modal_dialog_button(window, "Cancel", CMD_IDCANCEL, rect(222, 166, 318, 202));
            create_modal_dialog_button(window, "Rename", CMD_IDOK, rect(330, 166, 426, 202));
            LRESULT(0)
        }
        WM_CTLCOLOREDIT => {
            let edit_dc = HDC(wparam.0 as *mut c_void);
            SetTextColor(edit_dc, K_TEXT_PRIMARY);
            SetBkColor(edit_dc, K_INPUT_BACKGROUND);
            LRESULT(state.input_brush.map_or(0, |brush| brush.0 as isize))
        }
        WM_DRAWITEM => {
            let item = &*(lparam.0 as *const DRAWITEMSTRUCT);
            if item.CtlID == CMD_IDOK {
                draw_styled_button(item, "Rename", K_CARD_BACKGROUND, ButtonTone::Primary);
                return LRESULT(1);
            }
            if item.CtlID == CMD_IDCANCEL {
                draw_styled_button(item, "Cancel", K_CARD_BACKGROUND, ButtonTone::Secondary);
                return LRESULT(1);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_LBUTTONDOWN => {
            let point = POINT {
                x: (lparam.0 & 0xFFFF) as i16 as i32,
                y: ((lparam.0 >> 16) & 0xFFFF) as i16 as i32,
            };
            if contains(&state.input_frame, point) {
                if let Ok(edit) = GetDlgItem(Some(window), RENAME_EDIT_ID as i32) {
                    let _ = SetFocus(Some(edit));
                }
            }
            LRESULT(0)
        }
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let dc = BeginPaint(window, &mut paint);
            let client = paint_dialog_background(dc, window);
            let app = app();
            draw_text_line(dc, "RENAME WALLPAPER", rect(34, 30, client.right - 34, 48), app.card_title_font, K_TEXT_SECONDARY, ACTION_DEFAULT);
            let subtitle = if state.extension.is_empty() {
                "Choose a new name for this wallpaper.".to_string()
            } else {
                format!("Enter a new name. The {} extension is kept.", state.extension)
            };
            draw_text_line(dc, &subtitle, rect(34, 52, client.right - 34, 76), app.body_font, K_TEXT_SECONDARY, ACTION_DEFAULT);
            let input_border = if !state.error_message.is_empty() {
                K_DANGER
            } else if state.edit_focused {
                K_ACCENT
            } else {
                K_CARD_BORDER
            };
            draw_rounded_panel(dc, &state.input_frame, K_INPUT_BACKGROUND, input_border, 9);
            if !state.error_message.is_empty() {
                draw_text_line(dc, &state.error_message, state.error_rect, app.small_font, K_DANGER_TEXT, ACTION_DEFAULT);
            }
            let _ = EndPaint(window, &paint);
            LRESULT(0)
        }
        WM_ERASEBKGND => LRESULT(1),
        WM_COMMAND => {
            let id = (wparam.0 & 0xFFFF) as u32;
            let notification = ((wparam.0 >> 16) & 0xFFFF) as u32;
            if id == RENAME_EDIT_ID {
                if notification == EN_SETFOCUS as u32 || notification == EN_KILLFOCUS as u32 {
                    state.edit_focused = notification == EN_SETFOCUS as u32;
                    let _ = InvalidateRect(Some(window), Some(&state.input_frame), false);
                    return LRESULT(0);
                }
                if notification == EN_CHANGE as u32 && !state.error_message.is_empty() {
                    state.error_message.clear();
                    let _ = InvalidateRect(Some(window), Some(&state.input_frame), false);
                    let _ = InvalidateRect(Some(window), Some(&state.error_rect), false);
                    return LRESULT(0);
                }
            }
            if id == CMD_IDOK {
                let edit = GetDlgItem(Some(window), RENAME_EDIT_ID as i32).ok();
                let text = edit.map_or(String::new(), |edit| read_control_text(edit));
                let mut candidate = trim_whitespace(&text).to_string();
                if !state.extension.is_empty() && candidate.len() > state.extension.len() {
                    let tail = &candidate[candidate.len() - state.extension.len()..];
                    if ieq(tail, &state.extension) {
                        candidate = trim_whitespace(&candidate[..candidate.len() - state.extension.len()]).to_string();
                    }
                }
                if let Err(error) = is_valid_library_name_input(&candidate) {
                    state.error_message = error;
                    invalidate_rename_error(window, state, edit);
                    return LRESULT(0);
                }
                let directory = crate::util::directory_from_path(&state.old_path);
                let destination = format!("{}\\{}{}", directory, candidate, state.extension);
                if !ieq(&destination, &state.old_path) {
                    let dest_w = wide(&destination);
                    if GetFileAttributesW(pcwstr(&dest_w)) != INVALID_FILE_ATTRIBUTES {
                        state.error_message = format!(
                            "A wallpaper named \"{}{}\" already exists.",
                            candidate, state.extension
                        );
                        invalidate_rename_error(window, state, edit);
                        return LRESULT(0);
                    }
                }
                state.result = candidate;
                state.accepted = true;
                close_modal_dialog(window);
                return LRESULT(0);
            }
            if id == CMD_IDCANCEL {
                close_modal_dialog(window);
                return LRESULT(0);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_CLOSE => {
            close_modal_dialog(window);
            LRESULT(0)
        }
        WM_DESTROY => {
            delete_brush(state.input_brush.take());
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

unsafe fn invalidate_rename_error(window: HWND, state: &RenameDialogState, edit: Option<HWND>) {
    let _ = InvalidateRect(Some(window), Some(&state.input_frame), false);
    let _ = InvalidateRect(Some(window), Some(&state.error_rect), false);
    if let Some(edit) = edit {
        let _ = SetFocus(Some(edit));
        SendMessageW(edit, EM_SETSEL, Some(WPARAM(0)), Some(LPARAM(-1)));
    }
}

pub fn prompt_for_rename(owner: HWND, old_path: &str, initial_name: &str, extension: &str) -> Option<String> {
    unsafe {
        let mut state = RenameDialogState {
            old_path: old_path.to_string(),
            initial_name: initial_name.to_string(),
            extension: extension.to_string(),
            result: String::new(),
            error_message: String::new(),
            accepted: false,
            edit_focused: true,
            input_brush: None,
            input_frame: rect(34, 88, 426, 126),
            error_rect: rect(34, 132, 426, 154),
            cancel_button: None,
        };
        let dialog = create_dark_modal_dialog(
            owner,
            w!("LumenWallRenameDialog"),
            Some(rename_dialog_proc),
            "Rename wallpaper",
            460,
            238,
            &mut state as *mut _ as *const c_void,
        )?;
        run_dark_modal_loop(owner, dialog, CMD_IDOK, CMD_IDCANCEL, state.cancel_button);
        if state.accepted {
            Some(state.result.clone())
        } else {
            None
        }
    }
}

struct PlaylistNameDialogState {
    heading: String,
    subtitle: String,
    confirm_label: String,
    initial_name: String,
    taken_names: Vec<String>,
    result: String,
    error_message: String,
    accepted: bool,
    edit_focused: bool,
    input_brush: Option<HBRUSH>,
    input_frame: RECT,
    error_rect: RECT,
    cancel_button: Option<HWND>,
}

unsafe extern "system" fn playlist_name_dialog_proc(window: HWND, message: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    let mut state_ptr = GetWindowLongPtrW(window, GWLP_USERDATA) as *mut PlaylistNameDialogState;
    if message == WM_NCCREATE {
        let create = &*(lparam.0 as *const CREATESTRUCTW);
        state_ptr = create.lpCreateParams as *mut PlaylistNameDialogState;
        SetWindowLongPtrW(window, GWLP_USERDATA, state_ptr as isize);
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if state_ptr.is_null() {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    let state = &mut *state_ptr;
    match message {
        WM_CREATE => {
            state.input_brush = Some(CreateSolidBrush(K_INPUT_BACKGROUND));
            let font = app().body_font.unwrap_or_else(|| HFONT(GetStockObject(DEFAULT_GUI_FONT).0));
            let initial_w = wide(&state.initial_name);
            let instance = app().instance;
            let edit = CreateWindowExW(
                WINDOW_EX_STYLE(0),
                w!("EDIT"),
                pcwstr(&initial_w),
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WINDOW_STYLE(ES_AUTOHSCROLL as u32),
                state.input_frame.left + 12,
                state.input_frame.top + 9,
                (state.input_frame.right - state.input_frame.left) - 24,
                20,
                Some(window),
                Some(HMENU(PLAYLIST_NAME_EDIT_ID as usize as *mut c_void)),
                Some(instance),
                None,
            )
            .ok();
            if let Some(edit) = edit {
                SendMessageW(
                    edit,
                    WM_SETFONT,
                    Some(WPARAM(font.0 as usize)),
                    Some(LPARAM(1)),
                );
                SendMessageW(edit, EM_SETSEL, Some(WPARAM(0)), Some(LPARAM(-1)));
                let _ = SetFocus(Some(edit));
            }
            state.cancel_button = create_modal_dialog_button(window, "Cancel", CMD_IDCANCEL, rect(222, 166, 318, 202));
            create_modal_dialog_button(window, &state.confirm_label, CMD_IDOK, rect(330, 166, 426, 202));
            LRESULT(0)
        }
        WM_CTLCOLOREDIT => {
            let edit_dc = HDC(wparam.0 as *mut c_void);
            SetTextColor(edit_dc, K_TEXT_PRIMARY);
            SetBkColor(edit_dc, K_INPUT_BACKGROUND);
            LRESULT(state.input_brush.map_or(0, |brush| brush.0 as isize))
        }
        WM_DRAWITEM => {
            let item = &*(lparam.0 as *const DRAWITEMSTRUCT);
            if item.CtlID == CMD_IDOK {
                draw_styled_button(item, &state.confirm_label, K_CARD_BACKGROUND, ButtonTone::Primary);
                return LRESULT(1);
            }
            if item.CtlID == CMD_IDCANCEL {
                draw_styled_button(item, "Cancel", K_CARD_BACKGROUND, ButtonTone::Secondary);
                return LRESULT(1);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_LBUTTONDOWN => {
            let point = POINT {
                x: (lparam.0 & 0xFFFF) as i16 as i32,
                y: ((lparam.0 >> 16) & 0xFFFF) as i16 as i32,
            };
            if contains(&state.input_frame, point) {
                if let Ok(edit) = GetDlgItem(Some(window), PLAYLIST_NAME_EDIT_ID as i32) {
                    let _ = SetFocus(Some(edit));
                }
            }
            LRESULT(0)
        }
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let dc = BeginPaint(window, &mut paint);
            let client = paint_dialog_background(dc, window);
            let app = app();
            draw_text_line(dc, &state.heading, rect(34, 30, client.right - 34, 48), app.card_title_font, K_TEXT_SECONDARY, ACTION_DEFAULT);
            draw_text_line(dc, &state.subtitle, rect(34, 52, client.right - 34, 76), app.body_font, K_TEXT_SECONDARY, ACTION_DEFAULT);
            let input_border = if !state.error_message.is_empty() {
                K_DANGER
            } else if state.edit_focused {
                K_ACCENT
            } else {
                K_CARD_BORDER
            };
            draw_rounded_panel(dc, &state.input_frame, K_INPUT_BACKGROUND, input_border, 9);
            if !state.error_message.is_empty() {
                draw_text_line(dc, &state.error_message, state.error_rect, app.small_font, K_DANGER_TEXT, ACTION_DEFAULT);
            }
            let _ = EndPaint(window, &paint);
            LRESULT(0)
        }
        WM_ERASEBKGND => LRESULT(1),
        WM_COMMAND => {
            let id = (wparam.0 & 0xFFFF) as u32;
            let notification = ((wparam.0 >> 16) & 0xFFFF) as u32;
            if id == PLAYLIST_NAME_EDIT_ID {
                if notification == EN_SETFOCUS as u32 || notification == EN_KILLFOCUS as u32 {
                    state.edit_focused = notification == EN_SETFOCUS as u32;
                    let _ = InvalidateRect(Some(window), Some(&state.input_frame), false);
                    return LRESULT(0);
                }
                if notification == EN_CHANGE as u32 && !state.error_message.is_empty() {
                    state.error_message.clear();
                    let _ = InvalidateRect(Some(window), Some(&state.input_frame), false);
                    let _ = InvalidateRect(Some(window), Some(&state.error_rect), false);
                    return LRESULT(0);
                }
            }
            if id == CMD_IDOK {
                let edit = GetDlgItem(Some(window), PLAYLIST_NAME_EDIT_ID as i32).ok();
                let text = edit.map_or(String::new(), |edit| read_control_text(edit));
                let candidate = trim_whitespace(&text).to_string();
                if let Err(error) = is_valid_playlist_name_input(&candidate) {
                    state.error_message = error;
                } else {
                    for taken in &state.taken_names {
                        if ieq(taken, &candidate) {
                            state.error_message = format!("A playlist named \"{}\" already exists.", candidate);
                            break;
                        }
                    }
                }
                if !state.error_message.is_empty() {
                    let _ = InvalidateRect(Some(window), Some(&state.input_frame), false);
                    let _ = InvalidateRect(Some(window), Some(&state.error_rect), false);
                    if let Some(edit) = edit {
                        let _ = SetFocus(Some(edit));
                        SendMessageW(edit, EM_SETSEL, Some(WPARAM(0)), Some(LPARAM(-1)));
                    }
                    return LRESULT(0);
                }
                state.result = candidate;
                state.accepted = true;
                close_modal_dialog(window);
                return LRESULT(0);
            }
            if id == CMD_IDCANCEL {
                close_modal_dialog(window);
                return LRESULT(0);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_CLOSE => {
            close_modal_dialog(window);
            LRESULT(0)
        }
        WM_DESTROY => {
            delete_brush(state.input_brush.take());
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

pub fn prompt_for_playlist_name(
    owner: HWND,
    dialog_title: &str,
    heading: &str,
    subtitle: &str,
    confirm_label: &str,
    initial_name: &str,
    taken_names: &[String],
) -> Option<String> {
    unsafe {
        let mut state = PlaylistNameDialogState {
            heading: heading.to_string(),
            subtitle: subtitle.to_string(),
            confirm_label: confirm_label.to_string(),
            initial_name: initial_name.to_string(),
            taken_names: taken_names.to_vec(),
            result: String::new(),
            error_message: String::new(),
            accepted: false,
            edit_focused: true,
            input_brush: None,
            input_frame: rect(34, 88, 426, 126),
            error_rect: rect(34, 132, 426, 154),
            cancel_button: None,
        };
        let dialog = create_dark_modal_dialog(
            owner,
            w!("LumenWallPlaylistNameDialog"),
            Some(playlist_name_dialog_proc),
            dialog_title,
            460,
            238,
            &mut state as *mut _ as *const c_void,
        )?;
        run_dark_modal_loop(owner, dialog, CMD_IDOK, CMD_IDCANCEL, state.cancel_button);
        if state.accepted {
            Some(state.result.clone())
        } else {
            None
        }
    }
}

// ---------------------------------------------------------------- confirm dialogs

struct ConfirmDialogState {
    heading: String,
    message: String,
    warning: String,
    confirm_label: String,
    confirmed: bool,
    cancel_button: Option<HWND>,
}

unsafe extern "system" fn confirm_dialog_proc(window: HWND, message: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    let mut state_ptr = GetWindowLongPtrW(window, GWLP_USERDATA) as *mut ConfirmDialogState;
    if message == WM_NCCREATE {
        let create = &*(lparam.0 as *const CREATESTRUCTW);
        state_ptr = create.lpCreateParams as *mut ConfirmDialogState;
        SetWindowLongPtrW(window, GWLP_USERDATA, state_ptr as isize);
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if state_ptr.is_null() {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    let state = &mut *state_ptr;
    match message {
        WM_CREATE => {
            state.cancel_button = create_modal_dialog_button(window, "Cancel", CMD_IDCANCEL, rect(274, 196, 374, 232));
            create_modal_dialog_button(window, &state.confirm_label, CMD_IDYES, rect(386, 196, 486, 232));
            if let Some(button) = state.cancel_button {
                let _ = SetFocus(Some(button));
            }
            LRESULT(0)
        }
        WM_DRAWITEM => {
            let item = &*(lparam.0 as *const DRAWITEMSTRUCT);
            if item.CtlID == CMD_IDYES {
                draw_styled_button(item, &state.confirm_label, K_CARD_BACKGROUND, ButtonTone::Danger);
                return LRESULT(1);
            }
            if item.CtlID == CMD_IDCANCEL {
                draw_styled_button(item, "Cancel", K_CARD_BACKGROUND, ButtonTone::Secondary);
                return LRESULT(1);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let dc = BeginPaint(window, &mut paint);
            let client = paint_dialog_background(dc, window);
            let app = app();
            draw_text_line(dc, &state.heading, rect(34, 30, client.right - 34, 50), app.card_title_font, K_DANGER_TEXT, ACTION_DEFAULT);
            draw_text_line(dc, &state.message, rect(34, 60, client.right - 34, 136), app.body_font, K_TEXT_PRIMARY, ACTION_WRAP_LEFT_TOP);
            if !state.warning.is_empty() {
                draw_text_line(dc, &state.warning, rect(34, 156, client.right - 34, 188), app.small_font, K_WARNING_TEXT, ACTION_DEFAULT);
            }
            let _ = EndPaint(window, &paint);
            LRESULT(0)
        }
        WM_ERASEBKGND => LRESULT(1),
        WM_COMMAND => {
            let id = (wparam.0 & 0xFFFF) as u32;
            if id == CMD_IDYES {
                state.confirmed = true;
                close_modal_dialog(window);
                return LRESULT(0);
            }
            if id == CMD_IDCANCEL || id == 7 {
                close_modal_dialog(window);
                return LRESULT(0);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_CLOSE => {
            close_modal_dialog(window);
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

pub fn confirm_dark_dialog(
    owner: HWND,
    dialog_title: &str,
    heading: &str,
    message: &str,
    warning: &str,
    confirm_label: &str,
) -> bool {
    unsafe {
        let mut state = ConfirmDialogState {
            heading: heading.to_string(),
            message: message.to_string(),
            warning: warning.to_string(),
            confirm_label: confirm_label.to_string(),
            confirmed: false,
            cancel_button: None,
        };
        let Some(dialog) = create_dark_modal_dialog(
            owner,
            w!("LumenWallConfirmDialog"),
            Some(confirm_dialog_proc),
            dialog_title,
            520,
            264,
            &mut state as *mut _ as *const c_void,
        ) else {
            return false;
        };
        run_dark_modal_loop(owner, dialog, CMD_IDYES, CMD_IDCANCEL, state.cancel_button);
        state.confirmed
    }
}

struct DeleteDialogState {
    name: String,
    thumbnail: Option<HBITMAP>,
    is_video: bool,
    is_current: bool,
    confirmed: bool,
    cancel_button: Option<HWND>,
}

unsafe extern "system" fn delete_dialog_proc(window: HWND, message: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    let mut state_ptr = GetWindowLongPtrW(window, GWLP_USERDATA) as *mut DeleteDialogState;
    if message == WM_NCCREATE {
        let create = &*(lparam.0 as *const CREATESTRUCTW);
        state_ptr = create.lpCreateParams as *mut DeleteDialogState;
        SetWindowLongPtrW(window, GWLP_USERDATA, state_ptr as isize);
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if state_ptr.is_null() {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    let state = &mut *state_ptr;
    match message {
        WM_CREATE => {
            state.cancel_button = create_modal_dialog_button(window, "Cancel", CMD_IDCANCEL, rect(274, 196, 374, 232));
            create_modal_dialog_button(window, "Delete", CMD_IDYES, rect(386, 196, 486, 232));
            if let Some(button) = state.cancel_button {
                let _ = SetFocus(Some(button));
            }
            LRESULT(0)
        }
        WM_DRAWITEM => {
            let item = &*(lparam.0 as *const DRAWITEMSTRUCT);
            if item.CtlID == CMD_IDYES {
                draw_styled_button(item, "Delete", K_CARD_BACKGROUND, ButtonTone::Danger);
                return LRESULT(1);
            }
            if item.CtlID == CMD_IDCANCEL {
                draw_styled_button(item, "Cancel", K_CARD_BACKGROUND, ButtonTone::Secondary);
                return LRESULT(1);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let dc = BeginPaint(window, &mut paint);
            let client = paint_dialog_background(dc, window);
            let app = app();
            draw_text_line(dc, "DELETE WALLPAPER", rect(34, 30, client.right - 34, 48), app.card_title_font, K_DANGER_TEXT, ACTION_DEFAULT);
            draw_text_line(dc, "Remove this wallpaper?", rect(34, 50, client.right - 34, 80), app.heading_font, K_TEXT_PRIMARY, ACTION_DEFAULT);
            let item_strip = rect(34, 90, client.right - 34, 164);
            draw_rounded_panel(dc, &item_strip, K_INPUT_BACKGROUND, K_CARD_BORDER, 10);
            let thumb_rect = rect(item_strip.left + 10, item_strip.top + 10, item_strip.left + 106, item_strip.bottom - 10);
            fill_solid_rect(dc, &thumb_rect, K_SIDEBAR_BACKGROUND);
            if state.thumbnail.is_some() {
                let saved = SaveDC(dc);
                if saved != 0 {
                    let _ = IntersectClipRect(dc, thumb_rect.left, thumb_rect.top, thumb_rect.right, thumb_rect.bottom);
                    draw_bitmap_cover(dc, state.thumbnail, &thumb_rect);
                    let _ = RestoreDC(dc, saved);
                }
            } else {
                draw_text_line(
                    dc,
                    if state.is_video { "VIDEO" } else { "IMAGE" },
                    thumb_rect,
                    app.small_font,
                    K_TEXT_SECONDARY,
                    ACTION_CENTER,
                );
            }
            draw_text_line(
                dc,
                &state.name,
                rect(thumb_rect.right + 14, item_strip.top + 14, item_strip.right - 14, item_strip.top + 38),
                app.body_font,
                K_TEXT_PRIMARY,
                ACTION_DEFAULT,
            );
            draw_text_line(
                dc,
                "Permanently deletes the file from your library.",
                rect(thumb_rect.right + 14, item_strip.top + 39, item_strip.right - 14, item_strip.top + 59),
                app.small_font,
                K_TEXT_SECONDARY,
                ACTION_DEFAULT,
            );
            if state.is_current {
                draw_text_line(
                    dc,
                    "Currently active \u{2014} deleting it will clear your desktop wallpaper.",
                    rect(34, 170, client.right - 34, 190),
                    app.small_font,
                    K_WARNING_TEXT,
                    ACTION_DEFAULT,
                );
            } else {
                draw_text_line(
                    dc,
                    "This action cannot be undone.",
                    rect(34, 170, client.right - 34, 190),
                    app.small_font,
                    K_TEXT_SECONDARY,
                    ACTION_DEFAULT,
                );
            }
            let _ = EndPaint(window, &paint);
            LRESULT(0)
        }
        WM_ERASEBKGND => LRESULT(1),
        WM_COMMAND => {
            let id = (wparam.0 & 0xFFFF) as u32;
            if id == CMD_IDYES {
                state.confirmed = true;
                close_modal_dialog(window);
                return LRESULT(0);
            }
            if id == CMD_IDCANCEL {
                close_modal_dialog(window);
                return LRESULT(0);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_CLOSE => {
            close_modal_dialog(window);
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

pub fn confirm_delete_wallpaper(owner: HWND, item: &LibraryItem, is_current: bool) -> bool {
    unsafe {
        let mut state = DeleteDialogState {
            name: item.name.clone(),
            thumbnail: item.thumbnail,
            is_video: item.is_video,
            is_current,
            confirmed: false,
            cancel_button: None,
        };
        let Some(dialog) = create_dark_modal_dialog(
            owner,
            w!("LumenWallDeleteDialog"),
            Some(delete_dialog_proc),
            "Delete wallpaper",
            520,
            264,
            &mut state as *mut _ as *const c_void,
        ) else {
            return false;
        };
        run_dark_modal_loop(owner, dialog, CMD_IDYES, CMD_IDCANCEL, state.cancel_button);
        state.confirmed
    }
}

// ---------------------------------------------------------------- add wallpapers dialog

struct AddWallpapersDialogState {
    library: *const LibraryItem,
    library_len: usize,
    playlist_name: String,
    selected: Vec<bool>,
    existing: Vec<bool>,
    added_indices: Vec<usize>,
    error_message: String,
    scroll: i32,
    max_scroll: i32,
    cancel_button: Option<HWND>,
}

unsafe fn update_add_wallpapers_scroll(state: &mut AddWallpapersDialogState, client: &RECT) {
    let layout = get_add_wallpapers_layout(client);
    let count = if state.library.is_null() {
        0
    } else {
        state.library_len
    };
    state.max_scroll = get_add_wallpapers_max_scroll(&layout, count);
    state.scroll = state.scroll.clamp(0, state.max_scroll);
}

unsafe extern "system" fn add_wallpapers_dialog_proc(window: HWND, message: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    let mut state_ptr = GetWindowLongPtrW(window, GWLP_USERDATA) as *mut AddWallpapersDialogState;
    if message == WM_NCCREATE {
        let create = &*(lparam.0 as *const CREATESTRUCTW);
        state_ptr = create.lpCreateParams as *mut AddWallpapersDialogState;
        SetWindowLongPtrW(window, GWLP_USERDATA, state_ptr as isize);
        return DefWindowProcW(window, message, wparam, lparam);
    }
    if state_ptr.is_null() {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    let state = &mut *state_ptr;
    match message {
        WM_CREATE => {
            state.cancel_button = create_modal_dialog_button(window, "Cancel", CMD_IDCANCEL, rect(486, 498, 602, 534));
            create_modal_dialog_button(window, "Add selected", CMD_IDOK, rect(614, 498, 726, 534));
            LRESULT(0)
        }
        WM_DRAWITEM => {
            let item = &*(lparam.0 as *const DRAWITEMSTRUCT);
            if item.CtlID == CMD_IDOK {
                draw_styled_button(item, "Add selected", K_CARD_BACKGROUND, ButtonTone::Primary);
                return LRESULT(1);
            }
            if item.CtlID == CMD_IDCANCEL {
                draw_styled_button(item, "Cancel", K_CARD_BACKGROUND, ButtonTone::Secondary);
                return LRESULT(1);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_LBUTTONDOWN => {
            if state.library.is_null() {
                return LRESULT(0);
            }
            let mut client = RECT::default();
            let _ = GetClientRect(window, &mut client);
            update_add_wallpapers_scroll(state, &client);
            let layout = get_add_wallpapers_layout(&client);
            let point = POINT {
                x: (lparam.0 & 0xFFFF) as i16 as i32,
                y: ((lparam.0 >> 16) & 0xFFFF) as i16 as i32,
            };
            if !contains(&layout.grid, point) {
                return LRESULT(0);
            }
            let library = std::slice::from_raw_parts(state.library, state.library_len);
            for index in 0..library.len() {
                let tile = get_add_wallpaper_tile_rect(&layout, state.scroll, index);
                if !contains(&tile, point) {
                    continue;
                }
                if !state.existing[index] {
                    state.selected[index] = !state.selected[index];
                    if !state.error_message.is_empty() {
                        state.error_message.clear();
                    }
                    let _ = InvalidateRect(Some(window), None, false);
                }
                break;
            }
            LRESULT(0)
        }
        WM_MOUSEWHEEL => {
            let mut client = RECT::default();
            let _ = GetClientRect(window, &mut client);
            let delta = ((wparam.0 >> 16) & 0xFFFF) as i16 as i32;
            let steps = if delta == 0 { 0 } else if delta > 0 { 1 } else { -1 };
            state.scroll -= steps * 84;
            update_add_wallpapers_scroll(state, &client);
            let _ = InvalidateRect(Some(window), None, false);
            LRESULT(0)
        }
        WM_PAINT => {
            let mut paint = PAINTSTRUCT::default();
            let dc = BeginPaint(window, &mut paint);
            let client = paint_dialog_background(dc, window);
            let app = app();
            draw_text_line(dc, "ADD WALLPAPERS", rect(34, 30, client.right - 34, 48), app.card_title_font, K_TEXT_SECONDARY, ACTION_DEFAULT);
            draw_text_line(
                dc,
                &format!("Select wallpapers from your library to add to \"{}\".", state.playlist_name),
                rect(34, 52, client.right - 34, 74),
                app.body_font,
                K_TEXT_SECONDARY,
                ACTION_DEFAULT,
            );
            draw_text_line(
                dc,
                "Wallpapers already in the playlist are skipped.",
                rect(34, 74, client.right - 34, 94),
                app.small_font,
                K_TEXT_SECONDARY,
                ACTION_DEFAULT,
            );

            update_add_wallpapers_scroll(state, &client);
            let layout = get_add_wallpapers_layout(&client);
            let library: &[LibraryItem] = if state.library.is_null() {
                &[]
            } else {
                std::slice::from_raw_parts(state.library, state.library_len)
            };
            if library.is_empty() {
                draw_text_line(
                    dc,
                    "Your library is empty. Choose a wallpaper from Overview first.",
                    layout.grid,
                    app.body_font,
                    K_TEXT_SECONDARY,
                    DRAW_TEXT_FORMAT(DT_CENTER.0 | DT_VCENTER.0 | DT_WORDBREAK.0),
                );
            } else {
                let saved = SaveDC(dc);
                if saved != 0 {
                    let _ = IntersectClipRect(dc, layout.grid.left, layout.grid.top, layout.grid.right, layout.grid.bottom);
                    for (index, item) in library.iter().enumerate() {
                        let tile = get_add_wallpaper_tile_rect(&layout, state.scroll, index);
                        if tile.bottom < layout.grid.top || tile.top > layout.grid.bottom {
                            continue;
                        }
                        let selected = state.selected[index] && !state.existing[index];
                        let existing = state.existing[index];
                        let border = if selected { K_ACCENT } else { K_CARD_BORDER };
                        draw_rounded_panel(
                            dc,
                            &tile,
                            if selected { rgb(35, 45, 63) } else { rgb(24, 28, 35) },
                            border,
                            10,
                        );
                        let thumb = rect(tile.left + 8, tile.top + 8, tile.right - 8, tile.top + 8 + layout.thumb_height);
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
                                ACTION_CENTER,
                            );
                        }
                        if existing {
                            draw_rounded_panel(dc, &thumb, rgb(20, 23, 29), K_CARD_BORDER, 8);
                        }
                        let badge = rect(thumb.left + 6, thumb.top + 6, thumb.left + 72, thumb.top + 24);
                        draw_rounded_panel(
                            dc,
                            &badge,
                            K_WINDOW_BACKGROUND,
                            if selected { K_ACCENT } else { K_CARD_BORDER },
                            7,
                        );
                        let badge_text = if existing {
                            "ADDED"
                        } else if selected {
                            "SELECTED"
                        } else if item.is_video {
                            "VIDEO"
                        } else {
                            "IMAGE"
                        };
                        draw_text_line(
                            dc,
                            badge_text,
                            badge,
                            app.small_font,
                            if selected { rgb(255, 255, 255) } else { K_TEXT_SECONDARY },
                            ACTION_CENTER,
                        );
                        draw_text_line(
                            dc,
                            &item.name,
                            rect(tile.left + 10, thumb.bottom + 4, tile.right - 10, tile.bottom - 4),
                            app.body_font,
                            if existing { K_TEXT_SECONDARY } else { K_TEXT_PRIMARY },
                            ACTION_DEFAULT,
                        );
                    }
                    let _ = RestoreDC(dc, saved);
                }

                let track_height = layout.grid.bottom - layout.grid.top;
                if state.max_scroll > 0 && track_height > 0 {
                    let thumb_height = (track_height * track_height / (track_height + state.max_scroll)).max(28);
                    let thumb_top = layout.grid.top
                        + (track_height - thumb_height) * state.scroll.min(state.max_scroll) / state.max_scroll;
                    let track = rect(layout.grid.right + 8, layout.grid.top, layout.grid.right + 12, layout.grid.bottom);
                    let thumb = rect(track.left, thumb_top, track.right, thumb_top + thumb_height);
                    fill_solid_rect(dc, &track, rgb(31, 35, 44));
                    fill_solid_rect(dc, &thumb, rgb(78, 91, 114));
                }
            }

            let selected_count = state
                .selected
                .iter()
                .zip(state.existing.iter())
                .filter(|(selected, existing)| **selected && !**existing)
                .count();
            let footer = if !state.error_message.is_empty() {
                state.error_message.clone()
            } else if selected_count == 0 {
                "Click a wallpaper to select it.".to_string()
            } else if selected_count == 1 {
                "1 wallpaper selected".to_string()
            } else {
                format!("{} wallpapers selected", selected_count)
            };
            draw_text_line(
                dc,
                &footer,
                rect(34, 504, 474, 530),
                app.small_font,
                if state.error_message.is_empty() { K_TEXT_SECONDARY } else { K_DANGER_TEXT },
                ACTION_DEFAULT,
            );
            let _ = EndPaint(window, &paint);
            LRESULT(0)
        }
        WM_ERASEBKGND => LRESULT(1),
        WM_COMMAND => {
            let id = (wparam.0 & 0xFFFF) as u32;
            if id == CMD_IDOK {
                state.added_indices.clear();
                for index in 0..state.selected.len() {
                    if state.selected[index] && !state.existing[index] {
                        state.added_indices.push(index);
                    }
                }
                if state.added_indices.is_empty() {
                    state.error_message = "Select at least one wallpaper to add.".into();
                    let _ = InvalidateRect(Some(window), None, false);
                    return LRESULT(0);
                }
                close_modal_dialog(window);
                return LRESULT(0);
            }
            if id == CMD_IDCANCEL {
                close_modal_dialog(window);
                return LRESULT(0);
            }
            DefWindowProcW(window, message, wparam, lparam)
        }
        WM_CLOSE => {
            close_modal_dialog(window);
            LRESULT(0)
        }
        _ => DefWindowProcW(window, message, wparam, lparam),
    }
}

pub fn prompt_add_wallpapers(
    owner: HWND,
    playlist_name: &str,
    library: &[LibraryItem],
    existing_items: &[String],
) -> Option<Vec<String>> {
    unsafe {
        let selected = vec![false; library.len()];
        let mut existing = vec![false; library.len()];
        for (index, item) in library.iter().enumerate() {
            for existing_item in existing_items {
                if ieq(existing_item, &item.path) {
                    existing[index] = true;
                    break;
                }
            }
        }
        let mut state = AddWallpapersDialogState {
            library: library.as_ptr(),
            library_len: library.len(),
            playlist_name: playlist_name.to_string(),
            selected,
            existing,
            added_indices: Vec::new(),
            error_message: String::new(),
            scroll: 0,
            max_scroll: 0,
            cancel_button: None,
        };
        let dialog = create_dark_modal_dialog(
            owner,
            w!("LumenWallAddWallpapersDialog"),
            Some(add_wallpapers_dialog_proc),
            "Add wallpapers",
            760,
            560,
            &mut state as *mut _ as *const c_void,
        )?;
        run_dark_modal_loop(owner, dialog, CMD_IDOK, CMD_IDCANCEL, state.cancel_button);
        let added: Vec<String> = state
            .added_indices
            .iter()
            .filter_map(|index| library.get(*index).map(|item| item.path.clone()))
            .collect();
        Some(added)
    }
}
