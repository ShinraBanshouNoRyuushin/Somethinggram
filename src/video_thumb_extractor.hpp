#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wincodec.h>
#include <combaseapi.h>
#endif

namespace tsb {

struct ExtractedVideoThumb {
    std::string thumb_path;
    int thumb_width = 0;
    int thumb_height = 0;
    int video_width = 0;
    int video_height = 0;
    int video_duration_sec = 0;
    std::string method; // "windows_media_foundation" | "system_ffmpeg"
};

#ifdef _WIN32
inline std::wstring utf8_to_wide_thumb(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

inline bool encode_bgra_to_jpeg_wic(const uint8_t* bgra, uint32_t src_w, uint32_t src_h,
                                    uint32_t dst_w, uint32_t dst_h,
                                    const std::wstring& out_wpath) {
    IWICImagingFactory* wic = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&wic));
    if (FAILED(hr) || !wic) return false;

    IWICBitmap* bmp = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;

    auto cleanup = [&]() {
        if (props) props->Release();
        if (frame) frame->Release();
        if (encoder) encoder->Release();
        if (stream) stream->Release();
        if (scaler) scaler->Release();
        if (bmp) bmp->Release();
        if (wic) wic->Release();
    };

    const uint32_t stride = src_w * 4;
    hr = wic->CreateBitmapFromMemory(src_w, src_h, GUID_WICPixelFormat32bppBGR,
                                     stride, stride * src_h,
                                     const_cast<BYTE*>(bgra), &bmp);
    if (FAILED(hr) || !bmp) { cleanup(); return false; }

    IWICBitmapSource* source = bmp;
    if (dst_w != src_w || dst_h != src_h) {
        hr = wic->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(hr) && scaler) {
            hr = scaler->Initialize(bmp, dst_w, dst_h, WICBitmapInterpolationModeFant);
            if (SUCCEEDED(hr)) source = scaler;
        }
    }

    hr = wic->CreateStream(&stream);
    if (FAILED(hr) || !stream) { cleanup(); return false; }
    hr = stream->InitializeFromFilename(out_wpath.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) { cleanup(); return false; }

    hr = wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder);
    if (FAILED(hr) || !encoder) { cleanup(); return false; }
    hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (FAILED(hr)) { cleanup(); return false; }

    hr = encoder->CreateNewFrame(&frame, &props);
    if (FAILED(hr) || !frame) { cleanup(); return false; }

    if (props) {
        PROPBAG2 opt{};
        opt.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT v{};
        VariantInit(&v);
        v.vt = VT_R4;
        v.fltVal = 0.82f;
        props->Write(1, &opt, &v);
    }

    hr = frame->Initialize(props);
    if (FAILED(hr)) { cleanup(); return false; }
    hr = frame->SetSize(dst_w, dst_h);
    if (FAILED(hr)) { cleanup(); return false; }
    WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
    hr = frame->SetPixelFormat(&pf);
    if (FAILED(hr)) { cleanup(); return false; }
    hr = frame->WriteSource(source, nullptr);
    if (FAILED(hr)) { cleanup(); return false; }
    hr = frame->Commit();
    if (FAILED(hr)) { cleanup(); return false; }
    hr = encoder->Commit();
    cleanup();
    return SUCCEEDED(hr);
}

inline bool extract_video_thumbnail_mf_win32(const std::string& abs_path,
                                             const std::string& out_jpg_path,
                                             ExtractedVideoThumb& out) {
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_inited = (hr_com == S_OK || hr_com == S_FALSE);
    HRESULT hr_mf = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    const bool mf_inited = SUCCEEDED(hr_mf);
    if (!mf_inited) {
        if (com_inited) CoUninitialize();
        return false;
    }

    IMFAttributes* attrs = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFMediaType* req_mt = nullptr;
    IMFMediaType* cur_mt = nullptr;

    auto cleanup = [&]() {
        if (cur_mt) cur_mt->Release();
        if (req_mt) req_mt->Release();
        if (reader) reader->Release();
        if (attrs) attrs->Release();
        if (mf_inited) MFShutdown();
        if (com_inited) CoUninitialize();
    };

    HRESULT hr = MFCreateAttributes(&attrs, 2);
    if (FAILED(hr) || !attrs) { cleanup(); return false; }
    attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

    const std::wstring wsrc = utf8_to_wide_thumb(abs_path);
    hr = MFCreateSourceReaderFromURL(wsrc.c_str(), attrs, &reader);
    if (FAILED(hr) || !reader) { cleanup(); return false; }

    // Query total duration (100ns units)
    int64_t dur_100ns = 0;
    {
        PROPVARIANT pv{};
        PropVariantInit(&pv);
        if (SUCCEEDED(reader->GetPresentationAttribute(
                static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &pv))) {
            if (pv.vt == VT_UI8) dur_100ns = static_cast<int64_t>(pv.uhVal.QuadPart);
            else if (pv.vt == VT_I8) dur_100ns = static_cast<int64_t>(pv.hVal.QuadPart);
            PropVariantClear(&pv);
        }
    }
    if (dur_100ns > 0) {
        out.video_duration_sec = static_cast<int>(dur_100ns / 10000000LL);
    }

    // Request RGB32 output from first video stream
    hr = MFCreateMediaType(&req_mt);
    if (FAILED(hr) || !req_mt) { cleanup(); return false; }
    req_mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    req_mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    hr = reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, req_mt);
    if (FAILED(hr)) { cleanup(); return false; }

    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), TRUE);

    hr = reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &cur_mt);
    if (FAILED(hr) || !cur_mt) { cleanup(); return false; }

    UINT32 fw = 0, fh = 0;
    if (FAILED(MFGetAttributeSize(cur_mt, MF_MT_FRAME_SIZE, &fw, &fh)) || fw == 0 || fh == 0) {
        cleanup();
        return false;
    }
    out.video_width = static_cast<int>(fw);
    out.video_height = static_cast<int>(fh);

    LONG default_stride = static_cast<LONG>(fw * 4);
    UINT32 stride_u32 = 0;
    if (SUCCEEDED(cur_mt->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride_u32))) {
        default_stride = static_cast<LONG>(stride_u32);
    }

    // Seek to ~10% of video duration (clamped to [1s, 30s]) for a representative non-black frame
    if (dur_100ns > 20000000LL) {
        int64_t target_100ns = dur_100ns / 10;
        const int64_t min_100ns = 10000000LL;
        const int64_t max_100ns = 300000000LL;
        target_100ns = std::clamp(target_100ns, min_100ns, max_100ns);
        PROPVARIANT pos{};
        PropVariantInit(&pos);
        pos.vt = VT_I8;
        pos.hVal.QuadPart = target_100ns;
        reader->SetCurrentPosition(GUID_NULL, pos);
        PropVariantClear(&pos);
    }

    std::vector<uint8_t> best_bgra;
    double best_luma = -1.0;

    auto capture_frame = [&](int max_reads) {
        for (int attempt = 0; attempt < max_reads; ++attempt) {
            DWORD stream_idx = 0, flags = 0;
            LONGLONG ts = 0;
            IMFSample* sample = nullptr;
            hr = reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM),
                                    0, &stream_idx, &flags, &ts, &sample);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
                if (sample) sample->Release();
                break;
            }
            if (!sample) continue;

            IMFMediaBuffer* buf = nullptr;
            hr = sample->ConvertToContiguousBuffer(&buf);
            if (SUCCEEDED(hr) && buf) {
                BYTE* raw = nullptr;
                DWORD max_len = 0, cur_len = 0;
                if (SUCCEEDED(buf->Lock(&raw, &max_len, &cur_len)) && raw && cur_len >= fw * fh * 4) {
                    const int abs_stride = std::abs(static_cast<int>(default_stride));
                    const bool bottom_up = (default_stride < 0);
                    const uint32_t row_bytes = fw * 4;
                    if (static_cast<uint32_t>(abs_stride) >= row_bytes &&
                        static_cast<size_t>(abs_stride) * fh <= static_cast<size_t>(cur_len)) {
                        std::vector<uint8_t> frame_buf(static_cast<size_t>(row_bytes) * fh);
                        for (uint32_t y = 0; y < fh; ++y) {
                            const uint32_t src_y = bottom_up ? (fh - 1 - y) : y;
                            std::memcpy(frame_buf.data() + static_cast<size_t>(y) * row_bytes,
                                        raw + static_cast<size_t>(src_y) * abs_stride,
                                        row_bytes);
                        }
                        // Compute sampled average luminance to skip pure-black fade frames
                        double luma_sum = 0.0;
                        size_t luma_cnt = 0;
                        const uint32_t step_y = std::max<uint32_t>(1, fh / 24);
                        const uint32_t step_x = std::max<uint32_t>(1, fw / 24);
                        for (uint32_t y = 0; y < fh; y += step_y) {
                            const uint8_t* row = frame_buf.data() + static_cast<size_t>(y) * row_bytes;
                            for (uint32_t x = 0; x < fw; x += step_x) {
                                const uint8_t b = row[x * 4 + 0];
                                const uint8_t g = row[x * 4 + 1];
                                const uint8_t r = row[x * 4 + 2];
                                luma_sum += 0.299 * r + 0.587 * g + 0.114 * b;
                                ++luma_cnt;
                            }
                        }
                        const double avg_luma = luma_cnt > 0 ? (luma_sum / static_cast<double>(luma_cnt)) : 0.0;
                        if (avg_luma > best_luma) {
                            best_luma = avg_luma;
                            best_bgra = std::move(frame_buf);
                        }
                    }
                    buf->Unlock();
                }
                buf->Release();
            }
            sample->Release();
            if (best_luma >= 14.0) break; // Found a crisp non-black frame
        }
    };

    capture_frame(6);
    if (best_bgra.empty()) {
        // Fallback: rewind to 0s and grab first keyframe
        PROPVARIANT zero_pos{};
        PropVariantInit(&zero_pos);
        zero_pos.vt = VT_I8;
        zero_pos.hVal.QuadPart = 0;
        reader->SetCurrentPosition(GUID_NULL, zero_pos);
        PropVariantClear(&zero_pos);
        capture_frame(4);
    }

    if (best_bgra.empty()) {
        cleanup();
        return false;
    }

    // Scale to Telegram inputThumbnail spec (<= 320px on longest side, even dimensions)
    uint32_t tw = fw, th = fh;
    constexpr uint32_t kMaxThumbDim = 320;
    if (tw > kMaxThumbDim || th > kMaxThumbDim) {
        if (tw >= th) {
            th = std::max<uint32_t>(2, static_cast<uint32_t>(std::lround(double(fh) * kMaxThumbDim / double(fw))));
            tw = kMaxThumbDim;
        } else {
            tw = std::max<uint32_t>(2, static_cast<uint32_t>(std::lround(double(fw) * kMaxThumbDim / double(fh))));
            th = kMaxThumbDim;
        }
    }

    const std::wstring wdst = utf8_to_wide_thumb(out_jpg_path);
    const bool ok = encode_bgra_to_jpeg_wic(best_bgra.data(), fw, fh, tw, th, wdst);
    cleanup();
    if (!ok) return false;

    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::path(wdst), ec) ||
        std::filesystem::file_size(std::filesystem::path(wdst), ec) < 128) {
        return false;
    }
    out.thumb_path = out_jpg_path;
    out.thumb_width = static_cast<int>(tw);
    out.thumb_height = static_cast<int>(th);
    out.method = "windows_media_foundation";
    return true;
}
#endif

// Cross-platform entry point: Windows Native Media Foundation + WIC (0 KB external exe bloat)
inline bool extract_video_thumbnail_jpeg(const std::string& abs_path, ExtractedVideoThumb& out) {
    out = ExtractedVideoThumb{};
    std::error_code ec;
    auto tmp_dir = std::filesystem::temp_directory_path(ec);
    if (ec || tmp_dir.empty()) return false;
    const size_t h = std::hash<std::string>{}(abs_path);
    const std::filesystem::path out_p = tmp_dir / ("tsb_vthumb_" + std::to_string(h) + ".jpg");
    std::filesystem::remove(out_p, ec);

    std::string out_u8;
    {
        auto u8 = out_p.u8string();
        out_u8.assign(reinterpret_cast<const char*>(u8.data()), u8.size());
    }

#ifdef _WIN32
    if (extract_video_thumbnail_mf_win32(abs_path, out_u8, out)) {
        return true;
    }
#endif
    return false;
}

} // namespace tsb
