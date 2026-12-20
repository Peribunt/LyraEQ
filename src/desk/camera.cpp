// SPDX-License-Identifier: GPL-2.0-or-later
#include "camera.h"
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Capture.h>
#include <winrt/Windows.Media.Capture.Frames.h>
#include <winrt/Windows.Media.MediaProperties.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <utility>

namespace webcam {
namespace {
using namespace winrt::Windows::Graphics::Imaging;
using namespace winrt::Windows::Media::Capture;
using namespace winrt::Windows::Media::Capture::Frames;
using winrt::Windows::Media::MediaProperties::MediaEncodingSubtypes;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

struct Foundation {
    Foundation() { winrt::check_hresult(MFStartup(MF_VERSION, MFSTARTUP_LITE)); }
    ~Foundation() { MFShutdown(); }
};

struct Sources {
    IMFActivate** items = nullptr;
    UINT32 count = 0;
    ~Sources()
    {
        for (UINT32 i=0; i<count; ++i) items[i]->Release();
        CoTaskMemFree(items);
    }
};

std::wstring attribute(IMFActivate* device, REFGUID key)
{
    UINT32 length = 0;
    const auto hr = device->GetStringLength(key, &length);
    if (hr == MF_E_ATTRIBUTENOTFOUND) return {};
    winrt::check_hresult(hr);
    std::wstring text(length, L'\0');
    winrt::check_hresult(device->GetString(key, text.data(), length+1, nullptr));
    return text;
}

struct Apartment {
    Apartment() { winrt::init_apartment(winrt::apartment_type::multi_threaded); }
    ~Apartment() { winrt::uninit_apartment(); }
};

MediaFrameSource videoSource(const MediaCapture& camera)
{
    MediaFrameSource best{nullptr};
    int score = 0;
    for (const auto& item : camera.FrameSources()) {
        const auto source = item.Value();
        const auto info = source.Info();
        const auto stream = info.MediaStreamType();
        if (stream != MediaStreamType::VideoPreview && stream != MediaStreamType::VideoRecord) continue;
        const auto kind = info.SourceKind();
        if (kind != MediaFrameSourceKind::Color && kind != MediaFrameSourceKind::Infrared) continue;
        const int rank = (kind == MediaFrameSourceKind::Color ? 3 : 1) + (stream == MediaStreamType::VideoPreview);
        if (rank > score) {
            best = source;
            score = rank;
        }
    }
    if (!best) throw winrt::hresult_error(E_FAIL, L"This camera has no shared video stream for preview.");
    return best;
}

constexpr unsigned maxEdge = 640;
BitmapSize thumbnail(const MediaFrameSource& source)
{
    const auto format = source.CurrentFormat();
    if (!format) return {};
    const auto video = format.VideoFormat();
    if (!video) return {};
    const auto w = video.Width(), h = video.Height();
    const auto edge = std::max(w,h);
    if (edge <= maxEdge) return {};
    // Scale the reader output only. Changing the source format would affect the tracker.
    return {w*maxEdge/edge & ~1u, h*maxEdge/edge & ~1u};
}

void copyFrame(const MediaFrameReference& sample, Frame& frame)
{
    const auto video = sample.VideoMediaFrame();
    auto bitmap = video ? video.SoftwareBitmap() : nullptr;
    if (!bitmap) throw winrt::hresult_error(E_FAIL, L"This camera cannot supply CPU video for preview.");
    if (bitmap.BitmapPixelFormat() != BitmapPixelFormat::Bgra8)
        bitmap = SoftwareBitmap::Convert(bitmap, BitmapPixelFormat::Bgra8);
    const auto buffer = bitmap.LockBuffer(BitmapBufferAccessMode::Read);
    const auto plane = buffer.GetPlaneDescription(0);
    const auto memory = buffer.CreateReference();
    const int64_t first = plane.StartIndex, last = first + (int64_t(plane.Height)-1)*plane.Stride;
    if (plane.Width <= 0 || plane.Height <= 0 || std::min(first,last) < 0 ||
        std::max(first,last) + int64_t(plane.Width)*4 > memory.Capacity())
        throw winrt::hresult_error(E_FAIL, L"The camera returned an invalid video frame.");

    // Bound even a native-format fallback. The usual path is a single contiguous copy.
    const unsigned step = (std::max(plane.Width,plane.Height) + maxEdge-1) / maxEdge;
    frame.width = (plane.Width+step-1)/step;
    frame.height = (plane.Height+step-1)/step;
    frame.stride = frame.width*4;
    frame.pixels.resize(frame.stride*frame.height);
    const auto src = memory.data() + first;
    if (step == 1 && plane.Stride == int(frame.stride)) {
        std::memcpy(frame.pixels.data(), src, frame.pixels.size());
        return;
    }
    for (unsigned y=0; y<frame.height; ++y) {
        const auto row = src + int64_t(y)*step*plane.Stride;
        auto dst = frame.pixels.data() + y*frame.stride;
        if (step == 1) std::memcpy(dst, row, frame.stride);
        else for (unsigned x=0; x<frame.width; ++x) std::memcpy(dst+x*4, row+x*step*4, 4);
    }
}

std::wstring cameraError(HRESULT hr, const wchar_t* detail)
{
    if (hr == E_ACCESSDENIED || hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DISABLED_BY_POLICY))
        return L"Allow desktop apps to access the camera in Windows privacy settings.";
    if (hr == MF_E_VIDEO_RECORDING_DEVICE_INVALIDATED || hr == HRESULT_FROM_WIN32(ERROR_DEVICE_NOT_CONNECTED))
        return L"Camera disconnected. Reconnect it and restart tracking.";
    if (hr == MF_E_VIDEO_RECORDING_DEVICE_PREEMPTED || hr == MF_E_HW_MFT_FAILED_START_STREAMING ||
        hr == HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION) || hr == HRESULT_FROM_WIN32(ERROR_BUSY))
        return L"Camera busy or not shareable. Close other camera apps and restart tracking.";
    return *detail ? detail : L"Camera preview stopped. Check the camera and restart tracking.";
}
}

std::vector<Device> enumerate()
{
    Foundation foundation;
    winrt::com_ptr<IMFAttributes> filter;
    winrt::check_hresult(MFCreateAttributes(filter.put(), 1));
    winrt::check_hresult(filter->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));
    Sources sources;
    winrt::check_hresult(MFEnumDeviceSources(filter.get(), &sources.items, &sources.count));
    std::vector<Device> result;
    result.reserve(sources.count);
    // Never activate, sort or drop entries: Argus opens by position in this list.
    for (UINT32 i=0; i<sources.count; ++i) {
        auto& device = result.emplace_back();
        device.id = attribute(sources.items[i], MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK);
        device.name = attribute(sources.items[i], MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME);
        if (device.name.empty()) device.name = L"Camera " + std::to_wstring(i+1);
    }
    return result;
}

// One MTA serializes opens and closes. Never call the driver under the mailbox mutex.
struct Preview::State : std::enable_shared_from_this<State> {
    std::mutex mutex;
    std::condition_variable changed;
    uint64_t generation = 0, waiting = 0;
    bool running = false, completed = false;
    std::wstring requested, message;
    std::unique_ptr<Frame> pending, spare;

    void reset()
    {
        ++generation;
        requested.clear();
        message.clear();
        pending.reset();
        spare.reset();
        changed.notify_one();
    }

    void fail(uint64_t ticket, std::wstring reason)
    {
        std::lock_guard lock(mutex);
        if (ticket != generation) return;
        reset();
        message = std::move(reason);
    }

    // A new request wakes a pending Initialize/CreateReader/Start immediately.
    // Its old completion callback cannot signal a subsequent camera's operation.
    template<class Start>
    auto await(uint64_t ticket, Start start)
    {
        {
            std::lock_guard lock(mutex);
            if (ticket != generation) throw winrt::hresult_canceled();
            waiting = ticket;
            completed = false;
        }
        auto operation = start();
        operation.Completed([weak=weak_from_this(), ticket](const auto&, auto) {
            if (auto self = weak.lock()) {
                std::lock_guard lock(self->mutex);
                if (ticket != self->waiting) return;
                self->completed = true;
                self->changed.notify_one();
            }
        });
        std::unique_lock lock(mutex);
        const bool ready = changed.wait_for(lock, 15s, [&]{ return completed || ticket != generation; });
        if (!completed) {
            // Cancel only requests cancellation. Drain the completion before
            // closing the reader/capture, even when a newer request is queued.
            lock.unlock();
            operation.Cancel();
            lock.lock();
            if (!changed.wait_for(lock, 5s, [&]{ return completed; }) || !ready)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT), L"Camera preview timed out. Restart tracking.");
        }
        lock.unlock();
        return operation.GetResults();
    }

    MediaFrameReader openReader(uint64_t ticket, const MediaCapture& camera, const MediaFrameSource& source)
    {
        const auto size = thumbnail(source);
        const auto bgra = MediaEncodingSubtypes::Bgra8();
        // Some drivers expose a stream but no scaler or BGRA transform. In
        // that case read its native CPU bitmap and convert only sampled frames.
        for (int mode = size.Width && size.Height ? 0 : 1; mode <= 2; ++mode) {
            MediaFrameReader reader{nullptr};
            MediaFrameReaderStartStatus status;
            try {
                reader = await(ticket, [&] {
                    if (mode == 0) return camera.CreateFrameReaderAsync(source, bgra, size);
                    if (mode == 1) return camera.CreateFrameReaderAsync(source, bgra);
                    return camera.CreateFrameReaderAsync(source);
                });
                reader.AcquisitionMode(MediaFrameReaderAcquisitionMode::Realtime);
                status = await(ticket, [&]{ return reader.StartAsync(); });
            } catch (const winrt::hresult_error& e) {
                const HRESULT hr = e.code();
                if (hr != E_INVALIDARG && hr != E_NOTIMPL && hr != MF_E_INVALIDMEDIATYPE &&
                    hr != MF_E_UNSUPPORTED_FORMAT && hr != MF_E_TOPO_CODEC_NOT_FOUND) throw;
                status = MediaFrameReaderStartStatus::OutputFormatNotSupported;
            }
            if (status == MediaFrameReaderStartStatus::Success) return reader;
            if (reader) reader.Close();
            if (status == MediaFrameReaderStartStatus::OutputFormatNotSupported) continue;
            if (status == MediaFrameReaderStartStatus::ExclusiveControlNotAvailable ||
                status == MediaFrameReaderStartStatus::DeviceNotAvailable)
                throw winrt::hresult_error(E_FAIL, L"Camera unavailable for shared preview. Check other camera apps.");
            throw winrt::hresult_error(E_FAIL, L"Could not start the shared camera preview.");
        }
        throw winrt::hresult_error(E_FAIL, L"This camera's video format is not supported for preview.");
    }

    void poll(uint64_t ticket, const MediaFrameReader& reader)
    {
        std::unique_ptr<Frame> next;
        auto due = Clock::now(), last = due;
        std::unique_lock lock(mutex);
        while (!changed.wait_until(lock, due, [&]{ return ticket != generation; })) {
            if (!next) next = std::move(spare);
            lock.unlock();
            const auto now = Clock::now();
            due = now + 42ms;
            if (auto sample = reader.TryAcquireLatestFrame()) {
                if (!next) next = std::make_unique<Frame>();
                copyFrame(sample, *next);
                sample.Close();
                last = now;
            } else {
                if (now-last > 5s)
                    throw winrt::hresult_error(E_FAIL, L"No video from the camera. Check its connection and restart tracking.");
                lock.lock();
                continue;
            }
            lock.lock();
            if (ticket != generation) break;
            pending.swap(next);
        }
    }

    void stream(uint64_t ticket, const std::wstring& id)
    {
        Apartment apartment;
        MediaCaptureInitializationSettings settings;
        settings.VideoDeviceId(id);
        settings.StreamingCaptureMode(StreamingCaptureMode::Video);
        settings.SharingMode(MediaCaptureSharingMode::SharedReadOnly);
        settings.MemoryPreference(MediaCaptureMemoryPreference::Cpu);
        MediaCapture camera;
        auto failed = camera.Failed(winrt::auto_revoke, [weak=weak_from_this(), ticket](const auto&, const auto& args) {
            if (auto self = weak.lock()) self->fail(ticket, cameraError(args.Code(), args.Message().c_str()));
        });
        MediaFrameReader reader{nullptr};
        try {
            await(ticket, [&]{ return camera.InitializeAsync(settings); });
            reader = openReader(ticket, camera, videoSource(camera));
            poll(ticket, reader);
        } catch (const winrt::hresult_error& e) {
            fail(ticket, cameraError(e.code(), e.message().c_str()));
        }
        failed.revoke();
        if (reader) {
            try { reader.StopAsync().get(); }
            catch (const winrt::hresult_error& e) { fail(ticket, cameraError(e.code(), e.message().c_str())); }
            reader.Close();
            reader = nullptr;
        }
        camera.Close();
    }

    void run()
    {
        std::unique_lock lock(mutex);
        while (!requested.empty()) {
            const auto id = std::exchange(requested, {});
            const auto ticket = generation;
            lock.unlock();
            try {
                stream(ticket, id);
            } catch (const winrt::hresult_error& e) {
                fail(ticket, cameraError(e.code(), e.message().c_str()));
            } catch (const std::exception& e) {
                fail(ticket, winrt::to_hstring(e.what()).c_str());
            }
            lock.lock();
        }
        running = false;
    }
};

Preview::Preview() : state(std::make_shared<State>()) {}
Preview::~Preview()
{
    stop();
    if (worker.valid()) worker.wait();
}

void Preview::start(const std::wstring& id)
{
    std::lock_guard lock(state->mutex);
    state->reset();
    if (id.empty()) {
        state->message = L"No camera ID for preview. Refresh the camera list.";
        return;
    }
    state->requested = id;
    if (state->running) return;
    worker = std::async(std::launch::async, &State::run, state).share();
    state->running = true;
}

std::shared_future<void> Preview::stop()
{
    std::lock_guard lock(state->mutex);
    state->reset();
    return worker;
}

bool Preview::idle() const
{
    return !worker.valid() || worker.wait_for(0s)==std::future_status::ready;
}

std::shared_ptr<const Frame> Preview::latest() const
{
    std::unique_lock lock(state->mutex);
    if (!state->pending) return {};
    auto frame = std::move(state->pending);
    const auto ticket = state->generation;
    lock.unlock();
    // Reuse the large pixel storage only once the last UI reference is gone.
    return {frame.release(), [weak=std::weak_ptr<State>(state), ticket](Frame* raw) {
        std::unique_ptr<Frame> retired(raw);
        if (auto self = weak.lock()) {
            std::lock_guard lock(self->mutex);
            if (ticket == self->generation && !self->spare) self->spare = std::move(retired);
        }
    }};
}

std::wstring Preview::error() const
{
    std::lock_guard lock(state->mutex);
    return state->message;
}
}
