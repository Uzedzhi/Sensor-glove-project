#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace Radio {
constexpr char ServiceUuid[] = "eaab0001-4f34-4a24-8a3c-208f3f725f65";
constexpr char CommandUuid[] = "eaab0002-4f34-4a24-8a3c-208f3f725f65";
constexpr char TelemetryUuid[] = "eaab0003-4f34-4a24-8a3c-208f3f725f65";
constexpr char StatusUuid[] = "eaab0004-4f34-4a24-8a3c-208f3f725f65";

enum Command : std::uint8_t { StartBle = 1, StartWifi = 7 };
enum Status : std::uint8_t { WifiError = 2, WifiAccessInfo = 5 };

struct Measurement {
    std::uint16_t timeMs = 0;
    bool orientation = false;
    std::array<std::int16_t, 4> quaternion{};
    std::uint8_t calibration = 0;
    std::array<int, 4> flex{{-1, -1, -1, -1}};
};

// Версия/флаги, время по модулю 65536, WXYZ Q14, калибровка, Flex D0–D3.
// Little-endian, 20 байт полезной нагрузки одного GATT-уведомления.
using Frame = std::array<std::uint8_t, 20>;

constexpr void Put16(std::uint8_t* bytes, std::uint16_t value) {
    bytes[0] = value & 0xff;
    bytes[1] = value >> 8;
}

constexpr std::uint16_t Get16(const std::uint8_t* bytes) {
    return bytes[0] | (bytes[1] << 8);
}

constexpr int Signed16(const std::uint8_t* bytes) {
    const auto value = Get16(bytes);
    return value < 0x8000 ? value : int(value) - 0x10000;
}

constexpr Frame Encode(const Measurement& sample) {
    Frame bytes{};
    bytes[0] = 0x10 | sample.orientation;
    Put16(bytes.data() + 1, sample.timeMs);
    for (int i = 0; i < 4; ++i) {
        Put16(bytes.data() + 3 + 2 * i, sample.orientation ? sample.quaternion[i] : 0);
        Put16(bytes.data() + 12 + 2 * i, sample.flex[i]);
    }
    bytes[11] = sample.orientation ? sample.calibration : 0;
    return bytes;
}

constexpr std::optional<Measurement> Decode(const std::uint8_t* bytes, std::size_t size) {
    if (size != Frame{}.size() || (bytes[0] & 0xfe) != 0x10)
        return {};

    Measurement sample;
    sample.orientation = bytes[0] & 1;
    sample.timeMs = Get16(bytes + 1);
    sample.calibration = bytes[11];

    for (int i = 0; i < 4; ++i) {
        sample.quaternion[i] = Signed16(bytes + 3 + 2 * i);
        sample.flex[i] = Signed16(bytes + 12 + 2 * i);
        if (sample.flex[i] < -1 || sample.flex[i] > 4095)
            return {};
    }
    return sample;
}
} // namespace Radio
