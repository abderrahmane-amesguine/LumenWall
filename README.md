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

## Current release: 0.3.0

### Implemented

- Native Windows 10/11 x64 executable (MSVC / C++20).
- Native dark dashboard with **Overview**, **Library** and **Settings** views, branded header, status pill, preview thumbnail and custom application/tray icons.
- **Still-image wallpapers** decoded through WIC (PNG, JPEG, BMP, GIF, TIFF and WebP when the Windows codec is installed; GIF displays the first frame).
- **Video wallpapers** using Media Foundation hardware decoding on the shared Direct3D 11 device:
  - Dedicated decode worker thread; the UI thread never blocks on frame reads.
  - Native NV12 GPU textures and a GPU-to-GPU frame ring; no CPU pixel copies and no RGB32 fallback for normal playback.
  - Pixel-shader NV12 to RGB conversion (BT.709 limited range).
  - QPC-paced 8 ms playback timer with read-ahead, seamless looping and low memory usage.
  - Automatic pause and resume when a fullscreen game or application is in the foreground.
- **Fill** (crop to cover) and **Fit** (preserve aspect with black bars) wallpaper modes, saved between sessions.
- **Wallpaper library**: imported wallpapers are copied to `%LOCALAPPDATA%\LumenWall\Library`, shown with Windows Shell thumbnails, and can be applied with one click.
- **Launch with Windows** toggle backed by the current user's `Run` registry key.
- Closing the dashboard hides LumenWall to the system tray while the wallpaper stays active.
- Tray menu: **Open LumenWall**, **Choose wallpaper...**, **Open library**, **Open settings folder**, **Exit LumenWall**; double-clicking the tray icon reopens the dashboard.
- Remembers the last selected wallpaper and fit mode in `%LOCALAPPDATA%\LumenWall\settings.ini`.
- Optional image or video path on the command line.
- Resilient desktop attachment: supports the Windows 11 `Progman`-hosted `WorkerW` layout and the classic top-level `WorkerW` layout, reattaches after Explorer restarts if needed, and resynchronizes bounds on resolution or display changes.
- Direct3D 11 rendering with a DXGI flip-model swap chain; hardware device first with WARP compatibility fallback for images.

### Not implemented yet

These are planned milestones, not current features:

- Animated GIF playback.
- Playlist management, scheduled playback and automatic wallpaper rotation.
- Audio playback for video wallpapers (videos are silent).
- HDR output and color-space negotiation.
- Multi-monitor support.
- Installer and auto-update.

## Requirements

- Windows 10 or Windows 11, 64-bit.
- Visual Studio 2022 with the **Desktop development with C++** workload.
- Windows 10/11 SDK installed through Visual Studio Installer.
- CMake 3.24 or newer.

No third-party runtime library is required. The application uses Windows system libraries: Direct3D 11, DXGI, D3DCompiler, WIC, Media Foundation, COM, Shell, common dialogs, GDI, User32 and `winmm`.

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

## Settings and library

The last selected wallpaper and fit mode are stored in:

```text
%LOCALAPPDATA%\LumenWall\settings.ini
```

Imported wallpapers are stored in:

```text
%LOCALAPPDATA%\LumenWall\Library
```

The **Open settings folder** and **Open library folder** buttons open these directories in File Explorer. Previews are obtained through the Windows Shell thumbnail API; if Windows has no thumbnail available, the preview area remains blank while the wallpaper can still load through WIC or Media Foundation.

The **Settings** view controls:

- **Fill (crop)** — scales and crops the media to cover every desktop pixel.
- **Fit (black bars)** — shows the whole image or video with letterboxing.
- **Launch with Windows** — starts LumenWall automatically when you sign in.
- **Auto-pause status** — shows whether video playback is currently paused by a foreground fullscreen app or game.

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

- The renderer outputs SDR `B8G8R8A8_UNORM` and assumes BT.709 limited-range NV12 for video. HDR output, color-space negotiation and other transfer/color matrices are not implemented.
- Video playback is silent and depends on installed Media Foundation codecs plus GPU hardware decode support for NV12 output.
- GIF files display only their first frame.
- The app currently targets one monitor.
- Playlists, scheduled playback, automatic wallpaper rotation, an installer and auto-update are not implemented yet.
- During video initialization the UI waits briefly for the first decoded frame before the wallpaper appears.

## Validation checklist

1. Launch LumenWall and confirm the branded dashboard opens with the LumenWall icon in the title bar and system tray.
2. Select an image and verify it appears behind desktop icons; confirm the name, path, status and preview update.
3. Select a video and confirm smooth playback with correct colors, seamless looping, low memory usage and GPU video decode activity in Task Manager.
4. Open **Library**, click a thumbnail and verify it is applied to the desktop.
5. Test **Fill (crop)** and **Fit (black bars)** and confirm the choice persists after restarting.
6. Toggle **Launch with Windows** and confirm the startup entry is created or removed.
7. Close the dashboard, confirm the wallpaper remains active, then double-click the tray icon to reopen it.
8. Open a fullscreen app or game while a video plays and confirm playback pauses and resumes when it exits.
9. Change the desktop resolution and confirm the wallpaper is resized and redrawn correctly.
10. Exit from the tray menu and verify the wallpaper surface disappears cleanly.

## License

Add a license before redistributing binaries or source publicly. Until a license is added, all rights are reserved by the project author.
