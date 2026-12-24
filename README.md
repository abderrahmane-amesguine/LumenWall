<p align="center">
  <img src="assets/branding/github-readme-hero-banner.jpeg" alt="LumenWall - lightweight GPU-accelerated desktop wallpapers" width="100%">
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/branding/lumenwall-logo-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="assets/branding/lumenwall-logo-light.png">
    <img src="assets/branding/lumenwall-logo-light.png" alt="LumenWall" width="240">
  </picture>
</p>

# LumenWall

**LumenWall** is a native Windows desktop wallpaper application built with C++20, Win32, Direct3D 11, Windows Imaging Component (WIC) and Media Foundation. It renders images and video directly behind the desktop icons without browsers, Electron, .NET or other third-party runtimes.

## Current release: 0.4.0 (Phase 3)

### Implemented

- Native Windows 10/11 x64 executable (MSVC / C++20).
- Native dark dashboard with **Overview**, **Library**, **Playlist** and **Settings** views, branded header, status pill, preview thumbnail and custom application/tray icons.
- **Still-image and animated GIF wallpapers** decoded through WIC (PNG, JPEG, BMP, GIF, TIFF and WebP when the Windows codec is installed). Multi-frame GIFs are composited and played back at their per-frame delays on the shared render timer, with a bounded frame count and memory budget.
- **Video wallpapers** using Media Foundation hardware decoding on the shared Direct3D 11 device:
  - Dedicated decode worker thread; the UI thread never blocks on frame reads.
  - Native NV12 GPU textures and a GPU-to-GPU frame ring; no CPU pixel copies and no RGB32 fallback for normal playback.
  - Pixel-shader NV12 to RGB conversion with BT.709 / BT.601 / BT.2020 matrix, limited/full range and PQ / HLG transfer metadata.
  - QPC-paced 8 ms playback timer with read-ahead, seamless looping and low memory usage.
  - **Audio playback** through WASAPI shared-mode rendering (decoded audio is resampled to the output mix format). **Audio: On / Muted** toggle in **Settings**, persisted under `[Playback] Muted` in `settings.ini`.
  - Automatic pause and resume when a fullscreen game or application is in the foreground.
- **HDR output**: HDR10 monitors receive a 10-bit scRGB (`R16G16B16A16_FLOAT`) flip-model swap chain in `DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709` with paper-white scaling; SDR monitors keep `B8G8R8A8_UNORM` and HDR video is tone-mapped down to SDR. HDR state is re-queried on display changes and surface sync.
- **Multi-monitor support**: LumenWall creates one wallpaper surface per connected monitor under the desktop `WorkerW`, mirrors the same image or video across all displays, and re-syncs surfaces when monitors are added, removed or rearranged.
- **Fill** (crop to cover) and **Fit** (preserve aspect with black bars) wallpaper modes, saved between sessions.
- **Wallpaper library**: imported wallpapers are copied to `%LOCALAPPDATA%\LumenWall\Library`, shown with Windows Shell thumbnails, and can be applied with one click. Each tile has a **Rename** action and an **X** delete button; deleting asks for confirmation before permanently removing the file.
- **Playlists**: create, rename and delete named playlists; add library wallpapers through a thumbnail picker that marks already-added items; reorder items **Up**/**Down**; remove items with **X**; click an item to apply it; choose the active rotation playlist with **Use for rotation**; and advance manually with **Next**. Missing playlist files are marked `(missing)` and skipped by rotation.
- **Automatic rotation and schedule**: automatic rotation on interval presets (1, 5, 10, 15, 30, 60, 120, 240, 360, 720 and 1440 minutes), optional **Shuffle**, and a schedule with start/end times, per-day Mon–Sun toggles, overnight windows (`Start` later than `End`) and all-day windows (`Start` equal to `End`). Rotation runs only inside the active schedule window, triggers an immediate rotation when the window opens, and pauses outside it.
- **Library/playlist synchronization**: renaming a library wallpaper updates its path in every playlist that references it, and deleting a library wallpaper removes it from every playlist. Deleting a playlist never deletes library files.
- **Launch with Windows** toggle backed by the current user's `Run` registry key.
- **Installer and auto-update**:
  - Per-user Inno Setup installer ([LumenWall.iss](installer/LumenWall.iss)) plus zero-dependency PowerShell install/uninstall scripts ([install.ps1](installer/install.ps1) / [uninstall.ps1](installer/uninstall.ps1)) with Start Menu, optional Desktop shortcut, optional Startup registration, and Windows Apps & Features integration.
  - Native WinHTTP + CNG SHA-256 auto-updater checking GitHub Releases, with **Check for updates**, one-click install/restart, **Auto-check updates** toggle in **Settings**, and **Check for updates...** in the tray menu.
- Closing the dashboard hides LumenWall to the system tray while the wallpaper stays active.
- Tray menu: **Open LumenWall**, **Choose wallpaper...**, **Open library**, **Open settings folder**, **Check for updates...**, **Exit LumenWall**; double-clicking the tray icon reopens the dashboard.
- Persists the last selected wallpaper, fit mode and rotation/schedule settings in `%LOCALAPPDATA%\LumenWall\settings.ini`, and named playlists in `%LOCALAPPDATA%\LumenWall\playlists.ini` (UTF-16 INI with `[Meta] Count` and `[PlaylistN]` sections).
- Optional image or video path on the command line.
- Resilient desktop attachment: supports the Windows 11 `Progman`-hosted `WorkerW` layout and the classic top-level `WorkerW` layout, reattaches after Explorer restarts if needed, and resynchronizes bounds on resolution or display changes.
- Direct3D 11 rendering with a DXGI flip-model swap chain; hardware device first with WARP compatibility fallback for images.

### Previously planned milestones

All planned Phase 4 milestones are now implemented: animated GIF playback, audio playback for video wallpapers, HDR output with color-space negotiation, and multi-monitor support.

## Requirements

- Windows 10 or Windows 11, 64-bit.
- Visual Studio 2022 with the **Desktop development with C++** workload.
- Windows 10/11 SDK installed through Visual Studio Installer.
- CMake 3.24 or newer.

No third-party runtime library is required. The application uses Windows system libraries: Direct3D 11, DXGI, D3DCompiler, WIC, Media Foundation, COM, Shell, common dialogs, GDI, User32, `winmm`, `winhttp` and `bcrypt`.

Video format support depends on the Media Foundation codecs installed on the system. Hardware video decoding depends on the GPU, its driver and the codec being supported by the hardware decoder.

## Build

Open **Developer PowerShell for VS 2022** in the repository directory, then run:

```powershell
.\scripts\build.ps1
```

Or use the CMake preset:

```powershell
cmake --preset windows-release
cmake --build --preset windows-release --parallel
```

Or build manually:

```powershell
cmake -S . -B build -A x64 -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
```

The executable is created at:

```text
build\Release\LumenWall.exe
```

The application icon is generated from the branding assets with:

```powershell
.\scripts\make-icon.ps1
```

## Run

```powershell
.\build\Release\LumenWall.exe
```

You can also open an image or video directly from the command line:

```powershell
.\build\Release\LumenWall.exe "C:\Wallpapers\landscape.jpg"
.\build\Release\LumenWall.exe "C:\Wallpapers\loop.mp4"
```

The dashboard opens when the app starts. Use **Choose wallpaper** to pick an image or video; it is copied into the library and applied to the desktop. Closing the dashboard hides it to the system tray. Double-click the LumenWall tray icon to reopen it, or right-click for the tray menu. Use **Exit LumenWall** in the tray menu to stop the wallpaper engine.

## Settings, library and playlists

Desktop state, fit mode and rotation settings are stored in:

```text
%LOCALAPPDATA%\LumenWall\settings.ini
```

The `[Rotation]` section contains:

- `Enabled` — `1` to enable automatic rotation, `0` to disable it.
- `IntervalMinutes` — rotation interval in minutes (one of the presets `1`, `5`, `10`, `15`, `30`, `60`, `120`, `240`, `360`, `720`, `1440`).
- `Shuffle` — `1` for shuffled selection, `0` for sequential order.
- `ScheduleEnabled` — `1` to restrict rotation to the schedule window, `0` for around-the-clock rotation.
- `Start` and `End` — local times in `HH:MM` format. `Start` later than `End` defines an overnight window (`22:00`–`06:00`); `Start` equal to `End` enables all day on the selected days.
- `Days` — bit mask from Monday (`bit 0`) through Sunday (`bit 6`); default `127` means every day.
- `ActivePlaylist` — id of the playlist used for rotation, or empty when none is selected.

Named playlists are stored in:

```text
%LOCALAPPDATA%\LumenWall\playlists.ini
```

The playlist file is UTF-16 INI text with a `[Meta]` section containing `Count`, followed by `[Playlist0]`, `[Playlist1]`, … sections with `Id`, `Name`, `Items`, and `Item0`, `Item1`, … entries holding absolute library paths.

Imported wallpapers are stored in:

```text
%LOCALAPPDATA%\LumenWall\Library
```

The **Open settings folder** and **Open library folder** buttons open these directories in File Explorer. Previews are obtained through the Windows Shell thumbnail API; if Windows has no thumbnail available, the preview area remains blank while the wallpaper can still load through WIC or Media Foundation.

In the **Library** view:

- **Rename** opens a dialog prefilled with the file name without its extension. The original extension is preserved, names are validated for invalid Windows characters, and an existing library name is rejected. Renaming the wallpaper currently on the desktop updates the saved path and reloads it. Every playlist entry pointing to the old path is updated automatically.
- **X** asks for confirmation before permanently deleting the file from the library folder. Deleting the wallpaper currently on the desktop clears the desktop wallpaper, preview and saved `LastImage` setting. The deleted path is removed from every playlist.

In the **Playlist** view:

- The **Playlists** card lists all named playlists. **New** creates a playlist, **Rename** changes the selected playlist's name (empty and duplicate names are rejected), and **Delete** asks for confirmation. Deleting a playlist does not delete any library files; if it was the active rotation playlist, rotation moves to the next remaining playlist or clears the active selection.
- The **Wallpapers** card shows the selected playlist's items. **Add wallpapers** opens a thumbnail picker of the library; items already in the playlist are marked `ADDED` and skipped. Each item has **Up**/**Down** reorder buttons and an **X** remove button; clicking the item applies it to the desktop. **Use for rotation** selects the playlist used by automatic rotation. Missing files show `(missing)` and are skipped by rotation. The first playlist created becomes the active rotation playlist automatically if none is selected.
- The **Automatic Rotation** card contains the **Rotation** toggle, **Shuffle** toggle, manual **Next** button (applies the next available wallpaper from the active playlist even when rotation or the schedule is off), and interval **−**/**+** buttons stepping through the presets.
- The **Schedule** card contains the **Schedule** toggle, **Start** and **End** **−**/**+** buttons stepping in 30-minute increments (wrapping across midnight), and **Mon**–**Sun** day toggles. Rotation runs only while the current local day and time fall inside the window; entering the window triggers an immediate rotation, and leaving it pauses rotation until the next window.

The **Settings** view controls:

- **Fill (crop)** — scales and crops the media to cover every desktop pixel.
- **Fit (black bars)** — shows the whole image or video with letterboxing.
- **Launch with Windows** — starts LumenWall automatically when you sign in.
- **Auto-pause status** — shows whether video playback is currently paused by a foreground fullscreen app or game.
- **Updates** — displays the current version, checks GitHub Releases via WinHTTP, verifies SHA-256 via Windows CNG, applies updates with automatic restart, and toggles startup auto-check (`[Updates] AutoCheck` in `settings.ini`).

## Installer & packaging

Build the release binary, portable ZIP (with PowerShell install/uninstall scripts), and Inno Setup installer (`LumenWall-Setup-v<version>-win64.exe` when `ISCC.exe` is installed):

```powershell
.\scripts\build-installer.ps1
```

Or install/uninstall the local build directly into `%LOCALAPPDATA%\Programs\LumenWall`:

```powershell
.\installer\install.ps1 -Launch
```

## Rendering architecture

### Desktop attachment

1. LumenWall asks Explorer to provide its wallpaper surface (`WorkerW`).
2. It locates the `WorkerW` surface behind the desktop icon host — as a `Progman` child on Windows 11 layouts, or as a top-level sibling on classic Windows 10 layouts — and creates a child host window there.
3. A watchdog timer verifies the surface is attached and reattaches it if Explorer restarts.
4. Display changes and window size changes trigger a swap-chain resize and redraw.

### Shared Direct3D 11 pipeline

1. A Direct3D 11 hardware device is created with video support and multithread protection, paired with a DXGI flip-model swap chain.
2. A full-screen triangle shader draws the current content with aspect-preserving Fit or cover-cropping Fill coverage.
3. Static images are decoded with WIC, uploaded once to a D3D11 texture, and only redrawn on load, resize or paint. There is no continuous frame loop for image wallpapers.

### GPU video pipeline

1. A dedicated worker thread opens the video with Media Foundation's `IMFSourceReader` and the DXGI device manager, requesting native `NV12` output on the existing D3D11 device.
2. Hardware-decoded decoder textures are copied **GPU-to-GPU** into a small reusable ring of NV12 shader-resource textures. Pixel data never touches the CPU.
3. The worker paces frames against the media timeline with the performance counter, publishes the latest frame through a mutex-protected frame counter, and waits on a condition variable for due time, pause or stop.
4. The UI thread's `Advance()` call only latches the latest completed frame without blocking. The pixel shader samples the Y and UV planes and converts BT.709 limited-range NV12 to RGB.
5. At end of stream the worker reopens the clip from the start while the last frame remains visible, providing seamless looping.
6. When auto-pause triggers, the worker blocks without decoding frames and shifts its playback clock on resume so playback continues from the same position.

The dashboard is a native Win32/GDI UI rendered on demand. It has no browser runtime, no UI framework runtime and no background animation loop. Closing the window leaves the tray icon and wallpaper active.

## Compatibility note: WorkerW

The Explorer `WorkerW` placement method and message `0x052C` are widely used by Windows live-wallpaper utilities, but they are not a documented, stable public wallpaper API. Explorer behavior can change between Windows builds or shell configurations. LumenWall handles both the Windows 11 `Progman`-hosted `WorkerW` layout and the classic top-level `WorkerW` layout; if it cannot find the expected surface, it reports the issue instead of creating an ordinary top-level window that might cover desktop icons.

## Known limitations

- HDR output depends on Windows Advanced Color being enabled for the display; otherwise it falls back to SDR `B8G8R8A8_UNORM`. HDR tone mapping is a compact shader approximation rather than a full reference PQ/HLG pipeline.
- Video playback depends on installed Media Foundation codecs plus GPU hardware decode support for NV12 output, and on an active Windows audio output device for sound.
- Animated GIF playback has no per-file pause/scrub controls and decodes a bounded number of frames to keep memory use low.
- One shared wallpaper is mirrored on every connected monitor; per-monitor wallpapers are not supported.
- Auto-update checks unauthenticated public GitHub Releases (`releases/latest`); private repositories require downloading releases manually.
- During video initialization the UI waits briefly for the first decoded frame before the wallpaper appears.

## Validation checklist

1. Launch LumenWall and confirm the branded dashboard opens with the LumenWall icon in the title bar and system tray, showing version `0.4.0` / Phase 3.
2. Select an image and verify it appears behind desktop icons; confirm the name, path, status and preview update.
3. Select a video and confirm smooth playback with correct colors, seamless looping, low memory usage and GPU video decode activity in Task Manager.
4. Open **Library**, click a thumbnail and verify it is applied to the desktop.
5. Use **Rename** on a library tile: confirm invalid names are rejected, duplicate names are refused, and renaming the active wallpaper updates the desktop and saved path. If the wallpaper is in a playlist, confirm `playlists.ini` now references the new path. Use **Cancel** and confirm the app stays open and the file is unchanged.
6. Click a tile's **X**: confirm **Cancel** keeps the file, and **Delete** permanently deletes it and refreshes the library. Confirm the deleted path is removed from every playlist while other library files remain. Delete the active wallpaper and confirm the wallpaper, preview and saved setting are cleared.
7. Open **Playlist**, create two named playlists, and confirm empty and duplicate names are rejected. Verify the first playlist automatically becomes the active rotation playlist when none was selected.
8. Add library wallpapers through **Add wallpapers** and confirm already-added wallpapers are marked `ADDED` and skipped. Reorder items with **Up**/**Down**, remove an item with **X** while verifying the library file remains, click an item to apply it, and use **Use for rotation** to switch the active playlist.
9. Confirm **Next** manually cycles through available items of the active playlist in order (and wraps), even when automatic rotation and the schedule are off, and that toggling **Shuffle** persists to `settings.ini`.
10. Enable **Rotation**, set the interval to 1 minute, and confirm the wallpaper advances automatically after about a minute. Restart LumenWall and confirm playlists, active playlist, interval, shuffle, schedule and enabled state are restored.
11. Enable **Schedule** and test the **Start**/**End** **−**/**+** buttons, including wrapping past midnight, and the **Mon**–**Sun** toggles. Verify rotation pauses outside the window (including with a 1-minute interval), and that setting the window to open at the next minute triggers an immediate rotation on entry even with a 30-minute interval.
12. Test an overnight window (`Start` later than `End`), an all-day window (`Start` equal to `End`), and a day mask with today disabled; confirm rotation only runs when both the day and time match. Inspect `playlists.ini` (UTF-16 with `[Meta] Count` and `[PlaylistN]` sections) and the `[Rotation]` section of `settings.ini`.
13. Delete a playlist with **Cancel** and then **Delete**: confirm cancellation preserves everything, deleting the active playlist moves the active selection to a remaining playlist or clears it when the last playlist is removed, and no library files or playlists are unexpectedly deleted.
14. Test **Fill (crop)** and **Fit (black bars)** and confirm the choice persists after restarting.
15. Toggle **Launch with Windows** and confirm the startup entry is created or removed.
16. Close the dashboard, confirm the wallpaper remains active, then double-click the tray icon to reopen it.
17. Open a fullscreen app or game while a video plays and confirm playback pauses and resumes when it exits.
18. Change the desktop resolution and confirm the wallpaper is resized and redrawn correctly.
19. Exit from the tray menu and verify the wallpaper surface disappears cleanly.

## License

Licensed under the [MIT License](LICENSE).
