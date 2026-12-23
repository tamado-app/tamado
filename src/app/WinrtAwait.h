#pragma once

// Bounded wait for a WinRT asynchronous operation. `.get()` waits forever when the other side (a media
// player, the Bluetooth service) hangs, which used to block the exit of Tamado.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>

#include <winrt/Windows.Foundation.h>

namespace tamado {

template <typename T>
struct AsyncWaitState {
    std::mutex mtx;
    std::condition_variable cv;
    bool done = false;
    winrt::Windows::Foundation::AsyncStatus status = winrt::Windows::Foundation::AsyncStatus::Started;
    std::optional<T> value;
};

// nullopt: timeout, stop request, failure or cancellation.
template <typename T>
std::optional<T> AwaitWithTimeout(
    const winrt::Windows::Foundation::IAsyncOperation<T>& op,
    int timeoutMs,
    const std::atomic<bool>& stopFlag) {
    using winrt::Windows::Foundation::AsyncStatus;
    if (!op) return std::nullopt;

    auto state = std::make_shared<AsyncWaitState<T>>();
    op.Completed([state](const winrt::Windows::Foundation::IAsyncOperation<T>& sender, AsyncStatus asyncStatus) {
        std::optional<T> res;
        if (asyncStatus == AsyncStatus::Completed) {
            try {
                res = sender.GetResults();
            } catch (...) {
            }
        }
        {
            std::lock_guard<std::mutex> lk(state->mtx);
            state->status = asyncStatus;
            state->value = std::move(res);
            state->done = true;
        }
        state->cv.notify_all();
    });

    int elapsed = 0;
    std::unique_lock<std::mutex> lk(state->mtx);
    while (!state->done) {
        if (stopFlag.load() || elapsed >= timeoutMs) {
            lk.unlock();
            try {
                op.Cancel();
            } catch (...) {
            }
            return std::nullopt;
        }
        const int step = std::min(100, timeoutMs - elapsed);
        state->cv.wait_for(lk, std::chrono::milliseconds(step));
        elapsed += step;
    }

    if (state->status == AsyncStatus::Completed) {
        return state->value;
    }
    return std::nullopt;
}

} // namespace tamado
