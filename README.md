# LumenWall

**LumenWall** is a native Windows desktop wallpaper application built with C++20, Win32, Direct3D 11 and Windows Imaging Component (WIC). The project is intentionally avoiding embedded browsers and heavyweight UI runtimes.

This release adds a native dark settings/dashboard window to the Phase 1 still-image renderer.

## Current release: 0.2.0

### Implemented

- Windows 10/11 x64 native executable (MSVC / C++20).
- Native Win32 settings window with a compact dark dashboard.
- Current wallpaper name, path, status and thumbnail preview.
- Choose/apply wallpaper button.
- Open the local settings folder from the UI.
- Closing the settings window hides it to the system tray; it does not stop the wallpaper.
- Tray menu: open LumenWall, choose wallpaper, open settings folder, or exit.
- Double-clicking the tray icon opens the settings window.
- Direct3D 11 rendering with a DXGI flip-model swap chain.
- Hardware D3D11 device first, WARP fallback if hardware device creation fails.
- WIC image decoding for PNG, JPEG, BMP, GIF and TIFF formats supported by Windows.
- GIF files currently display **only their first frame**. Animated GIF playback is not implemented yet.
- Image is fitted to the desktop with black letterboxing; it is not stretched.
- Single desktop surface.
- Static content is rendered on load, resize and paint. There is no continuous frame loop in Phase 1.
- Remembers the last selected image in `%LOCALAPPDATA%\LumenWall\settings.ini`.
- Optional image path on the command line.

### Not implemented yet

These are planned milestones, not current features:

- Video playback and Media Foundation hardware decoding.
- Animated GIF playback.
- Automatic pause/resume when fullscreen games or applications are running.
- Playlist management and scheduled playback.
- Automatic wallpaper rotation.
- HDR output and color-space negotiation.
- Multi-monitor support.
- Installer and Windows startup integration.

## Requirements

- Windows 10 or Windows 11, 64-bit.
- Visual Studio 2022 with the **Desktop development with C++** workload.
- Windows 10/11 SDK installed through Visual Studio Installer.
- CMake 3.24 or newer.

No third-party runtime library is required. The application uses Windows system libraries: D3D11, DXGI, D3DCompiler, WIC, COM, Shell, common dialogs, GDI and User32.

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

## Run

```powershell
.\build\Release\LumenWall.exe
```

You can also specify an image path:

```powershell
.\build\Release\LumenWall.exe "C:\Wallpapers\landscape.jpg"
```

The settings window opens when the app starts. Choose **Choose wallpaper** to select an image. Closing the window hides it to the system tray. Double-click the LumenWall tray icon to reopen it, or right-click for the tray menu. Use **Exit LumenWall** in the tray menu to stop the wallpaper engine.

## Settings and preview

The last selected image is stored in:

```text
%LOCALAPPDATA%\LumenWall\settings.ini
```

The UI's **Open settings folder** button opens this folder. The image preview is obtained through the Windows Shell thumbnail API; if Windows has no thumbnail available, the preview area remains blank while the wallpaper itself can still load through WIC.

## Rendering architecture

1. Explorer is asked to create its wallpaper `WorkerW` surface.
2. LumenWall locates the `WorkerW` surface behind the desktop icon host and creates a child window there.
3. A D3D11 hardware device and DXGI flip-model swap chain are created for that window.
4. WIC decodes the selected file into 32-bit RGBA pixels.
5. The decoded pixels are uploaded once to a D3D11 texture.
6. A full-screen triangle shader draws the image with aspect-preserving fit.
7. The process waits for Windows messages. It does not poll or continuously redraw a static wallpaper.

The settings window is a native Win32/GDI UI. It has no browser runtime, no UI framework runtime and no background animation loop. It is only visible while the user opens it; closing the window leaves the tray icon and wallpaper active.

## Compatibility note: WorkerW

The Explorer `WorkerW` placement method and message `0x052C` are widely used by Windows live-wallpaper utilities, but they are not a documented, stable public wallpaper API. Explorer behavior can change between Windows builds or shell configurations. If LumenWall cannot find the expected surface, it exits with an explanatory message rather than creating an ordinary top-level window that might cover desktop icons.

## Known limitations

- The first frame is decoded on the main thread. Very large files can briefly pause the UI while loading.
- The renderer currently uses SDR `B8G8R8A8_UNORM`. HDR requires output detection, suitable swap-chain formats, color-space configuration and a tested SDR fallback.
- The app currently targets one monitor.
- Fullscreen game detection and playback pause/resume will be implemented with the video playback pipeline.
- The settings UI currently manages the still-image Phase 1 renderer only. Video, playlists, scheduling, rotation and HDR controls will be added when those capabilities exist.

## Suggested validation checklist

1. Launch LumenWall and confirm the dashboard opens.
2. Select a 1920x1080 PNG and verify it appears behind desktop icons.
3. Confirm the current image name, path and preview update in the dashboard.
4. Close the dashboard and confirm the wallpaper remains active in the tray.
5. Double-click the tray icon to reopen the dashboard.
6. Right-click the tray icon and test **Choose wallpaper** and **Open settings folder**.
7. Change the desktop resolution and verify the image is redrawn at the new size.
8. Exit from the tray menu and verify the wallpaper surface disappears cleanly.
9. Check Task Manager while the still image is static. There should be no LumenWall render loop consuming a core.

## License

Add a license before redistributing binaries or source publicly. Until a license is added, all rights are reserved by the project author.
