#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tamado {

struct MediaSnapshot {
    bool hasSession = false;
    bool isPlaying = false;
    std::wstring title;
    std::wstring artist;
    bool hasArt = false;
    int artWidth = 0;
    int artHeight = 0;
    std::vector<uint8_t> artPbgra;
    uint32_t artGlowRgb = 0; // 0xRRGGBB
};

class MediaController {
public:
    using ChangeCallback = std::function<void()>;

    MediaController() = default;
    ~MediaController();

    MediaController(const MediaController&) = delete;
    MediaController& operator=(const MediaController&) = delete;

    void Initialize(ChangeCallback onChanged);
    void Shutdown();

    MediaSnapshot GetSnapshot() const;
    void PlayPause();
    void Next();
    void Previous();

private:
    enum class Command {
        PlayPause,
        Next,
        Previous
    };

    void WorkerLoop();
    void PostCommand(Command cmd);

    mutable std::mutex mutex_;
    MediaSnapshot snapshot_{};
    ChangeCallback onChanged_;
    std::atomic<bool> stopRequested_{false};
    std::thread worker_;
    std::atomic<unsigned long> workerThreadId_{0};
};

} // namespace tamado
