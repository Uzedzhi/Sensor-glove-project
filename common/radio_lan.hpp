#pragma once

#include <algorithm>

#include "radio_protocol.hpp"

namespace Radio {
constexpr std::uint16_t TelemetryPort = 49300;
constexpr std::size_t HeaderBytes = 13;
constexpr std::size_t TagBytes = 32;
constexpr std::size_t EndpointBytes = 46;
constexpr std::size_t WifiPasswordBytes = 16;
constexpr std::size_t WifiAccessBytes = EndpointBytes + WifiPasswordBytes;
constexpr char WifiSsid[] = "Glove-ESP";
constexpr std::uint8_t Heartbeat = 1;
constexpr std::uint8_t Data = 2;

using Key = std::array<std::uint8_t, TagBytes>;
using SessionId = std::array<std::uint8_t, 8>;
using Endpoint = std::array<std::uint8_t, EndpointBytes>;
using WifiAccess = std::array<std::uint8_t, WifiAccessBytes>;


template <std::size_t N>
using Datagram = std::array<std::uint8_t, HeaderBytes + N + TagBytes>;

template <std::size_t N, typename Hash>
std::optional<Datagram<N>> Seal(std::uint8_t type, const SessionId& session, const Key& key,
                                std::uint32_t counter, const std::array<std::uint8_t, N>& payload, Hash hash) {
    Datagram<N> packet{};
    packet[0] = type;
    std::copy(session.begin(), session.end(), packet.begin() + 1);
    for (unsigned i = 0; i < 4; ++i)
        packet[9 + i] = counter >> (8 * i);
    std::copy(payload.begin(), payload.end(), packet.begin() + HeaderBytes);

    if (!hash(key, packet.data(), HeaderBytes + N, packet.data() + HeaderBytes + N))
        return {};
    return packet;
}

template <std::size_t N, typename Hash>
std::optional<std::uint32_t> Verify(std::uint8_t type, const SessionId& session, const Key& key,
                                    const std::uint8_t* bytes, std::size_t size, Hash hash) {
    if (size != Datagram<N>{}.size() || bytes[0] != type ||
        !std::equal(session.begin(), session.end(), bytes + 1))
        return {};

    Key tag;
    if (!hash(key, bytes, HeaderBytes + N, tag.data()))
        return {};

    unsigned mismatch = 0;
    for (unsigned i = 0; i < TagBytes; ++i)
        mismatch |= tag[i] ^ bytes[HeaderBytes + N + i];
    if (mismatch)
        return {};

    std::uint32_t counter = 0;
    for (unsigned i = 0; i < 4; ++i)
        counter |= std::uint32_t(bytes[9 + i]) << (8 * i);
    return counter;
}
}
