#include "audio/MediaController.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include <windows.h>
#include <wincodec.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include "app/WinrtAwait.h"

namespace tamado {

namespace {

using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

// A player that hangs must not hang this thread (and the exit of Tamado) with it.
constexpr int kPlayerTimeoutMs = 3000;

constexpr UINT WM_MEDIA_CMD = WM_APP + 50;
constexpr UINT WM_MEDIA_SESSION = WM_APP + 12;
constexpr UINT WM_MEDIA_STATE = WM_APP + 13;
constexpr UINT WM_MEDIA_RETRY_ART = WM_APP + 14;

struct MediaEventQueue {
    std::mutex mutex;
    DWORD thread = 0;
    bool sessionQueued = false;
    bool stateQueued = false;

    void Post(UINT message, bool& queued) {
        std::lock_guard lock(mutex);
        if (thread && !queued) queued = PostThreadMessageW(thread, message, 0, 0) != FALSE;
    }
};

struct CachedMediaArt {
    std::wstring trackKey;
    uint64_t rawHash = 0;
    size_t rawSize = 0;
    bool hasArt = false;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pbgra;
    uint32_t glowRgb = 0;
    int retryCount = 0;
};

uint64_t HashBytesFnv1a(const std::vector<uint8_t>& data) {
    uint64_t h = 14695981039346656037ULL;
    const size_t step = std::max<size_t>(1, data.size() / 2048);
    for (size_t i = 0; i < data.size(); i += step) {
        h ^= data[i];
        h *= 1099511628211ULL;
    }
    h ^= static_cast<uint64_t>(data.size());
    return h;
}

uint32_t ExtractArtworkGlowRgb(const std::vector<uint8_t>& pbgra, int width, int height) {
    if (pbgra.empty() || width <= 0 || height <= 0) return 0;
    double sumR = 0.0, sumG = 0.0, sumB = 0.0, sumW = 0.0;
    double fallbackR = 0.0, fallbackG = 0.0, fallbackB = 0.0, fallbackW = 0.0;
    const size_t total = static_cast<size_t>(width) * static_cast<size_t>(height);
    for (size_t i = 0; i < total; i += 2) {
        const uint8_t a = pbgra[i * 4 + 3];
        if (a < 180) continue;
        // Unpremultiply safely
        const double invA = 255.0 / static_cast<double>(a);
        const double b = std::clamp(pbgra[i * 4 + 0] * invA, 0.0, 255.0);
        const double g = std::clamp(pbgra[i * 4 + 1] * invA, 0.0, 255.0);
        const double r = std::clamp(pbgra[i * 4 + 2] * invA, 0.0, 255.0);
        const double mx = std::max({r, g, b});
        const double mn = std::min({r, g, b});
        const double chroma = (mx - mn) / 255.0;
        const double luma = (0.299 * r + 0.587 * g + 0.114 * b) / 255.0;

        fallbackR += r;
        fallbackG += g;
        fallbackB += b;
        fallbackW += 1.0;

        if (luma < 0.10 || luma > 0.92) continue;
        const double weight = 0.15 + chroma * chroma * 4.0;
        sumR += r * weight;
        sumG += g * weight;
        sumB += b * weight;
        sumW += weight;
    }
    double r = 0.0, g = 0.0, b = 0.0;
    if (sumW > 0.001) {
        r = sumR / sumW;
        g = sumG / sumW;
        b = sumB / sumW;
    } else if (fallbackW > 0.001) {
        r = fallbackR / fallbackW;
        g = fallbackG / fallbackW;
        b = fallbackB / fallbackW;
    } else {
        return 0;
    }
    const uint8_t r8 = static_cast<uint8_t>(std::clamp(std::lround(r), 0L, 255L));
    const uint8_t g8 = static_cast<uint8_t>(std::clamp(std::lround(g), 0L, 255L));
    const uint8_t b8 = static_cast<uint8_t>(std::clamp(std::lround(b), 0L, 255L));
    return (static_cast<uint32_t>(r8) << 16) | (static_cast<uint32_t>(g8) << 8) | static_cast<uint32_t>(b8);
}

bool DecodeThumbnailBytesToPbgra(const std::vector<uint8_t>& raw, CachedMediaArt& out) {
    if (raw.empty()) return false;
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) || !wic) {
        return false;
    }
    bool ok = false;
    IWICStream* stream = nullptr;
    if (SUCCEEDED(wic->CreateStream(&stream)) && stream) {
        if (SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(raw.data()), static_cast<DWORD>(raw.size())))) {
            IWICBitmapDecoder* decoder = nullptr;
            if (SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) && decoder) {
                IWICBitmapFrameDecode* frame = nullptr;
                if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
                    UINT srcW = 0, srcH = 0;
                    if (SUCCEEDED(frame->GetSize(&srcW, &srcH)) && srcW > 0 && srcH > 0) {
                        constexpr UINT kMaxArtDim = 72;
                        UINT dstW = srcW;
                        UINT dstH = srcH;
                        if (srcW > kMaxArtDim || srcH > kMaxArtDim) {
                            if (srcW >= srcH) {
                                dstW = kMaxArtDim;
                                dstH = std::max<UINT>(1, static_cast<UINT>(std::lround(static_cast<double>(srcH) * kMaxArtDim / srcW)));
                            } else {
                                dstH = kMaxArtDim;
                                dstW = std::max<UINT>(1, static_cast<UINT>(std::lround(static_cast<double>(srcW) * kMaxArtDim / srcH)));
                            }
                        }
                        IWICBitmapSource* source = frame;
                        IWICBitmapScaler* scaler = nullptr;
                        if ((dstW != srcW || dstH != srcH) && SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && scaler) {
                            if (SUCCEEDED(scaler->Initialize(frame, dstW, dstH, WICBitmapInterpolationModeFant))) {
                                source = scaler;
                            }
                        }
                        IWICFormatConverter* conv = nullptr;
                        if (SUCCEEDED(wic->CreateFormatConverter(&conv)) && conv) {
                            if (SUCCEEDED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
                                out.width = static_cast<int>(dstW);
                                out.height = static_cast<int>(dstH);
                                out.pbgra.resize(static_cast<size_t>(dstW) * dstH * 4);
                                if (SUCCEEDED(conv->CopyPixels(nullptr, dstW * 4,
                                        static_cast<UINT>(out.pbgra.size()), out.pbgra.data()))) {
                                    out.glowRgb = ExtractArtworkGlowRgb(out.pbgra, out.width, out.height);
                                    out.hasArt = true;
                                    ok = true;
                                } else {
                                    out.pbgra.clear();
                                }
                            }
                            conv->Release();
                        }
                        if (scaler) scaler->Release();
                    }
                    frame->Release();
                }
                decoder->Release();
            }
        }
        stream->Release();
    }
    wic->Release();
    return ok;
}

MediaSnapshot ReadSessionSnapshot(
    const GlobalSystemMediaTransportControlsSession& session,
    CachedMediaArt& artCache,
    bool allowArtQuery,
    bool& needArtRetry,
    const std::atomic<bool>& stop) {
    needArtRetry = false;
    MediaSnapshot snap;
    if (!session) {
        artCache = {};
        return snap;
    }

    try {
        auto pb = session.GetPlaybackInfo();
        if (pb) {
            snap.isPlaying = (pb.PlaybackStatus() == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing);
        }
        const auto props = AwaitWithTimeout(session.TryGetMediaPropertiesAsync(), kPlayerTimeoutMs, stop).value_or(nullptr);
        if (props) {
            snap.title = std::wstring(props.Title().c_str());
            snap.artist = std::wstring(props.Artist().c_str());
            const std::wstring trackKey = snap.title + L"\x1F" + snap.artist;
            const bool trackChanged = (trackKey != artCache.trackKey);
            const uint64_t prevHash = artCache.rawHash;
            if (trackChanged) {
                artCache = {};
                artCache.trackKey = trackKey;
            }

            // Query thumbnail when track changed, when we don't have artwork yet, or when properties changed again.
            if (trackChanged || !artCache.hasArt || allowArtQuery) {
                bool sameAsPrevTrack = false;
                try {
                    auto thumb = props.Thumbnail();
                    if (thumb) {
                        const auto stream = AwaitWithTimeout(thumb.OpenReadAsync(), kPlayerTimeoutMs, stop).value_or(nullptr);
                        if (stream) {
                            const uint64_t sz = stream.Size();
                            if (sz > 0 && sz <= 4 * 1024 * 1024) {
                                winrt::Windows::Storage::Streams::DataReader reader(stream.GetInputStreamAt(0));
                                const winrt::Windows::Foundation::IAsyncOperation<uint32_t> load =
                                    reader.LoadAsync(static_cast<uint32_t>(sz));
                                const uint32_t loaded = AwaitWithTimeout(load, kPlayerTimeoutMs, stop).value_or(0u);
                                if (loaded > 0) {
                                    std::vector<uint8_t> raw(loaded);
                                    reader.ReadBytes(raw);
                                    const uint64_t h = HashBytesFnv1a(raw);
                                    sameAsPrevTrack = trackChanged && prevHash != 0 && h == prevHash;
                                    if (!artCache.hasArt || h != artCache.rawHash || raw.size() != artCache.rawSize) {
                                        CachedMediaArt decoded;
                                        decoded.trackKey = trackKey;
                                        if (DecodeThumbnailBytesToPbgra(raw, decoded)) {
                                            decoded.rawHash = h;
                                            decoded.rawSize = raw.size();
                                            decoded.retryCount = artCache.retryCount;
                                            artCache = std::move(decoded);
                                        }
                                    }
                                }
                                reader.Close();
                            }
                            stream.Close();
                        }
                    }
                } catch (...) {
                }

                // Many players (Yandex Music, Chrome, Spotify) emit Title/Artist before attaching the new cover.
                // Schedule a bounded retry if artwork is missing or still matches the previous track right on switch.
                if (!artCache.hasArt && !snap.title.empty() && artCache.retryCount < 3) {
                    needArtRetry = true;
                } else if (sameAsPrevTrack && !snap.title.empty() && artCache.retryCount < 2) {
                    needArtRetry = true;
                }
            }

            if (artCache.hasArt && !artCache.pbgra.empty()) {
                snap.hasArt = true;
                snap.artWidth = artCache.width;
                snap.artHeight = artCache.height;
                snap.artPbgra = artCache.pbgra;
                snap.artGlowRgb = artCache.glowRgb;
            }
        }
        snap.hasSession = !snap.title.empty() || !snap.artist.empty() || snap.isPlaying;
    } catch (...) {
        snap.hasSession = false;
    }
    return snap;
}

} // namespace

MediaController::~MediaController() {
    Shutdown();
}

void MediaController::Initialize(ChangeCallback onChanged) {
    if (worker_.joinable()) return;
    onChanged_ = std::move(onChanged);
    stopRequested_.store(false);
    worker_ = std::thread(&MediaController::WorkerLoop, this);
}

void MediaController::Shutdown() {
    stopRequested_.store(true);
    if (const auto thread = workerThreadId_.load()) {
        PostThreadMessageW(thread, WM_QUIT, 0, 0);
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    workerThreadId_.store(0);
    std::lock_guard lock(mutex_);
    snapshot_ = {};
}

MediaSnapshot MediaController::GetSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void MediaController::PlayPause() {
    PostCommand(Command::PlayPause);
}

void MediaController::Next() {
    PostCommand(Command::Next);
}

void MediaController::Previous() {
    PostCommand(Command::Previous);
}

void MediaController::PostCommand(Command cmd) {
    if (const auto thread = workerThreadId_.load()) {
        PostThreadMessageW(thread, WM_MEDIA_CMD, static_cast<WPARAM>(cmd), 0);
    }
}

void MediaController::WorkerLoop() {
    MSG queueMessage{};
    PeekMessageW(&queueMessage, nullptr, 0, 0, PM_NOREMOVE);
    workerThreadId_.store(GetCurrentThreadId());
    auto events = std::make_shared<MediaEventQueue>();
    events->thread = workerThreadId_.load();
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    GlobalSystemMediaTransportControlsSession currentSession{nullptr};
    winrt::event_token propsToken{};
    winrt::event_token pbToken{};
    winrt::event_token curToken{};
    CachedMediaArt artCache{};
    UINT_PTR retryTimer = 0;

    auto cancelRetryTimer = [&]() {
        if (retryTimer != 0) {
            KillTimer(nullptr, retryTimer);
            retryTimer = 0;
        }
    };

    auto updateFromSession = [&](bool allowArtQuery) {
        MediaSnapshot next;
        bool needRetry = false;
        try {
            if (currentSession) {
                next = ReadSessionSnapshot(currentSession, artCache, allowArtQuery, needRetry, stopRequested_);
            } else {
                artCache = {};
            }
        } catch (...) {
        }
        cancelRetryTimer();
        if (needRetry && !stopRequested_.load()) {
            const UINT delayMs = (artCache.retryCount == 0) ? 450U : (artCache.retryCount == 1 ? 1100U : 2200U);
            ++artCache.retryCount;
            retryTimer = SetTimer(nullptr, 0, delayMs, nullptr);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_ = std::move(next);
        }
        if (onChanged_) onChanged_();
    };

    auto attachSession = [&](const GlobalSystemMediaTransportControlsSession& s) {
        cancelRetryTimer();
        try {
            if (currentSession) {
                if (propsToken.value != 0) currentSession.MediaPropertiesChanged(propsToken);
                if (pbToken.value != 0) currentSession.PlaybackInfoChanged(pbToken);
            }
        } catch (...) {
        }
        propsToken = {};
        pbToken = {};
        currentSession = s;

        if (currentSession) {
            try {
                const auto postProps = [events](auto&&, auto&&) {
                    events->Post(WM_MEDIA_STATE, events->stateQueued);
                };
                const auto postPb = [events](auto&&, auto&&) {
                    events->Post(WM_MEDIA_RETRY_ART, events->stateQueued);
                };
                propsToken = currentSession.MediaPropertiesChanged(postProps);
                pbToken = currentSession.PlaybackInfoChanged(postPb);
            } catch (...) {
            }
        }
        updateFromSession(true);
    };

    try {
        // Right after sign-in the media service may still be starting: a few bounded tries.
        for (int attempt = 0; attempt < 6 && !manager && !stopRequested_.load(); ++attempt) {
            try {
                manager = AwaitWithTimeout(GlobalSystemMediaTransportControlsSessionManager::RequestAsync(), 10000,
                                           stopRequested_).value_or(nullptr);
            } catch (...) {
            }
            for (int i = 0; i < 50 && !manager && !stopRequested_.load(); ++i) Sleep(100);
        }
        if (manager) {
            curToken = manager.CurrentSessionChanged([events](auto&&, auto&&) {
                events->Post(WM_MEDIA_SESSION, events->sessionQueued);
            });
            attachSession(manager.GetCurrentSession());
        }
    } catch (...) {
    }

    MSG msg{};
    while (!stopRequested_.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_TIMER && retryTimer != 0 && msg.wParam == retryTimer) {
            cancelRetryTimer();
            updateFromSession(true);
        } else if (msg.message == WM_MEDIA_SESSION) {
            {
                std::lock_guard lock(events->mutex);
                events->sessionQueued = false;
            }
            try {
                if (manager) attachSession(manager.GetCurrentSession());
            } catch (...) {
            }
        } else if (msg.message == WM_MEDIA_STATE) {
            {
                std::lock_guard lock(events->mutex);
                events->stateQueued = false;
            }
            updateFromSession(true);
        } else if (msg.message == WM_MEDIA_RETRY_ART) {
            {
                std::lock_guard lock(events->mutex);
                events->stateQueued = false;
            }
            updateFromSession(!artCache.hasArt);
        } else if (msg.message == WM_MEDIA_CMD && currentSession) {
            try {
                switch (static_cast<Command>(msg.wParam)) {
                case Command::PlayPause:
                    AwaitWithTimeout(currentSession.TryTogglePlayPauseAsync(), kPlayerTimeoutMs, stopRequested_);
                    break;
                case Command::Next:
                    AwaitWithTimeout(currentSession.TrySkipNextAsync(), kPlayerTimeoutMs, stopRequested_);
                    break;
                case Command::Previous:
                    AwaitWithTimeout(currentSession.TrySkipPreviousAsync(), kPlayerTimeoutMs, stopRequested_);
                    break;
                }
                updateFromSession(true);
            } catch (...) {
            }
        }
    }
    cancelRetryTimer();

    {
        std::lock_guard lock(events->mutex);
        events->thread = 0;
    }
    try {
        if (currentSession) {
            if (propsToken.value != 0) currentSession.MediaPropertiesChanged(propsToken);
            if (pbToken.value != 0) currentSession.PlaybackInfoChanged(pbToken);
        }
        if (manager && curToken.value != 0) {
            manager.CurrentSessionChanged(curToken);
        }
    } catch (...) {
    }
    currentSession = nullptr;
    manager = nullptr;
    winrt::uninit_apartment();
}

} // namespace tamado
