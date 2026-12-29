use crate::util::{hresult_message, pcwstr, wide};
use windows::core::{Interface, GUID};
use windows::Win32::Foundation::GENERIC_READ;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Direct3D::D3D11_SRV_DIMENSION_TEXTURE2D;
use windows::Win32::Graphics::Dxgi::Common::*;
use windows::Win32::Graphics::Imaging::*;
use windows::Win32::System::Com::StructuredStorage::{PropVariantClear, PropVariantToUInt32};
use windows::Win32::System::Com::{CoCreateInstance, CLSCTX_INPROC_SERVER};

const MAXIMUM_DIMENSION: u32 = 16384;
const MAXIMUM_DECODED_BYTES: u64 = 512 * 1024 * 1024;
const MAXIMUM_ANIMATED_FRAMES: u32 = 300;
const DEFAULT_GIF_DELAY_MS: u32 = 100;
const MINIMUM_GIF_DELAY_MS: u32 = 20;

pub struct ImageFrame {
    pub shader_resource_view: ID3D11ShaderResourceView,
    pub delay_ms: u32,
}

pub struct DecodedImage {
    pub frames: Vec<ImageFrame>,
    pub width: u32,
    pub height: u32,
}

impl Default for DecodedImage {
    fn default() -> Self {
        Self {
            frames: Vec::new(),
            width: 0,
            height: 0,
        }
    }
}

impl DecodedImage {
    pub fn is_animated(&self) -> bool {
        self.frames.len() > 1
    }

    pub fn frame_view(&self, index: usize) -> Option<&ID3D11ShaderResourceView> {
        self.frames.get(index).map(|frame| &frame.shader_resource_view)
    }
}

fn create_rgba_texture_view(
    device: &ID3D11Device,
    width: u32,
    height: u32,
    pixels: &[u8],
) -> Result<ID3D11ShaderResourceView, String> {
    let stride = width * 4;
    let byte_count = stride * height;
    let description = D3D11_TEXTURE2D_DESC {
        Width: width,
        Height: height,
        MipLevels: 1,
        ArraySize: 1,
        Format: DXGI_FORMAT_R8G8B8A8_UNORM,
        SampleDesc: DXGI_SAMPLE_DESC {
            Count: 1,
            Quality: 0,
        },
        Usage: D3D11_USAGE_DEFAULT,
        BindFlags: D3D11_BIND_SHADER_RESOURCE.0 as u32,
        CPUAccessFlags: 0,
        MiscFlags: 0,
    };
    let initial_data = D3D11_SUBRESOURCE_DATA {
        pSysMem: pixels.as_ptr() as *const core::ffi::c_void,
        SysMemPitch: stride,
        SysMemSlicePitch: byte_count,
    };

    let mut texture: Option<ID3D11Texture2D> = None;
    unsafe {
        device
            .CreateTexture2D(&description, Some(&initial_data), Some(&mut texture))
            .map_err(|error| hresult_message("Uploading the image to the GPU", error.code()))?;
    }
    let texture = texture.ok_or_else(|| "Uploading the image to the GPU failed.".to_string())?;

    let view_description = D3D11_SHADER_RESOURCE_VIEW_DESC {
        Format: description.Format,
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
        device
            .CreateShaderResourceView(&texture, Some(&view_description), Some(&mut view))
            .map_err(|error| {
                hresult_message("Creating the image texture view", error.code())
            })?;
    }
    view.ok_or_else(|| "Creating the image texture view failed.".to_string())
}

fn read_metadata_uint(reader: &IWICMetadataQueryReader, query: &str) -> Option<u32> {
    let query_w = wide(query);
    unsafe {
        let mut prop = windows::Win32::System::Com::StructuredStorage::PROPVARIANT::default();
        let result = reader.GetMetadataByName(pcwstr(&query_w), &mut prop);
        let value = if result.is_ok() {
            PropVariantToUInt32(&prop).ok()
        } else {
            None
        };
        let _ = PropVariantClear(&mut prop);
        value
    }
}

fn composite_rgba_over(
    canvas: &mut [u8],
    canvas_width: u32,
    canvas_height: u32,
    patch: &[u8],
    patch_left: u32,
    patch_top: u32,
    patch_width: u32,
    patch_height: u32,
) {
    let max_x = canvas_width.min(patch_left + patch_width);
    let max_y = canvas_height.min(patch_top + patch_height);
    for y in patch_top..max_y {
        let src_y = y - patch_top;
        for x in patch_left..max_x {
            let src_x = x - patch_left;
            let src_idx = ((src_y as usize) * (patch_width as usize) + src_x as usize) * 4;
            let dst_idx = ((y as usize) * (canvas_width as usize) + x as usize) * 4;
            let src_a = patch[src_idx + 3];
            if src_a == 0 {
                continue;
            }
            if src_a == 255 {
                canvas[dst_idx] = patch[src_idx];
                canvas[dst_idx + 1] = patch[src_idx + 1];
                canvas[dst_idx + 2] = patch[src_idx + 2];
                canvas[dst_idx + 3] = 255;
            } else {
                let inv_a = 255u32 - src_a as u32;
                let dst_a = canvas[dst_idx + 3] as u32;
                let out_a = src_a as u32 + (dst_a * inv_a + 127) / 255;
                for c in 0..3 {
                    let num = patch[src_idx + c] as u32 * src_a as u32
                        + canvas[dst_idx + c] as u32 * ((dst_a * inv_a + 127) / 255);
                    canvas[dst_idx + c] = if out_a > 0 {
                        (num / out_a).min(255) as u8
                    } else {
                        0
                    };
                }
                canvas[dst_idx + 3] = out_a as u8;
            }
        }
    }
}

fn clear_canvas_rect(
    canvas: &mut [u8],
    canvas_width: u32,
    canvas_height: u32,
    rect_left: u32,
    rect_top: u32,
    rect_width: u32,
    rect_height: u32,
) {
    let max_x = canvas_width.min(rect_left + rect_width);
    let max_y = canvas_height.min(rect_top + rect_height);
    for y in rect_top..max_y {
        let start = ((y as usize) * (canvas_width as usize) + rect_left as usize) * 4;
        let length = ((max_x - rect_left) as usize) * 4;
        canvas[start..start + length].fill(0);
    }
}

pub fn load_image_texture(
    device: &ID3D11Device,
    file_path: &str,
) -> Result<DecodedImage, String> {
    unsafe {
        let factory: IWICImagingFactory =
            CoCreateInstance(&CLSID_WICImagingFactory, None, CLSCTX_INPROC_SERVER).map_err(
                |error| {
                    hresult_message(
                        "Creating the Windows Imaging Component factory",
                        error.code(),
                    )
                },
            )?;

        let path_w = wide(file_path);
        let decoder = factory
            .CreateDecoderFromFilename(
                pcwstr(&path_w),
                None,
                GENERIC_READ,
                WICDecodeMetadataCacheOnLoad,
            )
            .map_err(|error| {
                format!(
                    "Windows could not decode this image. Try a PNG, JPEG, BMP, GIF, TIFF, or WebP file.\n\n{}",
                    hresult_message("Opening the image", error.code())
                )
            })?;

        let frame_count = decoder
            .GetFrameCount()
            .map_err(|error| hresult_message("Reading the image frame count", error.code()))?;
        if frame_count == 0 {
            return Err("This image contains no decodable frames.".into());
        }

        let first_frame = decoder
            .GetFrame(0)
            .map_err(|error| hresult_message("Reading the first image frame", error.code()))?;

        let (mut first_width, mut first_height) = (0u32, 0u32);
        first_frame
            .GetSize(&mut first_width, &mut first_height)
            .map_err(|error| hresult_message("Reading the image dimensions", error.code()))?;
        if first_width == 0 || first_height == 0 {
            return Err("The image has invalid dimensions.".into());
        }

        let mut canvas_width = first_width;
        let mut canvas_height = first_height;
        if frame_count > 1 {
            if let Ok(global_meta) = decoder.GetMetadataQueryReader() {
                if let Some(logical_w) = read_metadata_uint(&global_meta, "/logscrdesc/Width") {
                    if logical_w > 0 {
                        canvas_width = logical_w;
                    }
                }
                if let Some(logical_h) = read_metadata_uint(&global_meta, "/logscrdesc/Height") {
                    if logical_h > 0 {
                        canvas_height = logical_h;
                    }
                }
            }
        }

        if canvas_width > MAXIMUM_DIMENSION || canvas_height > MAXIMUM_DIMENSION {
            return Err("This image is larger than the 16384-pixel limit on either axis.".into());
        }

        let stride64 = canvas_width as u64 * 4;
        let frame_bytes64 = stride64 * canvas_height as u64;
        if stride64 > u32::MAX as u64 || frame_bytes64 > MAXIMUM_DECODED_BYTES {
            return Err("This image requires too much decoded memory (limit: 512 MiB).".into());
        }

        if frame_count == 1 {
            let converter = factory
                .CreateFormatConverter()
                .map_err(|error| {
                    hresult_message("Creating the image format converter", error.code())
                })?;
            converter
                .Initialize(
                    &first_frame,
                    &GUID_WICPixelFormat32bppRGBA,
                    WICBitmapDitherTypeNone,
                    None,
                    0.0,
                    WICBitmapPaletteTypeCustom,
                )
                .map_err(|error| hresult_message("Converting the image to RGBA", error.code()))?;

            let mut pixels = vec![0u8; frame_bytes64 as usize];
            converter
                .CopyPixels(std::ptr::null(), stride64 as u32, &mut pixels)
                .map_err(|error| hresult_message("Copying decoded image pixels", error.code()))?;
            let view =
                create_rgba_texture_view(device, canvas_width, canvas_height, &pixels)?;
            return Ok(DecodedImage {
                frames: vec![ImageFrame {
                    shader_resource_view: view,
                    delay_ms: DEFAULT_GIF_DELAY_MS,
                }],
                width: canvas_width,
                height: canvas_height,
            });
        }

        // Animated image (for example a multi-frame GIF): composite each frame onto the logical canvas.
        let max_frames_by_mem = (MAXIMUM_DECODED_BYTES / frame_bytes64.max(1)).max(1) as u32;
        let frames_to_decode = frame_count.min(MAXIMUM_ANIMATED_FRAMES).min(max_frames_by_mem);

        let mut canvas = vec![0u8; frame_bytes64 as usize];
        let mut previous_canvas: Vec<u8> = Vec::new();
        let mut loaded = DecodedImage {
            frames: Vec::with_capacity(frames_to_decode as usize),
            width: canvas_width,
            height: canvas_height,
        };

        for index in 0..frames_to_decode {
            let frame = if index == 0 {
                first_frame.clone()
            } else {
                match decoder.GetFrame(index) {
                    Ok(frame) => frame,
                    Err(_) => break,
                }
            };

            let (mut frame_w, mut frame_h) = (0u32, 0u32);
            if frame.GetSize(&mut frame_w, &mut frame_h).is_err() {
                continue;
            }
            if frame_w == 0 || frame_h == 0 {
                continue;
            }

            let mut frame_left = 0u32;
            let mut frame_top = 0u32;
            let mut delay_centisec = 0u32;
            let mut disposal = 0u32;
            if let Ok(frame_meta) = frame.GetMetadataQueryReader() {
                frame_left = read_metadata_uint(&frame_meta, "/imgdesc/Left").unwrap_or(0);
                frame_top = read_metadata_uint(&frame_meta, "/imgdesc/Top").unwrap_or(0);
                delay_centisec =
                    read_metadata_uint(&frame_meta, "/grctlext/Delay").unwrap_or(0);
                disposal = read_metadata_uint(&frame_meta, "/grctlext/Disposal").unwrap_or(0);
            }

            if disposal == 3 {
                previous_canvas = canvas.clone();
            }

            let Ok(converter) = factory.CreateFormatConverter() else {
                break;
            };
            if converter
                .Initialize(
                    &frame,
                    &GUID_WICPixelFormat32bppRGBA,
                    WICBitmapDitherTypeNone,
                    None,
                    0.0,
                    WICBitmapPaletteTypeCustom,
                )
                .is_err()
            {
                break;
            }

            let patch_stride64 = frame_w as u64 * 4;
            let patch_bytes64 = patch_stride64 * frame_h as u64;
            if patch_bytes64 > MAXIMUM_DECODED_BYTES {
                break;
            }
            let mut patch = vec![0u8; patch_bytes64 as usize];
            if converter
                .CopyPixels(std::ptr::null(), patch_stride64 as u32, &mut patch)
                .is_err()
            {
                break;
            }

            composite_rgba_over(
                &mut canvas,
                canvas_width,
                canvas_height,
                &patch,
                frame_left,
                frame_top,
                frame_w,
                frame_h,
            );

            let delay_ms = if delay_centisec == 0 {
                DEFAULT_GIF_DELAY_MS
            } else {
                (delay_centisec * 10).max(MINIMUM_GIF_DELAY_MS)
            };
            let view = create_rgba_texture_view(device, canvas_width, canvas_height, &canvas)?;
            loaded.frames.push(ImageFrame {
                shader_resource_view: view,
                delay_ms,
            });

            if disposal == 2 {
                clear_canvas_rect(
                    &mut canvas,
                    canvas_width,
                    canvas_height,
                    frame_left,
                    frame_top,
                    frame_w,
                    frame_h,
                );
            } else if disposal == 3 && !previous_canvas.is_empty() {
                canvas = std::mem::take(&mut previous_canvas);
            }
        }

        if loaded.frames.is_empty() {
            return Err("Could not decode any frames from this animated image.".into());
        }
        Ok(loaded)
    }
}

/// Decode PNG bytes (for example an embedded branding logo) through WIC into a
/// premultiplied 32-bit DIB section suitable for AlphaBlend.
pub fn load_bitmap_from_bytes_wic(bytes: &[u8]) -> Option<(windows::Win32::Graphics::Gdi::HBITMAP, u32, u32)> {
    use windows::Win32::Graphics::Gdi::*;
    unsafe {
        let stream = windows::Win32::UI::Shell::SHCreateMemStream(Some(bytes))?;
        let factory: IWICImagingFactory =
            CoCreateInstance(&CLSID_WICImagingFactory, None, CLSCTX_INPROC_SERVER).ok()?;
        let decoder = factory
            .CreateDecoderFromStream(&stream, std::ptr::null(), WICDecodeMetadataCacheOnLoad)
            .ok()?;
        let frame = decoder.GetFrame(0).ok()?;
        let (mut pixel_width, mut pixel_height) = (0u32, 0u32);
        frame.GetSize(&mut pixel_width, &mut pixel_height).ok()?;
        if pixel_width == 0 || pixel_height == 0 {
            return None;
        }
        let converter = factory.CreateFormatConverter().ok()?;
        converter
            .Initialize(
                &frame,
                &GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone,
                None,
                0.0,
                WICBitmapPaletteTypeCustom,
            )
            .ok()?;

        let stride64 = pixel_width as u64 * 4;
        let byte_count64 = stride64 * pixel_height as u64;
        if stride64 > u32::MAX as u64 || byte_count64 > u32::MAX as u64 {
            return None;
        }

        let info = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: std::mem::size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: pixel_width as i32,
                biHeight: -(pixel_height as i32),
                biPlanes: 1,
                biBitCount: 32,
                biCompression: BI_RGB.0,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut dib_bits: *mut core::ffi::c_void = std::ptr::null_mut();
        let bitmap = CreateDIBSection(None, &info, DIB_RGB_COLORS, &mut dib_bits, None, 0).ok()?;
        if dib_bits.is_null() {
            let _ = DeleteObject(HGDIOBJ(bitmap.0));
            return None;
        }
        let pixels =
            std::slice::from_raw_parts_mut(dib_bits as *mut u8, byte_count64 as usize);
        if converter
            .CopyPixels(std::ptr::null(), stride64 as u32, pixels)
            .is_err()
        {
            let _ = DeleteObject(HGDIOBJ(bitmap.0));
            return None;
        }
        Some((bitmap, pixel_width, pixel_height))
    }
}
