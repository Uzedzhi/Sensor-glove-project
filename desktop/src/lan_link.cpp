#include "lan_link.hpp"

#include <QMessageAuthenticationCode>
#include <QNetworkDatagram>

bool LanHash(const Radio::Key& key, const std::uint8_t* bytes, std::size_t size, std::uint8_t* tag) {
    const auto mac = QMessageAuthenticationCode::hash(
        QByteArrayView(reinterpret_cast<const char*>(bytes), size),
        QByteArrayView(reinterpret_cast<const char*>(key.data()), key.size()), QCryptographicHash::Sha256);
    if (mac.size() != Radio::TagBytes)
        return false;
    std::copy(mac.begin(), mac.end(), tag);
    return true;
}

LanLink::LanLink(QObject* parent) : QObject(parent) {
    deadline_.setSingleShot(true);
    connect(&socket_, &QUdpSocket::readyRead, this, &LanLink::Read);
    connect(&heartbeat_, &QTimer::timeout, this, &LanLink::Heartbeat);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        const auto hadStream = streaming_;
        Stop();
        emit Lost(hadStream);
    });
}

bool LanLink::Start(const Radio::Endpoint& endpoint) {
    Stop();
    quint32 address = 0;
    for (int i = 0; i < 4; ++i)
        address = (address << 8) | endpoint[i];
    host_.setAddress(address);
    port_ = Radio::Get16(endpoint.data() + 4);
    if (!address || !port_ || !socket_.bind(QHostAddress(QHostAddress::AnyIPv4), 0))
        return false;

    std::copy_n(endpoint.begin() + 6, session_.size(), session_.begin());
    std::copy_n(endpoint.begin() + 14, key_.size(), key_.begin());
    heartbeat_.start(100);
    deadline_.start(3500);
    Heartbeat();
    return true;
}

void LanLink::Stop() {
    heartbeat_.stop();
    deadline_.stop();
    socket_.close();
    received_ = sent_ = 0;
    streaming_ = false;
    key_ = {};
}

void LanLink::Heartbeat() {
    const auto packet = Radio::Seal(Radio::Heartbeat, session_, key_, ++sent_,
                                    std::array<std::uint8_t, 0>{}, LanHash);
    if (packet)
        socket_.writeDatagram(reinterpret_cast<const char*>(packet->data()), packet->size(), host_, port_);
}

void LanLink::Read() {
    QByteArray latest;
    while (socket_.hasPendingDatagrams()) {
        const auto datagram = socket_.receiveDatagram(Radio::Datagram<20>{}.size() + 1);
        if (datagram.senderAddress() != host_ || datagram.senderPort() != port_)
            continue;

        const auto packet = datagram.data();
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(packet.constData());
        const auto counter = Radio::Verify<20>(Radio::Data, session_, key_, bytes, packet.size(), LanHash);
        if (!counter || *counter <= received_ || !Radio::Decode(bytes + Radio::HeaderBytes, 20))
            continue;

        received_ = *counter;
        latest = packet.mid(Radio::HeaderBytes, 20);
    }

    if (latest.isEmpty())
        return;

    deadline_.start(250);
    if (!streaming_) {
        streaming_ = true;
        emit Ready();
    }
    emit Frame(latest);
}
