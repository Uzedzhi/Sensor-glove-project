#include "wireless_link.hpp"

#include "../../common/radio_protocol.hpp"

namespace {
const QBluetoothUuid ServiceId(QString::fromLatin1(Radio::ServiceUuid));
const QBluetoothUuid CommandId(QString::fromLatin1(Radio::CommandUuid));
const QBluetoothUuid TelemetryId(QString::fromLatin1(Radio::TelemetryUuid));
const QBluetoothUuid StatusId(QString::fromLatin1(Radio::StatusUuid));
}

bool IsGloveDevice(const QBluetoothDeviceInfo& device) {
    return device.name() == Config::BleName && device.serviceUuids().contains(ServiceId);
}

WirelessLink::WirelessLink(Config::Mode mode, QObject* parent) : QObject(parent), mode_(mode) {
    scanner_.setLowEnergyDiscoveryTimeout(2500);
    retry_.setSingleShot(true);
    deadline_.setSingleShot(true);

    connect(&wifi_, &WifiClient::Ready, this, &WirelessLink::StartLan);
    connect(&wifi_, &WifiClient::Failed, this, [this](const QString& error) {
        deadline_.stop();
        emit Status(error);
        manualWifi_ = true;
        emit ManualWifiRequested(Radio::WifiSsid, QString::fromLatin1(wifiPassword_));
        wifiPassword_.clear();
    });

    connect(&lan_, &LanLink::Ready, this, [this] {
        emit Streaming(true);
        emit Status("Перчатка подключена по Wi-Fi");
    });
    connect(&lan_, &LanLink::Frame, this, &WirelessLink::Frame);
    connect(&lan_, &LanLink::Lost, this, [this](bool hadStream) {
        const QString message = "Нет телеметрии от ESP по локальной сети";
        emit Streaming(false);
        if (hadStream)
            Retry(message);
        else
            emit Status(message);
    });

    connect(&pairingAgent_, &PairingAgent::CodeRequested, this, [this] {
        if (Config::BlePasskey == 0)
            emit PairingCodeRequested();
        else
            pairingAgent_.Answer(Config::BlePasskey);
    });
    connect(&pairingAgent_, &PairingAgent::CodeCanceled, this, &WirelessLink::PairingCodeCanceled);

    connect(&retry_, &QTimer::timeout, this, &WirelessLink::Scan);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        if (endpoint_)
            WifiFailed("Истекло время подключения к сети перчатки");
        else
            Retry("Истекло время подключения Bluetooth");
    });
    connect(&scanner_, &QBluetoothDeviceDiscoveryAgent::finished, this, &WirelessLink::PickDevice);
    connect(&scanner_, &QBluetoothDeviceDiscoveryAgent::errorOccurred, this, [this] {
        Retry(scanner_.errorString());
    });
    connect(&adapter_, &QBluetoothLocalDevice::pairingFinished, this, [this](const auto& address, auto result) {
        if (running_ && !controller_ && address == device_.address() && result != QBluetoothLocalDevice::Unpaired) {
            pairingAgent_.Unregister();
            ConnectDevice();
        }
    });
    connect(&adapter_, &QBluetoothLocalDevice::errorOccurred, this, [this] {
        if (running_ && !controller_)
            Retry("Не удалось выполнить сопряжение Bluetooth");
    });
}

void WirelessLink::Start() {
    Stop();
    running_ = true;
    Scan();
}

void WirelessLink::Stop() {
    running_ = false;
    retry_.stop();
    deadline_.stop();
    scanner_.stop();
    CloseBle();
}

void WirelessLink::CloseBle() {
    pairingAgent_.Unregister();
    lan_.Stop();
    wifi_.Stop();
    accessInfo_.clear();
    endpoint_.reset();
    wifiPassword_.clear();
    if (manualWifi_) {
        manualWifi_ = false;
        emit ManualWifiCanceled();
    }
    if (service_)
        service_->disconnect(this);
    service_ = nullptr;
    if (controller_) {
        controller_->disconnect(this);
        controller_->disconnectFromDevice();
        controller_->deleteLater();
        controller_ = nullptr;
    }
    emit Streaming(false);
}

void WirelessLink::Retry(const QString& error) {
    if (!running_)
        return;

    deadline_.stop();
    scanner_.stop();
    CloseBle();
    emit Status(error);
    retry_.start(2000);
}

void WirelessLink::Scan() {
    if (!running_)
        return;
    if (!adapter_.isValid() || adapter_.hostMode() == QBluetoothLocalDevice::HostPoweredOff) {
        Retry("Включите Bluetooth на компьютере");
        return;
    }

    emit Status("Поиск перчатки по Bluetooth…");
    scanner_.start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
}

void WirelessLink::PickDevice() {
    QList<QBluetoothDeviceInfo> matches;
    for (const auto& candidate : scanner_.discoveredDevices()) {
        if (IsGloveDevice(candidate))
            matches.push_back(candidate);
    }
    if (matches.size() != 1) {
        Retry(matches.isEmpty() ? "Перчатка Bluetooth не найдена" : "Найдено несколько перчаток с этим именем");
        return;
    }

    device_ = matches.front();
    deadline_.start(35000);
    if (adapter_.pairingStatus(device_.address()) == QBluetoothLocalDevice::Unpaired) {
        const auto error = pairingAgent_.Register(device_.address().toString());
        if (!error.isEmpty()) {
            Retry("Не удалось открыть ввод кода Bluetooth: " + error);
            return;
        }
        emit Status(Config::BlePasskey == 0 ? "Введите код сопряжения Bluetooth" : "Сопряжение по Bluetooth…");
        adapter_.requestPairing(device_.address(), QBluetoothLocalDevice::Paired);
    } else {
        ConnectDevice();
    }
}

void WirelessLink::SubmitPairingCode(int code) {
    if (code >= 0) {
        pairingAgent_.Answer(uint(code));
    } else if (pairingAgent_.Answer(std::nullopt)) {
        Stop();
        emit Status("Сопряжение отменено");
    }
}

void WirelessLink::ConnectDevice() {
    controller_ = QLowEnergyController::createCentral(device_, this);
    connect(controller_, &QLowEnergyController::connected, controller_, &QLowEnergyController::discoverServices);
    connect(controller_, &QLowEnergyController::discoveryFinished, this, &WirelessLink::DiscoverService);
    connect(controller_, &QLowEnergyController::errorOccurred, this, [this] { Retry(controller_->errorString()); });
    connect(controller_, &QLowEnergyController::disconnected, this, [this] { Retry("Bluetooth отключён"); });
    controller_->connectToDevice();
}

void WirelessLink::DiscoverService() {
    service_ = controller_->createServiceObject(ServiceId, controller_);
    if (!service_) {
        Retry("На ESP не найдена служба перчатки");
        return;
    }

    connect(service_, &QLowEnergyService::errorOccurred, this, [this] { Retry("Ошибка обмена Bluetooth"); });
    connect(service_, &QLowEnergyService::stateChanged, this, [this](auto state) {
        if (state != QLowEnergyService::RemoteServiceDiscovered)
            return;
        const auto id = mode_ == Config::Mode::Ble ? TelemetryId : StatusId;
        const auto descriptor = service_->characteristic(id).clientCharacteristicConfiguration();
        if (!descriptor.isValid() || !service_->characteristic(CommandId).isValid()) {
            Retry("Несовместимая служба перчатки Bluetooth");
            return;
        }
        service_->writeDescriptor(descriptor, QLowEnergyCharacteristic::CCCDEnableNotification);
    });
    connect(service_, &QLowEnergyService::descriptorWritten, this, [this] {
        const auto command = mode_ == Config::Mode::Ble ? Radio::StartBle : Radio::StartWifi;
        if (command == Radio::StartWifi)
            emit Status("ESP запускает свою сеть Wi-Fi…");
        service_->writeCharacteristic(service_->characteristic(CommandId), QByteArray(1, char(command)));
    });
    connect(service_, &QLowEnergyService::characteristicWritten, this, [this](const auto&, const auto& data) {
        if (data.isEmpty())
            return;

        if (data.front() == Radio::StartBle) {
            deadline_.stop();
            emit Streaming(true);
            emit Status("Перчатка подключена по BLE");
        }
    });
    connect(service_, &QLowEnergyService::characteristicChanged, this, [this](const auto& chr, const auto& data) {
        if (mode_ == Config::Mode::Ble && chr.uuid() == TelemetryId)
            emit Frame(data);
        if (mode_ == Config::Mode::Wifi && chr.uuid() == StatusId)
            ReadStatus(data);
    });
    service_->discoverDetails();
}

void WirelessLink::ReadStatus(const QByteArray& data) {
    if (data == QByteArray(1, char(Radio::WifiError))) {
        WifiFailed("ESP не удалось создать сеть Wi-Fi");
        return;
    }
    if (endpoint_ || data.size() <= 2 || data.size() > 20 || data.front() != Radio::WifiAccessInfo)
        return;

    const auto offset = quint8(data[1]);
    if (offset != accessInfo_.size() || offset + data.size() - 2 > qsizetype(Radio::WifiAccessBytes))
        return;
    accessInfo_.append(data.sliced(2));
    if (accessInfo_.size() != qsizetype(Radio::WifiAccessBytes))
        return;

    endpoint_.emplace();
    std::copy_n(accessInfo_.constData(), endpoint_->size(), endpoint_->begin());
    wifiPassword_ = accessInfo_.sliced(Radio::EndpointBytes);
    accessInfo_.clear();
    deadline_.start(55000);
    emit Status(QString("Подключение к сети %1…").arg(Radio::WifiSsid));
    wifi_.Join(wifiPassword_);
}

void WirelessLink::SubmitWifiConnection(bool connected) {
    if (!manualWifi_)
        return;

    manualWifi_ = false;
    if (connected)
        StartLan();
    else
        WifiFailed("Подключение к Wi-Fi отменено");
}

void WirelessLink::StartLan() {
    deadline_.stop();
    wifiPassword_.clear();
    emit Status("Wi-Fi подключён. Ожидание телеметрии…");
    if (!lan_.Start(*endpoint_))
        WifiFailed("Не удалось открыть UDP для связи с ESP");
}

void WirelessLink::WifiFailed(const QString& error) {
    Stop();
    emit Status(error);
}
