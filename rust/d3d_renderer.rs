use crate::image_loader::{load_image_texture, DecodedImage};
use crate::media_file::is_video_file_path;
use crate::util::{hresult_message, ieq, from_wide, tick_count64};
use crate::video_player::{VideoColorInfo, VideoPlayer};
use std::ffi::c_void;
use windows::core::{s, Interface, PCSTR};
use windows::Win32::Devices::Display::*;
use windows::Win32::Foundation::{HMODULE, HWND, RECT};
use windows::Win32::Graphics::Gdi::HMONITOR;
use windows::Win32::Graphics::Direct3D::Fxc::D3DCompile;
use windows::Win32::Graphics::Direct3D::{
    D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP, D3D_FEATURE_LEVEL, D3D_FEATURE_LEVEL_10_0,
    D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1, ID3DBlob,
    D3D11_SRV_DIMENSION_TEXTURE2D,
};
use windows::Win32::Graphics::Direct3D10::ID3D10Multithread;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Graphics::Dxgi::*;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum FitMode {
    Fill,
    Fit,
}

#[derive(Clone, Copy)]
pub struct MonitorSurface {
    pub monitor: HMONITOR,
    pub window: HWND,
    pub width: u32,
    pub height: u32,
}

#[repr(C, align(16))]
struct FitConstants {
    coverage_x: f32,
    coverage_y: f32,
    video_mode: f32,
    yuv_matrix: f32,
    full_range: f32,
    transfer_mode: f32,
    output_hdr: f32,
    sdr_white_scale: f32,
}

const SHADER_SOURCE: &str = r#"struct VertexOutput {
    float4 position : SV_POSITION;
    float2 uv : TEXCOORD0;
};

VertexOutput VSMain(uint vertexId : SV_VertexID) {
    VertexOutput output;
    if (vertexId == 0) {
        output.position = float4(-1.0,  1.0, 0.0, 1.0);
        output.uv       = float2( 0.0,  0.0);
    } else if (vertexId == 1) {
        output.position = float4( 3.0,  1.0, 0.0, 1.0);
        output.uv       = float2( 2.0,  0.0);
    } else {
        output.position = float4(-1.0, -3.0, 0.0, 1.0);
        output.uv       = float2( 0.0,  2.0);
    }
    return output;
}

Texture2D wallpaperTexture : register(t0);
Texture2D wallpaperTextureUV : register(t1);
SamplerState wallpaperSampler : register(s0);
cbuffer FitData : register(b0) {
    float2 imageCoverage;
    float videoMode;
    float yuvMatrix;
    float fullRange;
    float transferMode;
    float outputHdr;
    float sdrWhiteScale;
};

float3 SrgbToLinear(float3 c) {
    c = max(c, 0.0);
    return (c <= 0.04045) ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
}

float3 LinearToSrgb(float3 c) {
    c = saturate(c);
    return (c <= 0.0031308) ? (c * 12.92) : (1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

// ST 2084 PQ EOTF -> linear display nits / 80.0 (Windows scRGB unit).
float3 PqToScRgb(float3 n) {
    n = saturate(n);
    const float m1 = 0.1593017578125;
    const float m2 = 78.84375;
    const float c1 = 0.8359375;
    const float c2 = 18.8515625;
    const float c3 = 18.6875;
    float3 np = pow(n, 1.0 / m2);
    float3 num = max(np - c1, 0.0);
    float3 den = max(c2 - c3 * np, 1e-6);
    float3 lin = pow(num / den, 1.0 / m1);
    return lin * (10000.0 / 80.0);
}

// HLG inverse OETF -> linear scRGB scaled for ~1000 nit peak.
float3 HlgToScRgb(float3 e) {
    e = saturate(e);
    const float a = 0.17883277;
    const float b = 0.28466892;
    const float c = 0.55991073;
    float3 lin;
    lin.r = (e.r <= 0.5) ? (e.r * e.r / 3.0) : ((exp((e.r - c) / a) + b) / 12.0);
    lin.g = (e.g <= 0.5) ? (e.g * e.g / 3.0) : ((exp((e.g - c) / a) + b) / 12.0);
    lin.b = (e.b <= 0.5) ? (e.b * e.b / 3.0) : ((exp((e.b - c) / a) + b) / 12.0);
    return lin * (1000.0 / 80.0);
}

float3 Bt2020ToBt709(float3 c) {
    float3 r;
    r.r =  1.660491 * c.r - 0.587641 * c.g - 0.072850 * c.b;
    r.g = -0.124550 * c.r + 1.132900 * c.g - 0.008349 * c.b;
    r.b = -0.018151 * c.r - 0.100579 * c.g + 1.118730 * c.b;
    return max(r, 0.0);
}

float3 YuvToRgb(float ySample, float2 uvSample) {
    float y = ySample;
    float2 uv = uvSample;
    if (fullRange > 0.5) {
        uv = uv - (128.0 / 255.0);
    } else {
        y = (y - 16.0 / 255.0) * (255.0 / 219.0);
        uv = (uv - 128.0 / 255.0) * (255.0 / 224.0);
    }

    float3 rgb;
    if (yuvMatrix > 1.5) {
        // BT.2020 NCL
        rgb.r = y + 1.4746 * uv.y;
        rgb.g = y - 0.16455 * uv.x - 0.57135 * uv.y;
        rgb.b = y + 1.8814 * uv.x;
    } else if (yuvMatrix > 0.5) {
        // BT.601
        rgb.r = y + 1.4020 * uv.y;
        rgb.g = y - 0.344136 * uv.x - 0.714136 * uv.y;
        rgb.b = y + 1.7720 * uv.x;
    } else {
        // BT.709
        rgb.r = y + 1.5748 * uv.y;
        rgb.g = y - 0.1873 * uv.x - 0.4681 * uv.y;
        rgb.b = y + 1.8556 * uv.x;
    }
    return saturate(rgb);
}

float4 PSMain(VertexOutput input) : SV_TARGET {
    float2 localUv = (input.uv - (1.0 - imageCoverage) * 0.5) / imageCoverage;
    if (any(localUv < 0.0) || any(localUv > 1.0)) {
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    float3 rgb;
    if (videoMode > 0.5) {
        float y = wallpaperTexture.Sample(wallpaperSampler, localUv).r;
        float2 uv = wallpaperTextureUV.Sample(wallpaperSampler, localUv).rg;
        rgb = YuvToRgb(y, uv);
    } else {
        rgb = wallpaperTexture.Sample(wallpaperSampler, localUv).rgb;
    }

    // Fast path for SDR content on SDR monitor with BT.709/BT.601 primaries.
    if (outputHdr < 0.5 && transferMode < 0.5 && yuvMatrix < 1.5) {
        return float4(rgb, 1.0);
    }

    float3 linearRgb;
    if (transferMode > 1.5) {
        linearRgb = HlgToScRgb(rgb);
    } else if (transferMode > 0.5) {
        linearRgb = PqToScRgb(rgb);
    } else {
        linearRgb = SrgbToLinear(rgb);
    }

    if (yuvMatrix > 1.5) {
        linearRgb = Bt2020ToBt709(linearRgb);
    }

    if (outputHdr > 0.5) {
        if (transferMode < 0.5) {
            linearRgb *= sdrWhiteScale;
        }
        return float4(linearRgb, 1.0);
    }

    // Tone-map HDR content down to SDR when displayed on an SDR monitor.
    if (transferMode >= 0.5) {
        float3 scaled = linearRgb / max(sdrWhiteScale, 1.0);
        linearRgb = scaled / (1.0 + scaled * 0.25);
    }
    return float4(LinearToSrgb(linearRgb), 1.0);
}
"#;

fn compiler_diagnostics(blob: Option<&ID3DBlob>) -> String {
    let Some(blob) = blob else {
        return String::new();
    };
    unsafe {
        let size = blob.GetBufferSize();
        if size == 0 {
            return String::new();
        }
        let bytes = std::slice::from_raw_parts(blob.GetBufferPointer() as *const u8, size);
        String::from_utf8_lossy(bytes).into_owned()
    }
}

fn query_monitor_sdr_white_scale(gdi_device_name: &str) -> f32 {
    if gdi_device_name.is_empty() {
        return 2.5;
    }
    unsafe {
        let mut path_count: u32 = 0;
        let mut mode_count: u32 = 0;
        if GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &mut path_count, &mut mode_count)
            != windows::Win32::Foundation::WIN32_ERROR(0)
            || path_count == 0
        {
            return 2.5;
        }

        let mut paths = vec![DISPLAYCONFIG_PATH_INFO::default(); path_count as usize];
        let mut modes = vec![DISPLAYCONFIG_MODE_INFO::default(); mode_count as usize];
        if QueryDisplayConfig(
            QDC_ONLY_ACTIVE_PATHS,
            &mut path_count,
            paths.as_mut_ptr(),
            &mut mode_count,
            modes.as_mut_ptr(),
            None,
        ) != windows::Win32::Foundation::WIN32_ERROR(0)
        {
            return 2.5;
        }
        paths.truncate(path_count as usize);

        for path in &paths {
            let mut source_name = DISPLAYCONFIG_SOURCE_DEVICE_NAME::default();
            source_name.header.r#type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source_name.header.size = std::mem::size_of::<DISPLAYCONFIG_SOURCE_DEVICE_NAME>() as u32;
            source_name.header.adapterId = path.sourceInfo.adapterId;
            source_name.header.id = path.sourceInfo.id;
            if DisplayConfigGetDeviceInfo(&mut source_name.header) != 0 {
                continue;
            }
            let name = from_wide(&source_name.viewGdiDeviceName);
            if !ieq(&name, gdi_device_name) {
                continue;
            }

            let mut white_level = DISPLAYCONFIG_SDR_WHITE_LEVEL::default();
            white_level.header.r#type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            white_level.header.size =
                std::mem::size_of::<DISPLAYCONFIG_SDR_WHITE_LEVEL>() as u32;
            white_level.header.adapterId = path.targetInfo.adapterId;
            white_level.header.id = path.targetInfo.id;
            if DisplayConfigGetDeviceInfo(&mut white_level.header) == 0
                && white_level.SDRWhiteLevel >= 1000
            {
                return (white_level.SDRWhiteLevel as f32 / 1000.0).clamp(1.0, 10.0);
            }
        }
        2.5
    }
}

struct MonitorTarget {
    monitor: HMONITOR,
    window: HWND,
    width: u32,
    height: u32,
    is_hdr: bool,
    sdr_white_scale: f32,
    swap_chain: Option<IDXGISwapChain3>,
    render_target_view: Option<ID3D11RenderTargetView>,
}

impl MonitorTarget {
    fn new(monitor: HMONITOR, window: HWND, width: u32, height: u32) -> Self {
        Self {
            monitor,
            window,
            width: width.max(1),
            height: height.max(1),
            is_hdr: false,
            sdr_white_scale: 2.5,
            swap_chain: None,
            render_target_view: None,
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum ContentKind {
    None,
    Image,
    Video,
}

pub struct D3DRenderer {
    fit_mode: FitMode,
    content_kind: ContentKind,
    volume: f32,
    muted: bool,
    device: Option<ID3D11Device>,
    context: Option<ID3D11DeviceContext>,
    vertex_shader: Option<ID3D11VertexShader>,
    pixel_shader: Option<ID3D11PixelShader>,
    sampler_state: Option<ID3D11SamplerState>,
    fit_constant_buffer: Option<ID3D11Buffer>,
    targets: Vec<MonitorTarget>,
    image: DecodedImage,
    gif_frame_index: usize,
    next_gif_frame_at: u64,
    video: Option<VideoPlayer>,
}

impl Default for D3DRenderer {
    fn default() -> Self {
        Self {
            fit_mode: FitMode::Fill,
            content_kind: ContentKind::None,
            volume: 0.7,
            muted: false,
            device: None,
            context: None,
            vertex_shader: None,
            pixel_shader: None,
            sampler_state: None,
            fit_constant_buffer: None,
            targets: Vec::new(),
            image: DecodedImage::default(),
            gif_frame_index: 0,
            next_gif_frame_at: 0,
            video: None,
        }
    }
}

impl D3DRenderer {
    pub fn initialize(&mut self, surfaces: &[MonitorSurface]) -> Result<(), String> {
        if surfaces.is_empty() {
            return Err("No active display monitors were found.".into());
        }
        self.create_device()?;
        self.create_pipeline()?;
        self.targets.clear();
        for surface in surfaces {
            let mut target = MonitorTarget::new(
                surface.monitor,
                surface.window,
                surface.width,
                surface.height,
            );
            self.create_swap_chain_for_target(&mut target)?;
            self.create_render_target_for_target(&mut target)?;
            self.targets.push(target);
        }
        Ok(())
    }

    pub fn sync_surfaces(&mut self, surfaces: &[MonitorSurface]) -> bool {
        if self.device.is_none() || surfaces.is_empty() {
            return false;
        }
        let mut next_targets: Vec<MonitorTarget> = Vec::new();
        let mut old_targets = std::mem::take(&mut self.targets);

        for surface in surfaces {
            let mut reused = false;
            if let Some(index) = old_targets
                .iter()
                .position(|target| target.window == surface.window && target.swap_chain.is_some())
            {
                let mut existing = old_targets.remove(index);
                existing.monitor = surface.monitor;
                let (mut now_hdr, mut now_white) = (false, 2.5f32);
                self.query_monitor_hdr_state(existing.monitor, &mut now_hdr, &mut now_white);
                existing.sdr_white_scale = now_white;

                let new_width = surface.width.max(1);
                let new_height = surface.height.max(1);
                if now_hdr != existing.is_hdr {
                    existing.render_target_view = None;
                    existing.swap_chain = None;
                    existing.width = new_width;
                    existing.height = new_height;
                    if self.create_swap_chain_for_target(&mut existing).is_ok()
                        && self.create_render_target_for_target(&mut existing).is_ok()
                    {
                        next_targets.push(existing);
                        reused = true;
                    }
                } else {
                    if new_width != existing.width || new_height != existing.height {
                        existing.width = new_width;
                        existing.height = new_height;
                        existing.render_target_view = None;
                        if let Some(context) = &self.context {
                            unsafe {
                                context.OMSetRenderTargets(None::<&[Option<ID3D11RenderTargetView>]>, None::<&ID3D11DepthStencilView>);
                            }
                        }
                        let resize_ok = existing
                            .swap_chain
                            .as_ref()
                            .map_or(false, |swap_chain| unsafe {
                                swap_chain
                                    .ResizeBuffers(0, existing.width, existing.height, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG(0))
                                    .is_ok()
                            });
                        if !resize_ok {
                            existing.swap_chain = None;
                            let _ = self.create_swap_chain_for_target(&mut existing);
                        }
                        let _ = self.create_render_target_for_target(&mut existing);
                    }
                    next_targets.push(existing);
                    reused = true;
                }
            }

            if !reused {
                let mut created = MonitorTarget::new(
                    surface.monitor,
                    surface.window,
                    surface.width,
                    surface.height,
                );
                if self.create_swap_chain_for_target(&mut created).is_ok()
                    && self.create_render_target_for_target(&mut created).is_ok()
                {
                    next_targets.push(created);
                }
            }
        }
        drop(old_targets);
        self.targets = next_targets;
        self.render();
        !self.targets.is_empty()
    }

    fn query_monitor_hdr_state(&self, monitor: HMONITOR, is_hdr: &mut bool, sdr_white_scale: &mut f32) {
        *is_hdr = false;
        *sdr_white_scale = 2.5;
        let Some(device) = &self.device else {
            return;
        };
        if monitor.0.is_null() {
            return;
        }
        let Ok(dxgi_device) = device.cast::<IDXGIDevice>() else {
            return;
        };
        let Ok(adapter) = (unsafe { dxgi_device.GetAdapter() }) else {
            return;
        };
        let mut i = 0u32;
        loop {
            let Ok(output) = (unsafe { adapter.EnumOutputs(i) }) else {
                break;
            };
            i += 1;
            if let Ok(output6) = output.cast::<IDXGIOutput6>() {
                if let Ok(desc1) = unsafe { output6.GetDesc1() } {
                    if desc1.Monitor == monitor {
                        *is_hdr = desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                        if *is_hdr {
                            let name = from_wide(&desc1.DeviceName);
                            *sdr_white_scale = query_monitor_sdr_white_scale(&name);
                        }
                        return;
                    }
                }
            }
        }
    }

    fn create_device(&mut self) -> Result<(), String> {
        let base_flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
        let levels = [
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
        ];
        let try_create = |driver: windows::Win32::Graphics::Direct3D::D3D_DRIVER_TYPE,
                          flags: D3D11_CREATE_DEVICE_FLAG,
                          levels_slice: &[D3D_FEATURE_LEVEL]|
         -> Option<(ID3D11Device, ID3D11DeviceContext)> {
            let mut device: Option<ID3D11Device> = None;
            let mut context: Option<ID3D11DeviceContext> = None;
            let mut selected = D3D_FEATURE_LEVEL_10_0;
            let result = unsafe {
                D3D11CreateDevice(
                    None::<&IDXGIAdapter>,
                    driver,
                    HMODULE::default(),
                    flags,
                    Some(levels_slice),
                    D3D11_SDK_VERSION,
                    Some(&mut device),
                    Some(&mut selected),
                    Some(&mut context),
                )
            };
            result.ok().and_then(|_| Some((device?, context?)))
        };

        let mut created = try_create(D3D_DRIVER_TYPE_HARDWARE, base_flags, &levels);
        if created.is_none() {
            created = try_create(D3D_DRIVER_TYPE_HARDWARE, base_flags, &levels[1..]);
        }
        if created.is_none() {
            created = try_create(
                D3D_DRIVER_TYPE_HARDWARE,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                &levels[1..],
            );
        }
        if created.is_none() {
            created = try_create(
                D3D_DRIVER_TYPE_WARP,
                D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                &levels[1..],
            );
        }
        let Some((device, context)) = created else {
            return Err("Creating the Direct3D 11 device failed.".into());
        };
        if let Ok(multithread) = device.cast::<ID3D10Multithread>() {
            unsafe {
                let _ = multithread.SetMultithreadProtected(true);
            }
        }
        self.device = Some(device);
        self.context = Some(context);
        Ok(())
    }

    fn create_swap_chain_for_target(&self, target: &mut MonitorTarget) -> Result<(), String> {
        let device = self
            .device
            .as_ref()
            .ok_or_else(|| "The Direct3D device is not available.".to_string())?;
        let dxgi_device = device
            .cast::<IDXGIDevice>()
            .map_err(|error| hresult_message("Querying the DXGI device", error.code()))?;
        let adapter = unsafe { dxgi_device.GetAdapter() }
            .map_err(|error| hresult_message("Getting the graphics adapter", error.code()))?;
        let factory: IDXGIFactory2 = unsafe { adapter.GetParent() }
            .map_err(|error| hresult_message("Getting the DXGI factory", error.code()))?;

        self.query_monitor_hdr_state(target.monitor, &mut target.is_hdr, &mut target.sdr_white_scale);

        let mut description = DXGI_SWAP_CHAIN_DESC1 {
            Width: target.width,
            Height: target.height,
            Format: if target.is_hdr {
                DXGI_FORMAT_R16G16B16A16_FLOAT
            } else {
                DXGI_FORMAT_B8G8R8A8_UNORM
            },
            Stereo: windows::core::BOOL(0),
            SampleDesc: DXGI_SAMPLE_DESC {
                Count: 1,
                Quality: 0,
            },
            BufferUsage: DXGI_USAGE_RENDER_TARGET_OUTPUT,
            BufferCount: 2,
            Scaling: DXGI_SCALING_STRETCH,
            SwapEffect: DXGI_SWAP_EFFECT_FLIP_DISCARD,
            AlphaMode: DXGI_ALPHA_MODE_IGNORE,
            Flags: 0,
        };

        let create = |desc: &DXGI_SWAP_CHAIN_DESC1| -> windows::core::Result<IDXGISwapChain1> {
            unsafe { factory.CreateSwapChainForHwnd(device, target.window, desc, None, None) }
        };
        let mut swap_chain1 = create(&description);
        if swap_chain1.is_err() && target.is_hdr {
            target.is_hdr = false;
            description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            swap_chain1 = create(&description);
        }
        let swap_chain1 = match swap_chain1 {
            Ok(chain) => chain,
            Err(error) => {
                return Err(format!(
                    "{}\n\nIf this persists, the current Windows shell may not support the WorkerW child-window presentation path.",
                    hresult_message("Creating the Direct3D swap chain", error.code())
                ))
            }
        };

        let swap_chain: IDXGISwapChain3 = swap_chain1
            .cast()
            .map_err(|error| hresult_message("Querying IDXGISwapChain3", error.code()))?;

        if target.is_hdr {
            if unsafe { swap_chain.SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709) }.is_err()
            {
                target.is_hdr = false;
            }
        } else {
            unsafe {
                let _ = swap_chain.SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
            }
        }
        let _ = unsafe { factory.MakeWindowAssociation(target.window, DXGI_MWA_NO_ALT_ENTER) };
        target.swap_chain = Some(swap_chain);
        Ok(())
    }

    fn create_render_target_for_target(&self, target: &mut MonitorTarget) -> Result<(), String> {
        let Some(swap_chain) = &target.swap_chain else {
            return Ok(());
        };
        let device = self
            .device
            .as_ref()
            .ok_or_else(|| "The Direct3D device is not available.".to_string())?;
        let back_buffer: ID3D11Texture2D = unsafe { swap_chain.GetBuffer(0) }
            .map_err(|error| hresult_message("Getting the swap-chain back buffer", error.code()))?;
        let mut view: Option<ID3D11RenderTargetView> = None;
        unsafe {
            device
                .CreateRenderTargetView(&back_buffer, None, Some(&mut view))
                .map_err(|error| {
                    hresult_message("Creating the render-target view", error.code())
                })?;
        }
        target.render_target_view =
            Some(view.ok_or_else(|| "Creating the render-target view failed.".to_string())?);
        Ok(())
    }

    fn create_pipeline(&mut self) -> Result<(), String> {
        let device = self
            .device
            .as_ref()
            .ok_or_else(|| "The Direct3D device is not available.".to_string())?;

        let compile = |entry: PCSTR, target: PCSTR| -> Result<ID3DBlob, String> {
            let mut bytecode: Option<ID3DBlob> = None;
            let mut errors: Option<ID3DBlob> = None;
            let result = unsafe {
                D3DCompile(
                    SHADER_SOURCE.as_ptr() as *const c_void,
                    SHADER_SOURCE.len(),
                    s!("LumenWall.hlsl"),
                    None,
                    None::<&windows::Win32::Graphics::Direct3D::ID3DInclude>,
                    entry,
                    target,
                    0x800, // D3DCOMPILE_ENABLE_STRICTNESS
                    0,
                    &mut bytecode,
                    Some(&mut errors),
                )
            };
            match result {
                Ok(()) => bytecode.ok_or_else(|| "Shader compilation produced no bytecode.".into()),
                Err(error) => Err(format!(
                    "Compiling the shader failed.\n{}\n{}",
                    compiler_diagnostics(errors.as_ref()),
                    hresult_message("D3DCompile", error.code())
                )),
            }
        };

        let vertex_bytecode = compile(s!("VSMain"), s!("vs_4_0"))?;
        let pixel_bytecode = compile(s!("PSMain"), s!("ps_4_0"))?;

        let make_vertex = |bytecode: &ID3DBlob| -> Result<ID3D11VertexShader, String> {
            let bytes = unsafe {
                std::slice::from_raw_parts(
                    bytecode.GetBufferPointer() as *const u8,
                    bytecode.GetBufferSize(),
                )
            };
            let mut shader: Option<ID3D11VertexShader> = None;
            unsafe {
                device
                    .CreateVertexShader(bytes, None, Some(&mut shader))
                    .map_err(|error| hresult_message("Creating the vertex shader", error.code()))?;
            }
            shader.ok_or_else(|| "Creating the vertex shader failed.".to_string())
        };
        let vertex_shader = make_vertex(&vertex_bytecode)?;

        let pixel_bytes = unsafe {
            std::slice::from_raw_parts(
                pixel_bytecode.GetBufferPointer() as *const u8,
                pixel_bytecode.GetBufferSize(),
            )
        };
        let mut pixel_shader: Option<ID3D11PixelShader> = None;
        unsafe {
            device
                .CreatePixelShader(pixel_bytes, None, Some(&mut pixel_shader))
                .map_err(|error| hresult_message("Creating the pixel shader", error.code()))?;
        }

        let mut sampler_description = D3D11_SAMPLER_DESC::default();
        sampler_description.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler_description.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler_description.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sampler_description.MinLOD = 0.0;
        sampler_description.MaxLOD = f32::MAX;
        let mut sampler_state: Option<ID3D11SamplerState> = None;
        unsafe {
            device
                .CreateSamplerState(&sampler_description, Some(&mut sampler_state))
                .map_err(|error| hresult_message("Creating the texture sampler", error.code()))?;
        }

        let buffer_description = D3D11_BUFFER_DESC {
            ByteWidth: std::mem::size_of::<FitConstants>() as u32,
            Usage: D3D11_USAGE_DEFAULT,
            BindFlags: D3D11_BIND_CONSTANT_BUFFER.0 as u32,
            CPUAccessFlags: 0,
            MiscFlags: 0,
            StructureByteStride: 0,
        };
        let mut constant_buffer: Option<ID3D11Buffer> = None;
        unsafe {
            device
                .CreateBuffer(&buffer_description, None, Some(&mut constant_buffer))
                .map_err(|error| {
                    hresult_message("Creating the fit-mode constant buffer", error.code())
                })?;
        }

        self.vertex_shader = Some(vertex_shader);
        self.pixel_shader =
            Some(pixel_shader.ok_or_else(|| "Creating the pixel shader failed.".to_string())?);
        self.sampler_state = sampler_state;
        self.fit_constant_buffer = constant_buffer;
        Ok(())
    }

    pub fn load_media(&mut self, file_path: &str) -> Result<(), String> {
        let device = self
            .device
            .as_ref()
            .ok_or_else(|| "The Direct3D renderer is not initialized.".to_string())?
            .clone();
        let context = self
            .context
            .as_ref()
            .ok_or_else(|| "The Direct3D renderer is not initialized.".to_string())?
            .clone();

        if is_video_file_path(file_path) {
            let mut video = VideoPlayer::default();
            video.set_volume(self.volume);
            video.set_muted(self.muted);
            video.open(&device, &context, file_path)?;
            self.video = Some(video);
            self.image = DecodedImage::default();
            self.gif_frame_index = 0;
            self.next_gif_frame_at = 0;
            self.content_kind = ContentKind::Video;
            self.render();
            return Ok(());
        }

        let loaded = load_image_texture(&device, file_path)?;
        self.video = None;
        self.image = loaded;
        self.gif_frame_index = 0;
        self.next_gif_frame_at = if self.image.is_animated() {
            tick_count64() + self.image.frames[0].delay_ms as u64
        } else {
            0
        };
        self.content_kind = ContentKind::Image;
        self.render();
        Ok(())
    }

    pub fn clear_media(&mut self) {
        self.video = None;
        self.image = DecodedImage::default();
        self.gif_frame_index = 0;
        self.next_gif_frame_at = 0;
        self.content_kind = ContentKind::None;

        let Some(context) = &self.context else {
            return;
        };
        let clear_color = [0.0f32, 0.0, 0.0, 1.0];
        for target in &self.targets {
            if let (Some(rtv), Some(swap_chain)) = (&target.render_target_view, &target.swap_chain) {
                if target.width > 0 && target.height > 0 {
                    unsafe {
                        context.OMSetRenderTargets(Some(&[Some(rtv.clone())]), None::<&ID3D11DepthStencilView>);
                        context.ClearRenderTargetView(rtv, &clear_color);
                        context.OMSetRenderTargets(None::<&[Option<ID3D11RenderTargetView>]>, None::<&ID3D11DepthStencilView>);
                        let _ = swap_chain.Present(1, DXGI_PRESENT(0));
                    }
                }
            }
        }
    }

    pub fn resize(&mut self, window: HWND, width: u32, height: u32) {
        if width == 0 || height == 0 {
            return;
        }
        let Some(index) = self
            .targets
            .iter()
            .position(|target| target.window == window && target.swap_chain.is_some())
        else {
            return;
        };
        if self.targets[index].width == width && self.targets[index].height == height {
            return;
        }
        let context = self.context.clone();
        let mut target = self.targets.remove(index);
        target.width = width;
        target.height = height;
        target.render_target_view = None;
        if let Some(context) = &context {
            unsafe {
                context.OMSetRenderTargets(None::<&[Option<ID3D11RenderTargetView>]>, None::<&ID3D11DepthStencilView>);
            }
        }
        let resize_ok = target.swap_chain.as_ref().map_or(false, |swap_chain| unsafe {
            swap_chain
                .ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, DXGI_SWAP_CHAIN_FLAG(0))
                .is_ok()
        });
        if !resize_ok {
            target.swap_chain = None;
            if self.create_swap_chain_for_target(&mut target).is_err() {
                self.targets.insert(index, target);
                return;
            }
        }
        if self.create_render_target_for_target(&mut target).is_err() {
            self.targets.insert(index, target);
            return;
        }
        self.targets.insert(index, target);
        self.render_target(index);
    }

    pub fn set_fit_mode(&mut self, mode: FitMode) {
        self.fit_mode = mode;
        self.render();
    }

    pub fn set_paused(&mut self, paused: bool) {
        if let Some(video) = &self.video {
            video.set_paused(paused);
        }
        if !paused && self.content_kind == ContentKind::Image && self.image.is_animated() {
            let delay = self
                .image
                .frames
                .get(self.gif_frame_index)
                .map_or(100, |frame| frame.delay_ms);
            self.next_gif_frame_at = tick_count64() + delay as u64;
        }
    }

    pub fn set_volume(&mut self, volume: f32) {
        self.volume = volume.clamp(0.0, 1.0);
        if let Some(video) = &mut self.video {
            video.set_volume(self.volume);
        }
    }

    pub fn set_muted(&mut self, muted: bool) {
        self.muted = muted;
        if let Some(video) = &mut self.video {
            video.set_muted(muted);
        }
    }

    pub fn tick(&mut self) -> bool {
        if self.content_kind == ContentKind::Video {
            let Some(video) = &mut self.video else {
                return false;
            };
            if !video.advance() {
                return false;
            }
            if video.y_view().is_none() || video.uv_view().is_none() {
                return false;
            }
            self.render();
            return true;
        }
        if self.content_kind == ContentKind::Image && self.image.is_animated() {
            let now = tick_count64();
            if now < self.next_gif_frame_at {
                return false;
            }
            self.gif_frame_index = (self.gif_frame_index + 1) % self.image.frames.len();
            self.next_gif_frame_at = now + self.image.frames[self.gif_frame_index].delay_ms as u64;
            self.render();
            return true;
        }
        false
    }

    fn render_target(&mut self, index: usize) {
        let Some(context) = self.context.clone() else {
            return;
        };
        let target = &self.targets[index];
        if target.swap_chain.is_none()
            || target.render_target_view.is_none()
            || target.width == 0
            || target.height == 0
        {
            return;
        }
        let (y_view, uv_view): (Option<ID3D11ShaderResourceView>, Option<ID3D11ShaderResourceView>) =
            match self.content_kind {
                ContentKind::Video => {
                    let Some(video) = &self.video else {
                        return;
                    };
                    (
                        video.y_view().cloned(),
                        video.uv_view().cloned(),
                    )
                }
                ContentKind::Image => (
                    self.image.frame_view(self.gif_frame_index).cloned(),
                    None,
                ),
                ContentKind::None => return,
            };
        if y_view.is_none() {
            return;
        }
        let video_mode = self.content_kind == ContentKind::Video;
        if video_mode && uv_view.is_none() {
            return;
        }

        self.update_constants_for_target(index);

        let rtv = self.targets[index].render_target_view.clone().unwrap();
        let swap_chain = self.targets[index].swap_chain.clone().unwrap();
        let width = self.targets[index].width;
        let height = self.targets[index].height;
        let clear_color = [0.0f32, 0.0, 0.0, 1.0];

        unsafe {
            context.OMSetRenderTargets(Some(&[Some(rtv.clone())]), None::<&ID3D11DepthStencilView>);
            context.ClearRenderTargetView(&rtv, &clear_color);

            let viewport = D3D11_VIEWPORT {
                TopLeftX: 0.0,
                TopLeftY: 0.0,
                Width: width as f32,
                Height: height as f32,
                MinDepth: 0.0,
                MaxDepth: 1.0,
            };
            context.RSSetViewports(Some(&[viewport]));
            context.IASetInputLayout(None::<&ID3D11InputLayout>);
            context.IASetPrimitiveTopology(
                windows::Win32::Graphics::Direct3D::D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST,
            );
            if let Some(vs) = &self.vertex_shader {
                context.VSSetShader(vs, None);
            }
            if let Some(ps) = &self.pixel_shader {
                context.PSSetShader(ps, None);
            }
            context.PSSetShaderResources(0, Some(&[y_view, uv_view]));
            if let Some(sampler) = &self.sampler_state {
                context.PSSetSamplers(0, Some(&[Some(sampler.clone())]));
            }
            if let Some(constants) = &self.fit_constant_buffer {
                context.PSSetConstantBuffers(0, Some(&[Some(constants.clone())]));
            }
            context.Draw(3, 0);
            context.PSSetShaderResources(0, Some(&[None, None]));
            context.OMSetRenderTargets(None::<&[Option<ID3D11RenderTargetView>]>, None::<&ID3D11DepthStencilView>);

            let sync_interval = if self.is_animated() { 0 } else { 1 };
            let _ = swap_chain.Present(sync_interval, DXGI_PRESENT(0));
        }
    }

    fn update_constants_for_target(&self, index: usize) {
        let Some(buffer) = &self.fit_constant_buffer else {
            return;
        };
        let Some(context) = &self.context else {
            return;
        };
        let target = &self.targets[index];
        if target.width == 0 || target.height == 0 {
            return;
        }

        let mut content_width = 0u32;
        let mut content_height = 0u32;
        let mut video_color = VideoColorInfo::default();
        if self.content_kind == ContentKind::Video {
            if let Some(video) = &self.video {
                content_width = video.width();
                content_height = video.height();
                video_color = video.color_info();
            }
        } else if self.content_kind == ContentKind::Image {
            content_width = self.image.width;
            content_height = self.image.height;
        }
        if content_width == 0 || content_height == 0 {
            return;
        }

        let image_aspect = content_width as f32 / content_height as f32;
        let viewport_aspect = target.width as f32 / target.height as f32;

        let mut constants = FitConstants {
            coverage_x: 1.0,
            coverage_y: 1.0,
            video_mode: if self.content_kind == ContentKind::Video { 1.0 } else { 0.0 },
            yuv_matrix: video_color.matrix as f32,
            full_range: if video_color.full_range { 1.0 } else { 0.0 },
            transfer_mode: video_color.transfer as f32,
            output_hdr: if target.is_hdr { 1.0 } else { 0.0 },
            sdr_white_scale: if target.is_hdr { target.sdr_white_scale } else { 1.0 },
        };
        if self.fit_mode == FitMode::Fill {
            if image_aspect > viewport_aspect {
                constants.coverage_x = image_aspect / viewport_aspect;
            } else {
                constants.coverage_y = viewport_aspect / image_aspect;
            }
        } else if image_aspect > viewport_aspect {
            constants.coverage_y = viewport_aspect / image_aspect;
        } else {
            constants.coverage_x = image_aspect / viewport_aspect;
        }
        unsafe {
            context.UpdateSubresource(
                buffer,
                0,
                None,
                &constants as *const FitConstants as *const c_void,
                0,
                0,
            );
        }
    }

    pub fn render(&mut self) {
        for index in 0..self.targets.len() {
            self.render_target(index);
        }
    }

    pub fn hdr_monitor_count(&self) -> usize {
        self.targets.iter().filter(|target| target.is_hdr).count()
    }

    pub fn is_video(&self) -> bool {
        self.content_kind == ContentKind::Video
    }

    pub fn is_animated(&self) -> bool {
        self.content_kind == ContentKind::Video
            || (self.content_kind == ContentKind::Image && self.image.is_animated())
    }

    pub fn has_audio(&self) -> bool {
        self.video.as_ref().map_or(false, |video| video.has_audio())
    }

    pub fn monitor_count(&self) -> usize {
        self.targets.len()
    }

    pub fn device(&self) -> Option<&ID3D11Device> {
        self.device.as_ref()
    }
}
