#include "wifi_client.hpp"

#include <QDBusConnection>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <pwd.h>
#include <unistd.h>

#include "../../common/radio_lan.hpp"

namespace {
constexpr auto Manager = "org.freedesktop.NetworkManager";
constexpr auto ManagerPath = "/org/freedesktop/NetworkManager";
constexpr auto Device = "org.freedesktop.NetworkManager.Device";
constexpr uint WifiDevice = 2;
constexpr uint Activated = 2;
constexpr uint Deactivated = 4;
using Settings = QMap<QString, QVariantMap>;

QDBusMessage ManagerCall(const QString& method) {
    return QDBusMessage::createMethodCall(Manager, ManagerPath, Manager, method);
}

QVariant Property(const QString& path, const QString& iface, const QString& name) {
    auto message = QDBusMessage::createMethodCall(Manager, path, "org.freedesktop.DBus.Properties", "Get");
    message << iface << name;
    const QDBusReply<QDBusVariant> reply = QDBusConnection::systemBus().call(message, QDBus::Block, 1000);
    return reply.value().variant();
}

void Disconnect(const QString& path) {
    auto message = ManagerCall("DeactivateConnection");
    message << QVariant::fromValue(QDBusObjectPath(path));
    QDBusConnection::systemBus().asyncCall(message);
}
}

WifiClient::WifiClient() {
    poll_.setInterval(400);
    connect(&poll_, &QTimer::timeout, this, &WifiClient::CheckActivation);
}

void WifiClient::Join(const QByteArray& password) {
    Stop();
    qDBusRegisterMetaType<Settings>();

    auto bus = QDBusConnection::systemBus();
    const QDBusReply<QList<QDBusObjectPath>> devices = bus.call(ManagerCall("GetDevices"), QDBus::Block, 1500);
    if (!devices.isValid()) {
        emit Failed("NetworkManager недоступен");
        return;
    }

    for (const auto& device : devices.value()) {
        if (Property(device.path(), Device, "DeviceType").toUInt() != WifiDevice ||
            !Property(device.path(), Device, "Managed").toBool())
            continue;

        QVariantMap connection{{"id", QString(Radio::WifiSsid)}, {"type", QString("802-11-wireless")}, {"autoconnect", false}};
        if (const auto* user = getpwuid(getuid()))
            connection.insert("permissions", QStringList{QString("user:%1:").arg(QString::fromUtf8(user->pw_name))});

        const Settings settings{
            {"connection", connection},
            {"802-11-wireless", {{"ssid", QByteArray(Radio::WifiSsid)}, {"mode", QString("infrastructure")}, {"hidden", true}}},
            {"802-11-wireless-security", {{"key-mgmt", QString("wpa-psk")}, {"psk", QString::fromLatin1(password)}}},
            {"ipv4", {{"method", QString("auto")}, {"never-default", true}}},
            {"ipv6", {{"method", QString("disabled")}}},
        };
        const QVariantMap options{{"persist", QString("volatile")}, {"bind-activation", QString("dbus-client")}};
        auto message = ManagerCall("AddAndActivateConnection2");
        message.setInteractiveAuthorizationAllowed(true);
        message << QVariant::fromValue(settings) << QVariant::fromValue(device)
                << QVariant::fromValue(QDBusObjectPath("/")) << options;

        auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(message, 45000), this);
        activation_ = watcher;
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
            const QDBusPendingReply<QDBusObjectPath, QDBusObjectPath, QVariantMap> reply = *watcher;
            watcher->deleteLater();
            if (activation_ != watcher) {
                if (!reply.isError())
                    Disconnect(reply.argumentAt<1>().path());
                return;
            }

            activation_ = nullptr;
            if (reply.isError()) {
                emit Failed("NetworkManager не смог подключить Wi-Fi: " + reply.error().name());
                return;
            }
            activePath_ = reply.argumentAt<1>().path();
            poll_.start();
            CheckActivation();
        });
        return;
    }
    emit Failed("Нет Wi-Fi адаптера под управлением NetworkManager");
}

void WifiClient::CheckActivation() {
    const auto state = Property(activePath_, "org.freedesktop.NetworkManager.Connection.Active", "State");
    if (state.toUInt() == Activated) {
        poll_.stop();
        emit Ready();
    } else if (!state.isValid() || state.toUInt() == Deactivated) {
        Stop();
        emit Failed("Не удалось подключиться к Wi-Fi перчатки");
    }
}

void WifiClient::Stop() {
    poll_.stop();
    activation_ = nullptr;
    if (!activePath_.isEmpty()) {
        Disconnect(activePath_);
        activePath_.clear();
    }
}
