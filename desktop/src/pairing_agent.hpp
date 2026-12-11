#pragma once

#include <optional>

#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QObject>

class PairingAgent : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.bluez.Agent1")

public:
    using QObject::QObject;
    ~PairingAgent() override;

    QString Register(const QString& address);
    void Unregister();
    bool Answer(std::optional<uint> code);

signals:
    void CodeRequested();
    void CodeCanceled();

public slots:
    uint RequestPasskey(const QDBusObjectPath& device);
    void Cancel();
    void Release();

private:
    bool FromBluez() const;
    void ClosePrompt();

    QString bluezOwner_;
    QString deviceSuffix_;
    QDBusMessage request_;
};
