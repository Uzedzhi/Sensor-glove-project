#pragma once

#include <QHostAddress>
#include <QTimer>
#include <QUdpSocket>

#include "../../common/radio_lan.hpp"

bool LanHash(const Radio::Key& key, const std::uint8_t* bytes, std::size_t size, std::uint8_t* tag);

class LanLink : public QObject {
    Q_OBJECT

public:
    explicit LanLink(QObject* parent = nullptr);

    bool Start(const Radio::Endpoint& endpoint);
    void Stop();
    bool Streaming() const { return streaming_; }

signals:
    void Ready();
    void Frame(const QByteArray& frame);
    void Lost(bool hadStream);

private:
    void Heartbeat();
    void Read();

    QUdpSocket socket_;
    QTimer heartbeat_, deadline_;
    QHostAddress host_;
    quint16 port_ = 0;
    Radio::SessionId session_{};
    Radio::Key key_{};
    std::uint32_t sent_ = 0, received_ = 0;
    bool streaming_ = false;
};
