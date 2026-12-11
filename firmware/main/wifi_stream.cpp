#include "wifi_stream.hpp"

#include "sdkconfig.h"
#if CONFIG_BT_NIMBLE_ENABLED

#include <atomic>
#include <cstring>

#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "psa/crypto.h"

namespace {
int socketFd = -1;
Radio::Key key;
mbedtls_svc_key_id_t macKey = MBEDTLS_SVC_KEY_ID_INIT;
Radio::SessionId session;
std::uint32_t received = 0, sent = 0;
sockaddr_in subscriber{};
std::int64_t lastHeartbeat = 0;
std::atomic_bool streaming{false};

constexpr auto MacAlgorithm = PSA_ALG_HMAC(PSA_ALG_SHA_256);

bool Hash(const Radio::Key&, const std::uint8_t* bytes, std::size_t size, std::uint8_t* tag) {
    std::size_t count = 0;
    return psa_mac_compute(macKey, MacAlgorithm, bytes, size, tag, Radio::TagBytes, &count) == PSA_SUCCESS &&
           count == Radio::TagBytes;
}
} // namespace

namespace WifiStream {
std::optional<Radio::Endpoint> Open(std::uint32_t address) {
    Close();
    socketFd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socketFd < 0)
        return {};

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(Radio::TelemetryPort);
    local.sin_addr.s_addr = address;
    if (fcntl(socketFd, F_SETFL, O_NONBLOCK) < 0 ||
        bind(socketFd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) < 0) {
        Close();
        return {};
    }

    esp_fill_random(key.data(), key.size());
    esp_fill_random(session.data(), session.size());
    auto attributes = psa_key_attributes_init();
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_algorithm(&attributes, MacAlgorithm);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    if (psa_crypto_init() != PSA_SUCCESS ||
        psa_import_key(&attributes, key.data(), key.size(), &macKey) != PSA_SUCCESS) {
        Close();
        return {};
    }
    Radio::Endpoint endpoint;
    std::memcpy(endpoint.data(), &address, 4);
    Radio::Put16(endpoint.data() + 4, Radio::TelemetryPort);
    std::copy(session.begin(), session.end(), endpoint.begin() + 6);
    std::copy(key.begin(), key.end(), endpoint.begin() + 14);
    return endpoint;
}

void Close() {
    streaming = false;
    if (socketFd >= 0)
        close(socketFd);
    socketFd = -1;
    subscriber = {};
    lastHeartbeat = 0;
    received = sent = 0;
    key = {};
    psa_destroy_key(macKey);
    macKey = MBEDTLS_SVC_KEY_ID_INIT;
}

void Poll() {
    if (socketFd < 0)
        return;

    const auto now = esp_timer_get_time();
    for (int i = 0; i < 8; ++i) {
        // Один лишний байт позволяет отвергнуть обрезанную длинную дейтаграмму.
        std::array<std::uint8_t, Radio::Datagram<0>{}.size() + 1> bytes;
        sockaddr_in source{};
        socklen_t addressSize = sizeof(source);
        const auto count = recvfrom(socketFd, bytes.data(), bytes.size(), 0,
                                    reinterpret_cast<sockaddr*>(&source), &addressSize);
        if (count < 0)
            break;

        const auto counter = Radio::Verify<0>(Radio::Heartbeat, session, key, bytes.data(), count, Hash);
        if (!counter || *counter <= received)
            continue;
        if (received && (source.sin_addr.s_addr != subscriber.sin_addr.s_addr ||
                         source.sin_port != subscriber.sin_port))
            continue;

        received = *counter;
        subscriber = source;
        lastHeartbeat = now;
        streaming = true;
    }

    if (streaming && now - lastHeartbeat > 700000)
        streaming = false;
}

void Send(const Radio::Frame& frame) {
    if (!streaming)
        return;

    const auto packet = Radio::Seal(Radio::Data, session, key, ++sent, frame, Hash);
    if (packet)
        sendto(socketFd, packet->data(), packet->size(), 0,
               reinterpret_cast<const sockaddr*>(&subscriber), sizeof(subscriber));
}

bool Active() {
    return streaming;
}
} // namespace WifiStream
#endif
