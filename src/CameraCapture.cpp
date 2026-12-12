#include "CameraCapture.hpp"

#ifdef _WIN32
#include <Windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <iterator>

using Microsoft::WRL::ComPtr;

struct CameraCapture::Impl {
    ComPtr<IMFSourceReader> reader;
    GUID subtype{};
    LONG stride = 0;
    bool didCoInit = false;
    bool mfStarted = false;
};

namespace {
    std::string hresultMessage(HRESULT hr) {
        char text[64]{};
        sprintf_s(text, "Windows camera error 0x%08lX", static_cast<unsigned long>(hr));
        return text;
    }

}

CameraCapture::~CameraCapture() { stop(); }

std::vector<std::string> CameraCapture::enumerateDevices() {
    std::vector<std::string> names;
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didCoInit = coHr == S_OK || coHr == S_FALSE;
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) return names;

    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) {
        if (didCoInit) CoUninitialize();
        return names;
    }

    ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(hr)) hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (SUCCEEDED(hr)) hr = MFEnumDeviceSources(attributes.Get(), &devices, &count);
    if (SUCCEEDED(hr) && devices) {
        for (UINT32 i = 0; i < count; ++i) {
            LPWSTR wideName = nullptr;
            UINT32 length = 0;
            std::string name;
            if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &wideName, &length)) && wideName) {
                const int bytes = WideCharToMultiByte(CP_UTF8, 0, wideName, static_cast<int>(length), nullptr, 0, nullptr, nullptr);
                if (bytes > 0) {
                    name.resize(bytes);
                    WideCharToMultiByte(CP_UTF8, 0, wideName, static_cast<int>(length), name.data(), bytes, nullptr, nullptr);
                }
            }
            if (wideName) CoTaskMemFree(wideName);
            if (name.empty()) name = "Camera " + std::to_string(i + 1);
            names.push_back(std::move(name));
            devices[i]->Release();
        }
        CoTaskMemFree(devices);
    }
    MFShutdown();
    if (didCoInit) CoUninitialize();
    return names;
}

bool CameraCapture::start(std::string& error, unsigned int deviceIndex, unsigned int outputFormat, unsigned int resolutionIndex) {
    stop();
    const unsigned int outputWidths[] = {320, 640, 1280};
    m_outputWidth = outputWidths[std::min<unsigned int>(resolutionIndex, 2)];
    m_outputHeight = m_outputWidth * 9 / 16;
    m_impl = new Impl();
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (hr == S_OK || hr == S_FALSE) m_impl->didCoInit = true;
    else if (hr != RPC_E_CHANGED_MODE) {
        error = hresultMessage(hr); stop(); return false;
    }

    hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) { error = hresultMessage(hr); stop(); return false; }
    m_impl->mfStarted = true;

    ComPtr<IMFAttributes> attributes;
    hr = MFCreateAttributes(&attributes, 1);
    if (SUCCEEDED(hr)) hr = attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (SUCCEEDED(hr)) hr = MFEnumDeviceSources(attributes.Get(), &devices, &count);
    if (FAILED(hr) || count == 0) {
        if (devices) { for (UINT32 i = 0; i < count; ++i) devices[i]->Release(); CoTaskMemFree(devices); }
        error = count == 0 && SUCCEEDED(hr) ? "No webcam was found." : hresultMessage(hr);
        stop(); return false;
    }

    if (deviceIndex >= count) {
        for (UINT32 i = 0; i < count; ++i) devices[i]->Release();
        CoTaskMemFree(devices);
        error = "That camera number is not available. Choose a lower camera number in Kcamera settings.";
        stop(); return false;
    }

    ComPtr<IMFMediaSource> source;
    hr = devices[deviceIndex]->ActivateObject(IID_PPV_ARGS(&source));
    for (UINT32 i = 0; i < count; ++i) devices[i]->Release();
    CoTaskMemFree(devices);
    if (FAILED(hr)) { error = hresultMessage(hr); stop(); return false; }

    hr = MFCreateSourceReaderFromMediaSource(source.Get(), nullptr, &m_impl->reader);
    if (FAILED(hr)) { error = hresultMessage(hr); stop(); return false; }

    // Pick a modest uncompressed native mode. Some cameras advertise MJPEG/H.264
    // modes that Media Foundation cannot decode on a given Windows install.
    ComPtr<IMFMediaType> chosen;
    DWORD bestArea = 0;
    for (DWORD i = 0; ; ++i) {
        ComPtr<IMFMediaType> nativeType;
        hr = m_impl->reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &nativeType);
        if (hr == MF_E_NO_MORE_TYPES) break;
        if (FAILED(hr)) break;
        GUID major{};
        GUID subtype{};
        UINT32 w = 0, h = 0;
        if (FAILED(nativeType->GetGUID(MF_MT_MAJOR_TYPE, &major)) || major != MFMediaType_Video) continue;
        if (FAILED(nativeType->GetGUID(MF_MT_SUBTYPE, &subtype))) continue;
        if (subtype != MFVideoFormat_YUY2 && subtype != MFVideoFormat_NV12 &&
            subtype != MFVideoFormat_UYVY && subtype != MFVideoFormat_RGB24 &&
            subtype != MFVideoFormat_RGB32) continue;
        const GUID requestedFormats[] = {
            GUID_NULL, MFVideoFormat_YUY2, MFVideoFormat_NV12,
            MFVideoFormat_UYVY, MFVideoFormat_RGB24, MFVideoFormat_RGB32
        };
        if (outputFormat >= std::size(requestedFormats) ||
            (outputFormat != 0 && subtype != requestedFormats[outputFormat])) continue;
        if (FAILED(MFGetAttributeSize(nativeType.Get(), MF_MT_FRAME_SIZE, &w, &h))) continue;
        const DWORD area = w * h;
        if (area <= 1280u * 720u && area > bestArea) { bestArea = area; chosen = nativeType; }
    }
    if (!chosen) {
        error = "No compatible raw mode was found for this camera and output format. Choose Auto or another format, or update the camera driver.";
        stop(); return false;
    }
    hr = m_impl->reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, chosen.Get());
    if (FAILED(hr)) { error = hresultMessage(hr); stop(); return false; }

    ComPtr<IMFMediaType> inputType;
    hr = m_impl->reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &inputType);
    if (SUCCEEDED(hr)) hr = MFGetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, &m_width, &m_height);
    if (SUCCEEDED(hr)) hr = inputType->GetGUID(MF_MT_SUBTYPE, &m_impl->subtype);
    if (FAILED(hr)) { error = hresultMessage(hr); stop(); return false; }

    UINT32 strideValue = 0;
    if (SUCCEEDED(inputType->GetUINT32(MF_MT_DEFAULT_STRIDE, &strideValue))) {
        m_impl->stride = static_cast<LONG>(strideValue);
    } else if (m_impl->subtype == MFVideoFormat_YUY2 || m_impl->subtype == MFVideoFormat_UYVY) {
        m_impl->stride = static_cast<LONG>(m_width * 2);
    } else if (m_impl->subtype == MFVideoFormat_RGB24) {
        m_impl->stride = static_cast<LONG>((m_width * 3 + 3) & ~3u);
    } else if (m_impl->subtype == MFVideoFormat_RGB32) {
        m_impl->stride = static_cast<LONG>(m_width * 4);
    } else {
        m_impl->stride = static_cast<LONG>(m_width);
    }

    m_workerRunning = true;
    m_worker = std::thread([this] {
        const HRESULT comResult = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::vector<std::uint8_t> frame;
        while (m_workerRunning.load()) {
            if (!readFrame(frame)) continue;
            {
                std::lock_guard<std::mutex> lock(m_frameMutex);
                m_latestFrame.swap(frame);
                m_hasLatestFrame = true;
            }
        }
        if (SUCCEEDED(comResult)) CoUninitialize();
    });
    return true;
}

bool CameraCapture::takeLatestFrame(std::vector<std::uint8_t>& rgba) {
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (!m_hasLatestFrame) return false;
    rgba.swap(m_latestFrame);
    m_hasLatestFrame = false;
    return true;
}

bool CameraCapture::readFrame(std::vector<std::uint8_t>& rgba) {
    if (!m_impl || !m_impl->reader) return false;
    DWORD flags = 0;
    ComPtr<IMFSample> sample;
    HRESULT hr = m_impl->reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, nullptr, &sample);
    if (FAILED(hr) || !sample || (flags & MF_SOURCE_READERF_STREAMTICK)) return false;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
    BYTE* data = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&data, nullptr, &length))) return false;
    const unsigned int srcW = m_width, srcH = m_height;
    const unsigned int rowStride = static_cast<unsigned int>(std::abs(m_impl->stride));
    const bool isYuv = m_impl->subtype == MFVideoFormat_YUY2 || m_impl->subtype == MFVideoFormat_UYVY || m_impl->subtype == MFVideoFormat_NV12;
    const std::size_t required = m_impl->subtype == MFVideoFormat_NV12
        ? static_cast<std::size_t>(rowStride) * srcH * 3 / 2
        : static_cast<std::size_t>(rowStride) * srcH;
    if ((!isYuv && m_impl->subtype != MFVideoFormat_RGB24 && m_impl->subtype != MFVideoFormat_RGB32) || length < required) {
        buffer->Unlock(); return false;
    }
    rgba.resize(static_cast<std::size_t>(m_outputWidth) * m_outputHeight * 4);
    for (unsigned int y = 0; y < m_outputHeight; ++y) {
        const unsigned int sy = y * srcH / m_outputHeight;
        for (unsigned int x = 0; x < m_outputWidth; ++x) {
            const unsigned int sx = x * srcW / m_outputWidth;
            const auto out = (static_cast<std::size_t>(y) * m_outputWidth + x) * 4;
            unsigned char red = 0, green = 0, blue = 0;
            const auto row = m_impl->stride < 0 ? srcH - 1 - sy : sy;
            if (m_impl->subtype == MFVideoFormat_YUY2 || m_impl->subtype == MFVideoFormat_UYVY) {
                const auto pair = static_cast<std::size_t>(row) * rowStride + (sx / 2) * 4;
                int yy, u, v;
                if (m_impl->subtype == MFVideoFormat_YUY2) {
                    yy = data[pair + ((sx & 1) ? 2 : 0)]; u = data[pair + 1]; v = data[pair + 3];
                } else {
                    u = data[pair]; yy = data[pair + ((sx & 1) ? 3 : 1)]; v = data[pair + 2];
                }
                const int c = std::max(0, yy - 16), d = u - 128, e = v - 128;
                red = static_cast<unsigned char>(std::clamp((298 * c + 409 * e + 128) >> 8, 0, 255));
                green = static_cast<unsigned char>(std::clamp((298 * c - 100 * d - 208 * e + 128) >> 8, 0, 255));
                blue = static_cast<unsigned char>(std::clamp((298 * c + 516 * d + 128) >> 8, 0, 255));
            } else if (m_impl->subtype == MFVideoFormat_NV12) {
                const auto yOffset = static_cast<std::size_t>(row) * rowStride + sx;
                const auto uvOffset = static_cast<std::size_t>(srcH) * rowStride + (row / 2) * rowStride + (sx & ~1u);
                const int c = std::max(0, static_cast<int>(data[yOffset]) - 16);
                const int d = static_cast<int>(data[uvOffset]) - 128, e = static_cast<int>(data[uvOffset + 1]) - 128;
                red = static_cast<unsigned char>(std::clamp((298 * c + 409 * e + 128) >> 8, 0, 255));
                green = static_cast<unsigned char>(std::clamp((298 * c - 100 * d - 208 * e + 128) >> 8, 0, 255));
                blue = static_cast<unsigned char>(std::clamp((298 * c + 516 * d + 128) >> 8, 0, 255));
            } else {
                const unsigned int bytesPerPixel = m_impl->subtype == MFVideoFormat_RGB24 ? 3 : 4;
                const auto in = static_cast<std::size_t>(row) * rowStride + static_cast<std::size_t>(sx) * bytesPerPixel;
                blue = data[in]; green = data[in + 1]; red = data[in + 2];
            }
            rgba[out + 0] = red;
            rgba[out + 1] = green;
            rgba[out + 2] = blue;
            rgba[out + 3] = 255;
        }
    }
    buffer->Unlock();
    return true;
}

void CameraCapture::stop() {
    m_workerRunning = false;
    if (m_worker.joinable()) m_worker.join();
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_latestFrame.clear();
        m_hasLatestFrame = false;
    }
    if (!m_impl) return;
    m_impl->reader.Reset();
    if (m_impl->mfStarted) MFShutdown();
    if (m_impl->didCoInit) CoUninitialize();
    delete m_impl;
    m_impl = nullptr;
    m_width = m_height = 0;
}
#endif
