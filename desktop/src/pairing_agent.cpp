#include "pairing_agent.hpp"

#include <QDBusConnectionInterface>
#include <QDBusReply>

namespace {
const QString AgentPath = "/org/glove_workbench/PairingAgent";
constexpr auto Rejected = "org.bluez.Error.Rejected";

QDBusMessage ManagerCall(const QString& method) {
    auto call = QDBusMessage::createMethodCall("org.bluez", "/org/bluez", "org.bluez.AgentManager1", method);
    call << QVariant::fromValue(QDBusObjectPath(AgentPath));
    return call;
}
}

PairingAgent::~PairingAgent() {
    Unregister();
}

QString PairingAgent::Register(const QString& address) {
    Unregister();
    auto bus = QDBusConnection::systemBus();
    if (!bus.isConnected() || !bus.interface())
        return "Нет связи с системной шиной D-Bus";

    // Qt отправляет запрос Pair по этой же шине. BlueZ использует агент
    // запрашивающего приложения, поэтому менять системный агент не требуется.
    const auto owner = bus.interface()->serviceOwner("org.bluez");
    if (!owner.isValid())
        return "BlueZ недоступен";
    if (!bus.registerObject(AgentPath, this, QDBusConnection::ExportAllSlots))
        return bus.lastError().message();

    auto call = ManagerCall("RegisterAgent");
    call << QString("KeyboardOnly");
    const auto reply = bus.call(call, QDBus::Block, 3000);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        bus.unregisterObject(AgentPath);
        return reply.errorMessage();
    }

    bluezOwner_ = owner.value();
    deviceSuffix_ = QString("/dev_") + QString(address).replace(':', '_');
    return {};
}

void PairingAgent::Unregister() {
    ClosePrompt();
    if (bluezOwner_.isEmpty())
        return;
    auto bus = QDBusConnection::systemBus();
    bus.asyncCall(ManagerCall("UnregisterAgent"));
    bus.unregisterObject(AgentPath);
    bluezOwner_.clear();
}

bool PairingAgent::FromBluez() const {
    return calledFromDBus() && !bluezOwner_.isEmpty() && message().service() == bluezOwner_;
}

uint PairingAgent::RequestPasskey(const QDBusObjectPath& device) {
    if (!FromBluez() || !device.path().endsWith(deviceSuffix_, Qt::CaseInsensitive) ||
        request_.type() == QDBusMessage::MethodCallMessage) {
        if (calledFromDBus())
            sendErrorReply(Rejected, "No matching Glove pairing request");
        return 0;
    }

    request_ = message();
    setDelayedReply(true);
    emit CodeRequested();
    return 0;
}

bool PairingAgent::Answer(std::optional<uint> code) {
    if (request_.type() != QDBusMessage::MethodCallMessage)
        return false;

    const auto reply = code ? request_.createReply(QVariant::fromValue(*code))
                            : request_.createErrorReply(Rejected, "Pairing canceled");
    request_ = {};
    QDBusConnection::systemBus().send(reply);
    return true;
}

void PairingAgent::ClosePrompt() {
    if (Answer(std::nullopt))
        emit CodeCanceled();
}

void PairingAgent::Cancel() {
    if (FromBluez())
        ClosePrompt();
}

void PairingAgent::Release() {
    if (!FromBluez())
        return;
    ClosePrompt();
    QDBusConnection::systemBus().unregisterObject(AgentPath);
    bluezOwner_.clear();
}
