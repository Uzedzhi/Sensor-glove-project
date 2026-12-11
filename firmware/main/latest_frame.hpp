#pragma once

#include <mutex>
#include <optional>

#include "../../common/radio_protocol.hpp"

// Опрос не ждёт отправителя. Блокировка защищает только копирование одного кадра.
class LatestFrame {
public:
    void Publish(const Radio::Frame& frame) {
        const std::unique_lock lock(mutex_, std::try_to_lock);
        if (lock.owns_lock())
            latest_ = frame;
    }

    std::optional<Radio::Frame> Take() {
        const std::lock_guard lock(mutex_);
        const auto frame = latest_;
        latest_.reset();
        return frame;
    }

private:
    std::mutex mutex_;
    std::optional<Radio::Frame> latest_;
};
