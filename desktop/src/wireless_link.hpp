#pragma once

#include <QBluetoothDeviceDiscoveryAgent>
#include <QBluetoothLocalDevice>
#include <QLowEnergyController>
#include <QLowEnergyService>
#include <QTimer>

#include "config.hpp"
#include "lan_link.hpp"
#include "pairing_agent.hpp"
#include "wifi_client.hpp"

bool IsGloveDevice(const QBluetoothDeviceInfo& device);

class WirelessLink : public QObject {
    Q_OBJECT

public:
    explicit WirelessLink(Config::Mode mode, QObject* parent = nullptr);

    void Start();
    void Stop();
    void SubmitPairingCode(int code);
    void SubmitWifiConnection(bool connected);

signals:
    void Status(const QString& text);
    void PairingCodeRequested();
    void PairingCodeCanceled();
    void ManualWifiRequested(const QString& ssid, const QString& password);
    void ManualWifiCanceled();
    void Streaming(bool connected);
    void Frame(const QByteArray& frame);

private:
    void Scan();
    void PickDevice();
    void ConnectDevice();
    void DiscoverService();
    void Retry(const QString& error);
    void CloseBle();
    void ReadStatus(const QByteArray& data);
    void StartLan();
    void WifiFailed(const QString& error);

    Config::Mode mode_;

    QBluetoothDeviceDiscoveryAgent scanner_;
    QBluetoothLocalDevice adapter_;
    PairingAgent pairingAgent_;
    QBluetoothDeviceInfo device_;
    QLowEnergyController* controller_ = nullptr;
    QLowEnergyService* service_ = nullptr;
    QTimer retry_;
    QTimer deadline_;
    bool running_ = false;
    WifiClient wifi_;
    LanLink lan_;
    QByteArray accessInfo_;
    std::optional<Radio::Endpoint> endpoint_;
    QByteArray wifiPassword_;
    bool manualWifi_ = false;
};
