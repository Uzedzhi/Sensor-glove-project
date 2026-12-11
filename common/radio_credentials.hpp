#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace Radio {
constexpr bool ValidCredentialsSize(std::size_t ssid, std::size_t password) {
    return ssid > 0 && ssid <= 32 && (password == 0 || (password >= 8 && password <= 63));
}

struct Credentials {
    std::uint8_t ssidSize = 0;
    std::uint8_t passwordSize = 0;
    std::array<std::uint8_t, 95> bytes{};

    std::size_t Size() const { return ssidSize + passwordSize; }

    bool Valid() const {
        return ValidCredentialsSize(ssidSize, passwordSize) &&
               std::find(bytes.begin(), bytes.begin() + Size(), 0) == bytes.begin() + Size();
    }
};

// По BLE приходят последовательные части длиной до 18 байт каждая.
class CredentialTransfer {
public:
    bool Begin(std::uint8_t ssid, std::uint8_t password) {
        Reset();
        if (!ValidCredentialsSize(ssid, password))
            return false;
        credentials_.ssidSize = ssid;
        credentials_.passwordSize = password;
        return true;
    }

    bool Part(std::size_t offset, const std::uint8_t* bytes, std::size_t size) {
        if (offset != received_ || size == 0 || size > 18 || size > credentials_.Size() - received_) {
            Reset();
            return false;
        }
        std::copy_n(bytes, size, credentials_.bytes.begin() + received_);
        received_ += size;
        return true;
    }

    std::optional<Credentials> Finish() {
        std::optional<Credentials> done;
        if (received_ == credentials_.Size() && credentials_.Valid())
            done = credentials_;
        Reset();
        return done;
    }

    void Reset() {
        credentials_ = {};
        received_ = 0;
    }

private:
    Credentials credentials_;
    std::size_t received_ = 0;
};
}
