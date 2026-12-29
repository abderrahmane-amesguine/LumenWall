use crate::util::{hresult_message, pcwstr, wide};
use std::ffi::c_void;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};
use windows::core::{Interface, GUID};
use windows::Win32::Foundation::{HWND, LPARAM, WPARAM};
use windows::Win32::Graphics::Direct3D::D3D11_SRV_DIMENSION_TEXTURE2D;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Media::Audio::*;
use windows::Win32::Media::MediaFoundation::*;
use windows::Win32::System::Com::{
    CoCreateInstance, CoInitializeEx, CoTaskMemFree, CoUninitialize, CLSCTX_ALL, COINIT_MULTITHREADED,
};

const FRAME_SLOT_COUNT: usize = 4;
const RESYNC_THRESHOLD_100NS: i64 = 2_500_000; // 250 ms
const MAX_WAIT_100NS: i64 = 10_000_000; // 1 s

fn video_stream() -> u32 {
    MF_SOURCE_READER_FIRST_VIDEO_STREAM.0 as u32
}
fn audio_stream() -> u32 {
    MF_SOURCE_READER_FIRST_AUDIO_STREAM.0 as u32
}
fn any_stream() -> u32 {
    MF_SOURCE_READER_ANY_STREAM.0 as u32
}
fn all_streams() -> u32 {
    MF_SOURCE_READER_ALL_STREAMS.0 as u32
}

#[derive(Clone, Copy, Default, Debug)]
pub struct VideoColorInfo {
    pub matrix: i32,          // 0 = BT.709, 1 = BT.601, 2 = BT.2020
    pub full_range: bool,     // true = 0..255, false = 16..235
    pub transfer: i32,        // 0 = SDR, 1 = PQ (ST 2084), 2 = HLG
    pub bt2020_primaries: bool,
}

fn extract_color_info(media_type: &IMFMediaType, height: u32) -> VideoColorInfo {
    let mut info = VideoColorInfo::default();
    unsafe {
        if let Ok(matrix) = media_type.GetUINT32(&MF_MT_YUV_MATRIX) {
            if matrix == MFVideoTransferMatrix_BT601.0 as u32 {
                info.matrix = 1;
            } else if matrix == MFVideoTransferMatrix_BT2020_10.0 as u32
                || matrix == MFVideoTransferMatrix_BT2020_12.0 as u32
            {
                info.matrix = 2;
                info.bt2020_primaries = true;
            } else {
                info.matrix = 0;
            }
        } else if height > 0 && height < 720 {
            info.matrix = 1;
        }

        if let Ok(range) = media_type.GetUINT32(&MF_MT_VIDEO_NOMINAL_RANGE) {
            info.full_range = range == MFNominalRange_0_255.0 as u32;
        }

        if let Ok(transfer) = media_type.GetUINT32(&MF_MT_TRANSFER_FUNCTION) {
            if transfer == MFVideoTransFunc_2084.0 as u32 {
                info.transfer = 1;
            } else if transfer == MFVideoTransFunc_HLG.0 as u32 {
                info.transfer = 2;
            }
        }

        if let Ok(primaries) = media_type.GetUINT32(&MF_MT_VIDEO_PRIMARIES) {
            if primaries == MFVideoPrimaries_BT2020.0 as u32 {
                info.bt2020_primaries = true;
                if info.matrix == 0 {
                    info.matrix = 2;
                }
            }
        }
    }
    info
}

#[derive(Clone)]
struct Frame {
    y_view: Option<ID3D11ShaderResourceView>,
    uv_view: Option<ID3D11ShaderResourceView>,
    width: u32,
    height: u32,
    slot: i32,
}

impl Default for Frame {
    fn default() -> Self {
        Self {
            y_view: None,
            uv_view: None,
            width: 0,
            height: 0,
            slot: -1,
        }
    }
}

struct SharedFrameState {
    shared_frame: Frame,
    frame_counter: u64,
    ready: bool,
    init_succeeded: bool,
    init_error: String,
}

struct Shared {
    device: ID3D11Device,
    context: ID3D11DeviceContext,
    state: Mutex<SharedFrameState>,
    condition: Condvar,
    stop: AtomicBool,
    paused: AtomicBool,
    has_audio: AtomicBool,
    volume_bits: AtomicU32,
    muted: AtomicBool,
    width: AtomicU32,
    height: AtomicU32,
    color: Mutex<VideoColorInfo>,
    held_slot: AtomicI32,
}

// The COM objects held here are only touched under the synchronization rules
// mirrored from the original implementation (D3D11 device is multithread-protected).
unsafe impl Send for Shared {}
unsafe impl Sync for Shared {}

struct FrameSlot {
    texture: ID3D11Texture2D,
    y_view: ID3D11ShaderResourceView,
    uv_view: ID3D11ShaderResourceView,
    width: u32,
    height: u32,
    format: DXGI_FORMAT,
}

struct AudioState {
    enumerator: Option<IMMDeviceEnumerator>,
    device: Option<IMMDevice>,
    client: Option<IAudioClient>,
    render_client: Option<IAudioRenderClient>,
    buffer_frames: u32,
    channels: u32,
    sample_rate: u32,
    started: bool,
    ended: bool,
}

impl Default for AudioState {
    fn default() -> Self {
        Self {
            enumerator: None,
            device: None,
            client: None,
            render_client: None,
            buffer_frames: 0,
            channels: 0,
            sample_rate: 0,
            started: false,
            ended: false,
        }
    }
}

struct WorkerState {
    shared: Arc<Shared>,
    device: ID3D11Device,
    context: ID3D11DeviceContext,
    device_manager: Option<IMFDXGIDeviceManager>,
    reset_token: u32,
    reader: Option<IMFSourceReader>,
    path: String,
    pending_sample: Option<IMFSample>,
    pending_timestamp: i64,
    playback_time: i64,
    last_tick: Instant,
    frame_slots: Vec<FrameSlot>,
    next_slot: usize,
    last_published_slot: i32,
    audio: AudioState,
}

unsafe impl Send for WorkerState {}

impl WorkerState {
    fn shutdown_audio(&mut self) {
        if let Some(client) = &self.audio.client {
            unsafe {
                if self.audio.started {
                    let _ = client.Stop();
                }
                let _ = client.Reset();
            }
        }
        self.audio = AudioState::default();
        self.shared.has_audio.store(false, Ordering::SeqCst);
    }

    fn release_reader(&mut self) {
        self.pending_sample = None;
        self.reader = None;
        self.device_manager = None;
        self.reset_token = 0;
    }

    fn release_frame_slots(&mut self) {
        self.frame_slots.clear();
        self.next_slot = 0;
        self.last_published_slot = -1;
        self.shared.held_slot.store(-1, Ordering::SeqCst);
    }

    fn publish_frame(&mut self, frame: Frame) {
        let slot = frame.slot;
        {
            let mut state = self.shared.state.lock().unwrap();
            state.shared_frame = frame;
            state.frame_counter += 1;
        }
        self.last_published_slot = slot;
        self.shared.condition.notify_all();
    }

    fn initialize_audio_stream(&mut self) {
        self.shared.has_audio.store(false, Ordering::SeqCst);
        self.audio.ended = false;
        let Some(reader) = self.reader.clone() else {
            return;
        };
        unsafe {
            let Ok(_native_audio) = reader.GetNativeMediaType(audio_stream(), 0) else {
                return;
            };

            let Ok(enumerator) = CoCreateInstance::<_, IMMDeviceEnumerator>(
                &MMDeviceEnumerator,
                None,
                CLSCTX_ALL,
            ) else {
                return;
            };
            self.audio.enumerator = Some(enumerator.clone());
            let Ok(device) = enumerator.GetDefaultAudioEndpoint(eRender, eConsole) else {
                self.shutdown_audio();
                return;
            };
            self.audio.device = Some(device.clone());
            let Ok(client) = device.Activate::<IAudioClient>(CLSCTX_ALL, None) else {
                self.shutdown_audio();
                return;
            };
            self.audio.client = Some(client.clone());

            let Ok(mix_format) = client.GetMixFormat() else {
                self.shutdown_audio();
                return;
            };
            let sample_rate = (*mix_format).nSamplesPerSec;
            let channels = (*mix_format).nChannels as u32;
            CoTaskMemFree(Some(mix_format as *const c_void));
            if sample_rate == 0 || channels == 0 {
                self.shutdown_audio();
                return;
            }

            let target_format = WAVEFORMATEX {
                wFormatTag: 3, // WAVE_FORMAT_IEEE_FLOAT
                nChannels: channels as u16,
                nSamplesPerSec: sample_rate,
                nAvgBytesPerSec: sample_rate * channels * 4,
                nBlockAlign: (channels * 4) as u16,
                wBitsPerSample: 32,
                cbSize: 0,
            };

            // 150 ms shared-mode buffer with automatic format conversion.
            let buffer_duration: i64 = 1_500_000;
            let stream_flags =
                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            if client
                .Initialize(
                    AUDCLNT_SHAREMODE_SHARED,
                    stream_flags,
                    buffer_duration,
                    0,
                    &target_format,
                    None,
                )
                .is_err()
            {
                self.shutdown_audio();
                return;
            }

            let Ok(buffer_frames) = client.GetBufferSize() else {
                self.shutdown_audio();
                return;
            };
            if buffer_frames == 0 {
                self.shutdown_audio();
                return;
            }
            let Ok(render_client) = client.GetService::<IAudioRenderClient>() else {
                self.shutdown_audio();
                return;
            };

            let mf_audio_type = match MFCreateMediaType() {
                Ok(value) => value,
                Err(_) => {
                    self.shutdown_audio();
                    return;
                }
            };
            let format_ok = MFInitMediaTypeFromWaveFormatEx(
                &mf_audio_type,
                &target_format,
                std::mem::size_of::<WAVEFORMATEX>() as u32,
            )
            .is_ok();
            if !format_ok
                || reader.SetStreamSelection(audio_stream(), true).is_err()
                || reader
                    .SetCurrentMediaType(audio_stream(), None, &mf_audio_type)
                    .is_err()
            {
                let _ = reader.SetStreamSelection(audio_stream(), false);
                self.shutdown_audio();
                return;
            }

            if client.Start().is_err() {
                let _ = reader.SetStreamSelection(audio_stream(), false);
                self.shutdown_audio();
                return;
            }

            self.audio.render_client = Some(render_client);
            self.audio.buffer_frames = buffer_frames;
            self.audio.channels = channels;
            self.audio.sample_rate = sample_rate;
            self.audio.started = true;
            self.shared.has_audio.store(true, Ordering::SeqCst);
        }
    }

    fn write_audio_sample(&mut self, sample: &IMFSample) {
        if self.audio.client.is_none()
            || self.audio.render_client.is_none()
            || self.audio.channels == 0
            || self.audio.buffer_frames == 0
        {
            return;
        }
        unsafe {
            let Ok(buffer) = sample.ConvertToContiguousBuffer() else {
                return;
            };
            let mut data: *mut u8 = std::ptr::null_mut();
            let mut byte_length: u32 = 0;
            if buffer
                .Lock(&mut data, None, Some(&mut byte_length))
                .is_err()
                || data.is_null()
                || byte_length == 0
            {
                return;
            }

            let channels = self.audio.channels;
            let frame_bytes = channels * 4;
            let total_frames = byte_length / frame_bytes;
            let src_floats = std::slice::from_raw_parts(
                data as *const f32,
                total_frames as usize * channels as usize,
            );
            let mut offset_frames: u32 = 0;
            let client = self.audio.client.as_ref().unwrap();
            let render_client = self.audio.render_client.as_ref().unwrap();

            while offset_frames < total_frames
                && !self.shared.stop.load(Ordering::SeqCst)
                && !self.shared.paused.load(Ordering::SeqCst)
            {
                let Ok(padding) = client.GetCurrentPadding() else {
                    break;
                };
                let available = self.audio.buffer_frames.saturating_sub(padding);
                if available == 0 {
                    std::thread::sleep(Duration::from_millis(5));
                    continue;
                }
                let chunk = available.min(total_frames - offset_frames);
                let Ok(dst) = render_client.GetBuffer(chunk) else {
                    break;
                };
                if dst.is_null() {
                    break;
                }
                let muted = self.shared.muted.load(Ordering::SeqCst);
                let gain = if muted {
                    0.0
                } else {
                    f32::from_bits(self.shared.volume_bits.load(Ordering::SeqCst)).clamp(0.0, 1.0)
                };
                if muted || gain <= 0.0001 {
                    let _ = render_client.ReleaseBuffer(chunk, AUDCLNT_BUFFERFLAGS_SILENT.0 as u32);
                } else {
                    let sample_count = chunk as usize * channels as usize;
                    let dst_floats = std::slice::from_raw_parts_mut(dst as *mut f32, sample_count);
                    let start = offset_frames as usize * channels as usize;
                    let chunk_src = &src_floats[start..start + sample_count];
                    if gain >= 0.999 {
                        dst_floats.copy_from_slice(chunk_src);
                    } else {
                        for (dst_value, src_value) in dst_floats.iter_mut().zip(chunk_src.iter()) {
                            *dst_value = *src_value * gain;
                        }
                    }
                    let _ = render_client.ReleaseBuffer(chunk, 0);
                }
                offset_frames += chunk;
            }
            let _ = buffer.Unlock();
        }
    }

    fn fill_pending(&mut self) -> bool {
        if self.reader.is_none() {
            return false;
        }
        if self.pending_sample.is_some() {
            return true;
        }
        let read_any = self.shared.has_audio.load(Ordering::SeqCst) && !self.audio.ended;
        let request_stream = if read_any {
            any_stream()
        } else {
            video_stream()
        };
        let reader = self.reader.clone().unwrap();
        for _attempt in 0..96 {
            if self.shared.stop.load(Ordering::SeqCst) {
                return false;
            }
            let mut stream_index: u32 = 0;
            let mut flags: u32 = 0;
            let mut timestamp: i64 = 0;
            let mut sample: Option<IMFSample> = None;
            let hr = unsafe {
                reader.ReadSample(
                    request_stream,
                    0,
                    Some(&mut stream_index),
                    Some(&mut flags),
                    Some(&mut timestamp),
                    Some(&mut sample),
                )
            };
            if hr.is_err() {
                return false;
            }

            let mut is_audio_sample = false;
            if read_any {
                if let Ok(stream_type) = unsafe { reader.GetCurrentMediaType(stream_index) } {
                    if let Ok(major_type) = unsafe { stream_type.GetGUID(&MF_MT_MAJOR_TYPE) } {
                        is_audio_sample = major_type == MFMediaType_Audio;
                    }
                }
            }

            if (flags as i32 & MF_SOURCE_READERF_ENDOFSTREAM.0) != 0 {
                if is_audio_sample {
                    self.audio.ended = true;
                    continue;
                }
                // Video reached EOS: signal the worker loop to reopen the clip for seamless looping.
                self.shutdown_audio();
                self.release_reader();
                self.playback_time = 0;
                self.last_tick = Instant::now();
                return false;
            }

            if let Some(sample) = sample {
                if is_audio_sample {
                    self.write_audio_sample(&sample);
                    continue;
                }
                self.pending_sample = Some(sample);
                self.pending_timestamp = timestamp;
                return true;
            }
        }
        false
    }

    fn create_plane_views(&self, texture: &ID3D11Texture2D, format: DXGI_FORMAT) -> Result<(ID3D11ShaderResourceView, ID3D11ShaderResourceView), String> {
        let is10bit = format == DXGI_FORMAT_P010;
        let make_view = |view_format: DXGI_FORMAT| -> Result<ID3D11ShaderResourceView, String> {
            let view_description = D3D11_SHADER_RESOURCE_VIEW_DESC {
                Format: view_format,
                ViewDimension: D3D11_SRV_DIMENSION_TEXTURE2D,
                Anonymous: D3D11_SHADER_RESOURCE_VIEW_DESC_0 {
                    Texture2D: D3D11_TEX2D_SRV {
                        MostDetailedMip: 0,
                        MipLevels: 1,
                    },
                },
            };
            let mut view: Option<ID3D11ShaderResourceView> = None;
            unsafe {
                self.device
                    .CreateShaderResourceView(texture, Some(&view_description), Some(&mut view))
                    .map_err(|error| hresult_message("Creating the video plane texture view", error.code()))?;
            }
            view.ok_or_else(|| "Creating the video plane texture view failed.".to_string())
        };
        let y_view = make_view(if is10bit {
            DXGI_FORMAT_R16_UNORM
        } else {
            DXGI_FORMAT_R8_UNORM
        })?;
        let uv_view = make_view(if is10bit {
            DXGI_FORMAT_R16G16_UNORM
        } else {
            DXGI_FORMAT_R8G8_UNORM
        })?;
        Ok((y_view, uv_view))
    }

    fn ensure_frame_slots(&mut self, source: &ID3D11Texture2D) -> Result<(), String> {
        let mut source_description = D3D11_TEXTURE2D_DESC::default();
        unsafe { source.GetDesc(&mut source_description) };
        if let Some(first) = self.frame_slots.first() {
            if first.width == source_description.Width
                && first.height == source_description.Height
                && first.format == source_description.Format
            {
                return Ok(());
            }
        }
        self.release_frame_slots();

        let description = D3D11_TEXTURE2D_DESC {
            Width: source_description.Width,
            Height: source_description.Height,
            MipLevels: 1,
            ArraySize: 1,
            Format: source_description.Format,
            SampleDesc: DXGI_SAMPLE_DESC {
                Count: 1,
                Quality: 0,
            },
            Usage: D3D11_USAGE_DEFAULT,
            BindFlags: D3D11_BIND_SHADER_RESOURCE.0 as u32,
            CPUAccessFlags: 0,
            MiscFlags: 0,
        };
        for _ in 0..FRAME_SLOT_COUNT {
            let mut texture: Option<ID3D11Texture2D> = None;
            let result = unsafe {
                self.device
                    .CreateTexture2D(&description, None, Some(&mut texture))
            };
            if let Err(error) = result {
                self.release_frame_slots();
                return Err(hresult_message("Creating the GPU video frame texture", error.code()));
            }
            let Some(texture) = texture else {
                self.release_frame_slots();
                return Err("Creating the GPU video frame texture failed.".into());
            };
            let (y_view, uv_view) = match self.create_plane_views(&texture, description.Format) {
                Ok(views) => views,
                Err(error) => {
                    self.release_frame_slots();
                    return Err(error);
                }
            };
            self.frame_slots.push(FrameSlot {
                texture,
                y_view,
                uv_view,
                width: description.Width,
                height: description.Height,
                format: description.Format,
            });
        }
        self.next_slot = 0;
        self.last_published_slot = -1;
        self.shared.held_slot.store(-1, Ordering::SeqCst);
        Ok(())
    }

    fn create_frame_from_sample(&mut self, sample: &IMFSample) -> Result<Frame, String> {
        unsafe {
            let buffer = sample
                .GetBufferByIndex(0)
                .map_err(|error| hresult_message("Reading the decoded video frame buffer", error.code()))?;
            let dxgi_buffer: IMFDXGIBuffer = buffer
                .cast()
                .map_err(|_| "The decoded video frame is not a Direct3D texture buffer.".to_string())?;

            let mut raw_resource: *mut c_void = std::ptr::null_mut();
            dxgi_buffer
                .GetResource(&ID3D11Texture2D::IID, &mut raw_resource)
                .map_err(|error| hresult_message("Opening the decoded Direct3D texture", error.code()))?;
            if raw_resource.is_null() {
                return Err("Opening the decoded Direct3D texture failed.".into());
            }
            let texture: ID3D11Texture2D = Interface::from_raw(raw_resource);

            let mut description = D3D11_TEXTURE2D_DESC::default();
            texture.GetDesc(&mut description);
            if (description.Format != DXGI_FORMAT_NV12 && description.Format != DXGI_FORMAT_P010)
                || description.Width == 0
                || description.Height == 0
            {
                return Err(format!(
                    "The decoded frame is not an NV12/P010 Direct3D texture. (format {}, {}x{})",
                    description.Format.0, description.Width, description.Height
                ));
            }

            let subresource_index = dxgi_buffer
                .GetSubresourceIndex()
                .map_err(|error| hresult_message("Reading the decoded texture slice", error.code()))?;
            if subresource_index >= description.ArraySize {
                return Err(format!(
                    "The decoded video texture slice is out of range. (slice {}, array size {})",
                    subresource_index, description.ArraySize
                ));
            }

            self.ensure_frame_slots(&texture)?;

            let held = self.shared.held_slot.load(Ordering::SeqCst);
            let mut chosen: i32 = -1;
            for i in 0..FRAME_SLOT_COUNT {
                let candidate = ((self.next_slot + i) % FRAME_SLOT_COUNT) as i32;
                if candidate != held && candidate != self.last_published_slot {
                    chosen = candidate;
                    break;
                }
            }
            if chosen < 0 {
                chosen = self.next_slot as i32;
            }
            self.next_slot = ((chosen as usize) + 1) % FRAME_SLOT_COUNT;

            let slot = &self.frame_slots[chosen as usize];
            self.context.CopySubresourceRegion(
                &slot.texture,
                0,
                0,
                0,
                0,
                &texture,
                subresource_index,
                None,
            );
            Ok(Frame {
                y_view: Some(slot.y_view.clone()),
                uv_view: Some(slot.uv_view.clone()),
                width: slot.width,
                height: slot.height,
                slot: chosen,
            })
        }
    }

    fn try_open_variant(&mut self, path: &str, advanced_processing: bool) -> Result<(), String> {
        self.shutdown_audio();
        self.release_reader();

        unsafe {
            let mut attributes: Option<IMFAttributes> = None;
            MFCreateAttributes(&mut attributes, 4)
                .map_err(|error| hresult_message("Creating Media Foundation attributes", error.code()))?;
            let attributes = attributes.ok_or_else(|| "Creating Media Foundation attributes failed.".to_string())?;

            let mut reset_token: u32 = 0;
            let mut device_manager: Option<IMFDXGIDeviceManager> = None;
            MFCreateDXGIDeviceManager(&mut reset_token, &mut device_manager)
                .map_err(|error| hresult_message("Creating the DXGI device manager", error.code()))?;
            let device_manager = device_manager
                .ok_or_else(|| "Creating the DXGI device manager failed.".to_string())?;
            device_manager
                .ResetDevice(&self.device, reset_token)
                .map_err(|error| hresult_message("Attaching Media Foundation to Direct3D", error.code()))?;
            attributes
                .SetUnknown(&MF_SOURCE_READER_D3D_MANAGER, &device_manager)
                .map_err(|error| hresult_message("Configuring the D3D11 video decoder", error.code()))?;
            self.device_manager = Some(device_manager);
            self.reset_token = reset_token;

            if advanced_processing {
                let _ = attributes.SetUINT32(&MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, 1);
                let _ = attributes.SetUINT32(&MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, 1);
            }

            let path_w = wide(path);
            let reader = MFCreateSourceReaderFromURL(pcwstr(&path_w), &attributes)
                .map_err(|error| hresult_message("Opening the video file", error.code()))?;
            self.reader = Some(reader.clone());

            let fail = |ws: &mut Self, message: String| -> Result<(), String> {
                ws.release_reader();
                Err(message)
            };

            if let Err(error) = reader.SetStreamSelection(all_streams(), false) {
                return fail(self, hresult_message("Preparing the video stream", error.code()));
            }
            if reader.SetStreamSelection(video_stream(), true).is_err() {
                return fail(
                    self,
                    "This file does not contain a readable video stream.".into(),
                );
            }

            let native_type = match reader.GetNativeMediaType(video_stream(), 0) {
                Ok(value) => value,
                Err(error) => {
                    return fail(self, hresult_message("Reading the video format", error.code()))
                }
            };

            let frame_size = native_type.GetUINT64(&MF_MT_FRAME_SIZE).unwrap_or(0);
            let frame_width = (frame_size >> 32) as u32;
            let frame_height = (frame_size & 0xFFFF_FFFF) as u32;
            if frame_width == 0 || frame_height == 0 {
                return fail(self, "The video has invalid dimensions.".into());
            }

            let par_value = native_type
                .GetUINT64(&MF_MT_PIXEL_ASPECT_RATIO)
                .unwrap_or(0);
            let mut par_numerator = (par_value >> 32) as u32;
            let mut par_denominator = (par_value & 0xFFFF_FFFF) as u32;
            if par_numerator == 0 || par_denominator == 0 {
                par_numerator = 1;
                par_denominator = 1;
            }

            let native_color = extract_color_info(&native_type, frame_height);
            let native_subtype = native_type.GetGUID(&MF_MT_SUBTYPE).unwrap_or(GUID::zeroed());
            let prefer_p010 =
                native_color.transfer != 0 || native_subtype == MFVideoFormat_P010;

            let select_format = |subtype: &GUID, include_geometry: bool| -> windows::core::Result<()> {
                let output_type = MFCreateMediaType()?;
                output_type.SetGUID(&MF_MT_MAJOR_TYPE, &MFMediaType_Video)?;
                output_type.SetGUID(&MF_MT_SUBTYPE, subtype)?;
                if include_geometry {
                    output_type.SetUINT64(
                        &MF_MT_FRAME_SIZE,
                        ((frame_width as u64) << 32) | frame_height as u64,
                    )?;
                    output_type.SetUINT64(
                        &MF_MT_PIXEL_ASPECT_RATIO,
                        ((par_numerator as u64) << 32) | par_denominator as u64,
                    )?;
                }
                reader.SetCurrentMediaType(video_stream(), None, &output_type)
            };

            let mut hr = if prefer_p010 {
                let mut result = select_format(&MFVideoFormat_P010, true);
                if result.is_err() {
                    result = select_format(&MFVideoFormat_P010, false);
                }
                if result.is_err() {
                    result = select_format(&MFVideoFormat_NV12, true);
                }
                if result.is_err() {
                    result = select_format(&MFVideoFormat_NV12, false);
                }
                result
            } else {
                let mut result = select_format(&MFVideoFormat_NV12, true);
                if result.is_err() {
                    result = select_format(&MFVideoFormat_NV12, false);
                }
                result
            };
            if let Err(error) = &hr {
                return fail(
                    self,
                    hresult_message("Selecting GPU NV12/P010 video output", error.code()),
                );
            }
            let _ = &mut hr;

            let mut display_width = frame_width;
            let mut display_height = frame_height;
            let mut actual_par_numerator = par_numerator;
            let mut actual_par_denominator = par_denominator;
            let mut resolved_color = native_color;
            if let Ok(current_type) = reader.GetCurrentMediaType(video_stream()) {
                let current_size = current_type.GetUINT64(&MF_MT_FRAME_SIZE).unwrap_or(0);
                let actual_width = (current_size >> 32) as u32;
                let actual_height = (current_size & 0xFFFF_FFFF) as u32;
                if actual_width != 0 && actual_height != 0 {
                    display_width = actual_width;
                    display_height = actual_height;
                }
                let current_par = current_type
                    .GetUINT64(&MF_MT_PIXEL_ASPECT_RATIO)
                    .unwrap_or(0);
                let par_n = (current_par >> 32) as u32;
                let par_d = (current_par & 0xFFFF_FFFF) as u32;
                if par_n != 0 && par_d != 0 {
                    actual_par_numerator = par_n;
                    actual_par_denominator = par_d;
                }
                let current_color = extract_color_info(&current_type, display_height);
                if current_color.transfer != 0 {
                    resolved_color.transfer = current_color.transfer;
                }
                if current_color.bt2020_primaries {
                    resolved_color.bt2020_primaries = true;
                }
                if current_color.matrix != 0 {
                    resolved_color.matrix = current_color.matrix;
                }
                if current_color.full_range {
                    resolved_color.full_range = true;
                }
            }

            *self.shared.color.lock().unwrap() = resolved_color;

            let aspect_adjusted_width = ((display_width as u64 * actual_par_numerator as u64
                + (actual_par_denominator / 2) as u64)
                / actual_par_denominator as u64)
                .max(1) as u32;
            self.shared
                .width
                .store(aspect_adjusted_width, Ordering::SeqCst);
            self.shared.height.store(display_height, Ordering::SeqCst);

            self.initialize_audio_stream();
            Ok(())
        }
    }

    fn worker_initialize(&mut self, path: &str) -> Result<(), String> {
        let mut first_error: Option<String> = None;
        match self.try_open_variant(path, false) {
            Ok(()) => return Ok(()),
            Err(error) => first_error = Some(error),
        }
        match self.try_open_variant(path, true) {
            Ok(()) => return Ok(()),
            Err(error) => {
                if !error.is_empty() {
                    first_error = Some(error);
                }
            }
        }
        self.shutdown_audio();
        self.release_reader();
        Err(first_error
            .filter(|message| !message.is_empty())
            .unwrap_or_else(|| "GPU video decoding is not available for this video.".into()))
    }

    fn worker_main_loop(&mut self) {
        // First frame is already published by the caller before this loop starts.
        while !self.shared.stop.load(Ordering::SeqCst) {
            if self.shared.paused.load(Ordering::SeqCst) {
                if let Some(client) = &self.audio.client {
                    if self.audio.started {
                        unsafe {
                            let _ = client.Stop();
                        }
                        self.audio.started = false;
                    }
                }
                let mut state = self.shared.state.lock().unwrap();
                let pause_start = Instant::now();
                while !self.shared.stop.load(Ordering::SeqCst)
                    && self.shared.paused.load(Ordering::SeqCst)
                {
                    state = self.shared.condition.wait(state).unwrap();
                }
                let pause_elapsed = pause_start.elapsed();
                drop(state);
                if self.shared.stop.load(Ordering::SeqCst) {
                    break;
                }
                self.last_tick += pause_elapsed;
                if let Some(client) = &self.audio.client {
                    if !self.audio.started && unsafe { client.Start() }.is_ok() {
                        self.audio.started = true;
                    }
                }
                continue;
            }

            let mut reopened = false;
            if self.pending_sample.is_none() {
                if self.reader.is_none() {
                    let path = self.path.clone();
                    if self.worker_initialize(&path).is_err() {
                        let state = self.shared.state.lock().unwrap();
                        let _ = self.shared.condition.wait_timeout(state, Duration::from_millis(100));
                        continue;
                    }
                    self.playback_time = 0;
                    self.last_tick = Instant::now();
                    reopened = true;
                }
                if !self.fill_pending() {
                    if self.shared.stop.load(Ordering::SeqCst) {
                        break;
                    }
                    if self.reader.is_none() {
                        continue;
                    }
                    let state = self.shared.state.lock().unwrap();
                    let _ = self.shared.condition.wait_timeout(state, Duration::from_millis(10));
                    continue;
                }
                if reopened {
                    self.playback_time = self.pending_timestamp;
                    self.last_tick = Instant::now();
                }
            }

            let mut ready_to_publish = true;
            loop {
                if self.shared.stop.load(Ordering::SeqCst)
                    || self.shared.paused.load(Ordering::SeqCst)
                {
                    ready_to_publish = false;
                    break;
                }
                let media_time = self.playback_time
                    + (self.last_tick.elapsed().as_nanos() / 100) as i64;
                if self.pending_timestamp <= media_time {
                    break;
                }
                let remaining =
                    (self.pending_timestamp - media_time).min(MAX_WAIT_100NS);
                let state = self.shared.state.lock().unwrap();
                let _ = self.shared.condition.wait_timeout(
                    state,
                    Duration::from_nanos(remaining as u64 * 100),
                );
            }
            if !ready_to_publish {
                continue;
            }

            let Some(sample) = self.pending_sample.clone() else {
                continue;
            };
            let frame = match self.create_frame_from_sample(&sample) {
                Ok(frame) => frame,
                Err(_) => {
                    self.pending_sample = None;
                    continue;
                }
            };

            let publish_now = Instant::now();
            let current_media = self.playback_time
                + (publish_now.duration_since(self.last_tick).as_nanos() / 100) as i64;
            if current_media - self.pending_timestamp > RESYNC_THRESHOLD_100NS {
                self.playback_time = self.pending_timestamp;
                self.last_tick = publish_now;
            }

            self.publish_frame(frame);
            self.pending_sample = None;

            // Decode one frame ahead while the previous frame is being rendered.
            self.fill_pending();
        }
        self.shutdown_audio();
        self.release_reader();
    }
}

fn worker_entry(mut worker: WorkerState) {
    let com_result = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
    let com_initialized = com_result.is_ok();

    let path = worker.path.clone();
    let mut error = String::new();
    let mut ok = match worker.worker_initialize(&path) {
        Ok(()) => true,
        Err(message) => {
            error = message;
            false
        }
    };

    let mut first_frame: Option<Frame> = None;
    if ok {
        if !worker.fill_pending() || worker.pending_sample.is_none() {
            ok = false;
            error = "This video does not contain decodable GPU frames.".into();
        } else {
            let sample = worker.pending_sample.clone().unwrap();
            match worker.create_frame_from_sample(&sample) {
                Ok(frame) => first_frame = Some(frame),
                Err(message) => {
                    ok = false;
                    error = if message.is_empty() {
                        "Windows did not provide a Direct3D frame for this video.".into()
                    } else {
                        message
                    };
                }
            }
        }
    }

    if ok {
        worker.playback_time = worker.pending_timestamp;
        worker.last_tick = Instant::now();
        worker.pending_sample = None;
        worker.publish_frame(first_frame.unwrap());
        // Prime the read-ahead slot with the next frame.
        worker.fill_pending();
    }

    {
        let mut state = worker.shared.state.lock().unwrap();
        state.init_succeeded = ok;
        state.init_error = if ok { String::new() } else { error };
        state.ready = true;
    }
    worker.shared.condition.notify_all();

    if ok {
        worker.worker_main_loop();
    } else {
        worker.shutdown_audio();
        worker.release_reader();
    }
    if com_initialized {
        unsafe { CoUninitialize() };
    }
}

pub struct VideoPlayer {
    shared: Option<Arc<Shared>>,
    worker: Option<std::thread::JoinHandle<()>>,
    current_frame: Frame,
    consumed_frame_counter: u64,
    volume: f32,
    muted: bool,
}

unsafe impl Send for VideoPlayer {}
unsafe impl Sync for VideoPlayer {}

impl Default for VideoPlayer {
    fn default() -> Self {
        Self {
            shared: None,
            worker: None,
            current_frame: Frame::default(),
            consumed_frame_counter: 0,
            volume: 0.7,
            muted: false,
        }
    }
}

impl Drop for VideoPlayer {
    fn drop(&mut self) {
        self.close();
    }
}

impl VideoPlayer {
    pub fn open(
        &mut self,
        device: &ID3D11Device,
        context: &ID3D11DeviceContext,
        path: &str,
    ) -> Result<(), String> {
        self.close();

        let shared = Arc::new(Shared {
            device: device.clone(),
            context: context.clone(),
            state: Mutex::new(SharedFrameState {
                shared_frame: Frame::default(),
                frame_counter: 0,
                ready: false,
                init_succeeded: false,
                init_error: String::new(),
            }),
            condition: Condvar::new(),
            stop: AtomicBool::new(false),
            paused: AtomicBool::new(false),
            has_audio: AtomicBool::new(false),
            volume_bits: AtomicU32::new(self.volume.clamp(0.0, 1.0).to_bits()),
            muted: AtomicBool::new(self.muted),
            width: AtomicU32::new(0),
            height: AtomicU32::new(0),
            color: Mutex::new(VideoColorInfo::default()),
            held_slot: AtomicI32::new(-1),
        });

        let worker_state = WorkerState {
            shared: Arc::clone(&shared),
            device: device.clone(),
            context: context.clone(),
            device_manager: None,
            reset_token: 0,
            reader: None,
            path: path.to_string(),
            pending_sample: None,
            pending_timestamp: 0,
            playback_time: 0,
            last_tick: Instant::now(),
            frame_slots: Vec::new(),
            next_slot: 0,
            last_published_slot: -1,
            audio: AudioState::default(),
        };

        self.shared = Some(Arc::clone(&shared));
        self.consumed_frame_counter = 0;
        self.current_frame = Frame::default();
        self.worker = Some(std::thread::spawn(move || worker_entry(worker_state)));

        let mut succeeded = false;
        let mut init_error = String::new();
        {
            let mut state = shared.state.lock().unwrap();
            while !state.ready {
                state = shared.condition.wait(state).unwrap();
            }
            succeeded = state.init_succeeded;
            if !succeeded {
                init_error = if state.init_error.is_empty() {
                    "Windows could not open this video with GPU decoding.".into()
                } else {
                    state.init_error.clone()
                };
            }
        }

        if !succeeded {
            self.close();
            return Err(init_error);
        }

        // Latch the already-decoded first frame so the renderer has plane views
        // immediately after LoadMedia returns.
        self.advance();
        Ok(())
    }

    pub fn close(&mut self) {
        if let Some(shared) = self.shared.take() {
            shared.stop.store(true, Ordering::SeqCst);
            shared.paused.store(false, Ordering::SeqCst);
            shared.condition.notify_all();
            if let Some(worker) = self.worker.take() {
                let _ = worker.join();
            }
            let mut state = shared.state.lock().unwrap();
            state.shared_frame = Frame::default();
            state.frame_counter = 0;
            state.ready = false;
            state.init_succeeded = false;
            state.init_error.clear();
        } else if let Some(worker) = self.worker.take() {
            let _ = worker.join();
        }
        self.current_frame = Frame::default();
        self.consumed_frame_counter = 0;
        self.volume = 0.7;
        self.muted = false;
    }

    /// Non-blocking on the UI thread. Returns true when a newer decoded frame
    /// is available and has been latched for rendering.
    pub fn advance(&mut self) -> bool {
        let Some(shared) = &self.shared else {
            return false;
        };
        let mut state = shared.state.lock().unwrap();
        if state.frame_counter == self.consumed_frame_counter {
            return false;
        }
        let frame = &state.shared_frame;
        if frame.y_view.is_none() || frame.uv_view.is_none() {
            return false;
        }
        self.current_frame = frame.clone();
        shared
            .held_slot
            .store(self.current_frame.slot, Ordering::SeqCst);
        self.consumed_frame_counter = state.frame_counter;
        true
    }

    pub fn set_paused(&self, paused: bool) {
        if let Some(shared) = &self.shared {
            if shared.paused.swap(paused, Ordering::SeqCst) != paused {
                shared.condition.notify_all();
            }
        }
    }

    pub fn set_volume(&mut self, volume: f32) {
        self.volume = volume.clamp(0.0, 1.0);
        if let Some(shared) = &self.shared {
            shared
                .volume_bits
                .store(self.volume.to_bits(), Ordering::SeqCst);
        }
    }

    pub fn set_muted(&mut self, muted: bool) {
        self.muted = muted;
        if let Some(shared) = &self.shared {
            shared.muted.store(muted, Ordering::SeqCst);
        }
    }

    pub fn has_audio(&self) -> bool {
        self.shared
            .as_ref()
            .map_or(false, |shared| shared.has_audio.load(Ordering::SeqCst))
    }

    pub fn y_view(&self) -> Option<&ID3D11ShaderResourceView> {
        self.current_frame.y_view.as_ref()
    }

    pub fn uv_view(&self) -> Option<&ID3D11ShaderResourceView> {
        self.current_frame.uv_view.as_ref()
    }

    pub fn width(&self) -> u32 {
        self.shared
            .as_ref()
            .map_or(0, |shared| shared.width.load(Ordering::SeqCst))
    }

    pub fn height(&self) -> u32 {
        self.shared
            .as_ref()
            .map_or(0, |shared| shared.height.load(Ordering::SeqCst))
    }

    pub fn color_info(&self) -> VideoColorInfo {
        self.shared
            .as_ref()
            .map_or(VideoColorInfo::default(), |shared| *shared.color.lock().unwrap())
    }
}
