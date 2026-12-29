#![windows_subsystem = "windows"]
#![allow(non_snake_case, dead_code, unused_imports, unused_variables, unused_mut, unused_assignments)]

mod app;
mod d3d_renderer;
mod dialogs;
mod image_loader;
mod library;
mod media_file;
mod playlist;
mod ui;
mod updater;
mod util;
mod video_player;
mod wallpaper_host;
mod workerw;

fn main() {
    let code = app::run();
    std::process::exit(code);
}
