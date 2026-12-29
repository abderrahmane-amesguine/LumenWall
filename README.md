# LumenWall

**A native, GPU-accelerated wallpaper application for Windows.**

LumenWall brings images, animated GIFs and video to the Windows desktop using a native Rust (windows-rs) and Direct3D 11 rendering pipeline. It is designed to stay lightweight, integrate with the Windows desktop, and avoid browser-based or heavyweight application runtimes.

> **Work in progress:** LumenWall is actively being developed. Features and behaviour may change between releases, and occasional bugs are expected. Feedback, bug reports and contributions are welcome.

<p align="center">
  <img src="assets/branding/github-readme-hero-banner.jpeg" alt="LumenWall desktop wallpaper application" width="100%">
</p>

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/branding/lumenwall-logo-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="assets/branding/lumenwall-logo-light.png">
    <img src="assets/branding/lumenwall-logo-light.png" alt="LumenWall" width="220">
  </picture>
</p>

## Features

- **Image wallpapers** — PNG, JPEG, BMP, TIFF and WebP (when a Windows codec is available).
- **Animated GIF wallpapers** — multi-frame playback with bounded frame and memory usage.
- **Video wallpapers** — Media Foundation playback with hardware decoding where supported.
- **Audio controls** — video audio through WASAPI, with a mute setting.
- **HDR support** — HDR output on compatible displays, with SDR fallback.
- **Multi-monitor support** — mirrors the active wallpaper across connected displays.
- **Wallpaper library** — import, preview, rename, organise and remove wallpapers.
- **Playlists and rotation** — named playlists, sequential or shuffled rotation, intervals and schedules.
- **Automatic pause** — pauses video playback while a fullscreen application or game is in the foreground.
- **Windows integration** — system tray controls, optional launch at sign-in and per-user installation.
- **Updates** — checks GitHub Releases for available application updates.

Some capabilities depend on Windows, installed media codecs, graphics hardware and drivers. See [Known limitations](#known-limitations).

## Screenshots

Screenshots and additional project media will be added as the interface and release packaging mature.

## Requirements

- Windows 10 or Windows 11 (64-bit)
- Rust stable toolchain with the `x86_64-pc-windows-msvc` target (`rustup` default on Windows)
- Visual Studio 2022 Build Tools (or Visual Studio) with the **Desktop development with C++** workload and Windows 10/11 SDK (the MSVC linker and `rc.exe` are used by Cargo and the build script)

LumenWall is built with Rust and Windows system technologies including Win32, Direct3D 11, DXGI, Windows Imaging Component (WIC) and Media Foundation. The only Rust dependency is the Microsoft [`windows`](https://crates.io/crates/windows) crate; no browser runtime, Electron, .NET or third-party application framework is required.

The Rust implementation lives in `rust/` with `Cargo.toml`, `Cargo.lock`, and `build.rs` (which generates the embedded icon and version resources at build time). The earlier C++ implementation in `src/` and `CMakeLists.txt` is kept as a legacy reference and is not part of the primary build.

Video format and hardware-decoding support depend on the codecs and capabilities available on the system.

## Build from source

From the repository directory run:

```powershell
.\scripts\build.ps1
```

Or invoke Cargo directly:

```powershell
cargo build --release --locked
```

The release executable is generated at:

```text
target\release\LumenWall.exe
```

To launch it:

```powershell
.\scripts\run.ps1
# or
.\target\release\LumenWall.exe
```

An image or video can also be supplied as a command-line argument:

```powershell
.\target\release\LumenWall.exe "C:\Wallpapers\landscape.jpg"
```

For installer and packaging scripts, see the [installer](installer/) and [scripts](scripts/) directories.

## Usage

Launch LumenWall and use **Choose wallpaper** to select an image or video. Imported files are copied into the LumenWall library under your local application data directory.

Closing the dashboard keeps the wallpaper active and minimises the application to the system tray. Reopen it from the tray icon; use **Exit LumenWall** to stop the wallpaper engine.

The library, playlists, rotation schedule and playback preferences are managed from the dashboard. Application data is stored under:

```text
%LOCALAPPDATA%\LumenWall
```

## Known limitations

- The Windows desktop attachment relies on Explorer's `WorkerW` behaviour, which is not a documented, stable public wallpaper API and may change between Windows versions.
- One wallpaper is currently mirrored across all connected monitors; independent per-monitor selections are not available.
- HDR behaviour depends on Windows Advanced Color settings and display capabilities. HDR-to-SDR conversion is an approximation.
- Video playback depends on Media Foundation codecs, supported hardware decode formats, graphics drivers and an available audio output device.
- Animated GIFs have bounded frame and memory budgets and do not currently provide per-file scrubbing controls.
- The application is under active development; compatibility and feature behaviour may change.

## Contributing

Contributions are welcome, whether they are bug reports, documentation improvements, testing on different hardware, or code changes.

Before opening a pull request:

1. Check the existing issues to avoid duplicating work.
2. For significant changes, open an issue first to discuss the approach.
3. Keep changes focused and follow the existing Rust and project conventions.
4. Build the project on Windows with `cargo build --release --locked` and make sure it compiles cleanly.
5. Include a clear description of the change and how it was tested. For UI or rendering changes, screenshots or a short recording are helpful.

Please read [CONTRIBUTING.md](CONTRIBUTING.md) for the contribution workflow and [SECURITY.md](SECURITY.md) for reporting security issues.

## Support the project

If you find LumenWall useful and would like to support its continued development, you can sponsor the project through [GitHub Sponsors](https://github.com/sponsors/abderrahmane-amesguine), if sponsorship is enabled for this account. Support is entirely optional; sharing the project, reporting bugs and contributing code are just as appreciated.

## License

LumenWall is distributed under the [MIT License](LICENSE).
