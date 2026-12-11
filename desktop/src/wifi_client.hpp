#pragma once

#include <QTimer>

class QDBusPendingCallWatcher;

class WifiClient : public QObject {
    Q_OBJECT

public:
    WifiClient();
    void Join(const QByteArray& password);
    void Stop();

signals:
    void Ready();
    void Failed(const QString& error);

private:
    void CheckActivation();

    QTimer poll_;
    QDBusPendingCallWatcher* activation_ = nullptr;
    QString activePath_;
};
