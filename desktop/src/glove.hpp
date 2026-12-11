#pragma once

#include <deque>
#include <optional>

#include <QElapsedTimer>
#include <QQuaternion>
#include <QSerialPort>
#include <QTimer>
#include <QVector3D>

#include "mouse.hpp"

// В USB-потоке чередуются два вида строк: ориентация BNO055 и четыре Flex.
// deviceMs — время из лога ESP, -1 означает строку без метки времени.
struct Sample {
    bool orientation = true;
    QQuaternion rotation;
    std::array<int, 4> calibration{};
    std::array<int, 4> raw{{-1, -1, -1, -1}};
    qint64 deviceMs = -1;
};

std::optional<Sample> ParseSample(QByteArray line);
QPointF Motion(QQuaternion previous,
               QQuaternion current,
               QQuaternion reference,
               double dt,
               const Settings& settings);
QVector3D Angles(QQuaternion rotation);

// Последние показания для окна. Сюда не попадают неприменённые значения полей.
struct Live {
    QQuaternion rotation;
    QVector3D angles;
    std::array<int, 4> calibration{};
    std::array<int, 4> raw{{-1, -1, -1, -1}};

    // Время получения на компьютере, в миллисекундах с запуска Glove.
    qint64 orientationAt = -1;
    qint64 flexAt = -1;
    quint64 samples = 0;
    double rate = 0;

    bool enabled = false;
    bool motionHeld = false;
    bool scrolling = false;
    bool leftHeld = false;
    bool rightHeld = false;
    QPoint total;
};

// Один объект получает USB-данные, считает движение и обрабатывает пальцы.
// Окно вызывает команды ниже и читает Live, без второго процесса и JSON-статусов.
class Glove : public QObject {
    Q_OBJECT

public:
    explicit Glove(bool dryRun, QObject* parent = nullptr);

    void ConnectPort(const QString& path);
    void Disconnect();
    void SetWirelessConnected(bool connected);
    bool ReceiveWireless(const QByteArray& frame, qint64 now);
    void Apply(const Settings& settings);
    bool Enable(bool enabled);
    void Recenter();

    void Receive(const Sample& sample, qint64 now);

    const Settings& GetSettings() const { return settings_; }

    const Live& State() const { return live_; }

    QString Error() const { return (error_ + " " + mouse_.Error()).trimmed(); }

    qint64 Now() const { return clock_.elapsed(); }

    bool Connected() const { return serial_.isOpen() || wirelessConnected_; }

    bool HasFreshOrientation() const;
    bool HasFreshFlex() const;
    bool Ready() const;

signals:
    void Moved(QPoint delta);
    void Clicked(int action);

private:
    void ReadSerial();
    void Tick();
    void ExpireSamples(qint64 now);
    void ResetInput();
    void ResetMotion();
    void SyncHolds();
    void ResolveGestures();
    void ResetGestures();
    void ProcessFlex(qint64 now);
    void ProcessFinger(int index, qint64 now);
    void RunClicks();

    struct Filter {
        std::deque<int> values;
        qint64 previousAt = -1;
        qint64 candidateAt = -1;
        QChar candidate, direction;
        bool armed = false;
        quint64 activation = 0;
        bool consumed = false;
    };
    struct Match {
        int binding;
        std::array<quint64, 4> activations{};
    };
    bool StillHeld(const Match& match) const;
    void Dispatch(const Match& match);
    Bindings bindings_;
    QVector<Match> pending_, holds_;
    qint64 deadline_ = -1;
    quint64 sequence_ = 0;
    struct Click {
        Action button;
        int remaining;
        unsigned channels;
    };

    Settings settings_;
    Live live_;
    Mouse mouse_;

    QSerialPort serial_;
    QElapsedTimer clock_;
    QTimer maintenance_;
    QTimer clickTimer_;
    QString wantedPort_;
    QString error_;
    qint64 retryAt_ = 0;

    bool wirelessConnected_ = false;
    std::optional<quint16> wirelessTime_;
    qint64 wirelessDeviceMs_ = 0;
    qint64 lastWirelessAt_ = -1;

    std::optional<QQuaternion> reference_;
    std::optional<QQuaternion> previous_;
    qint64 warmupAt_ = -1;
    qint64 previousDevice_ = -1;

    std::array<Filter, 4> fingers_;
    std::deque<Click> clicks_;

    qint64 rateAt_ = 0;
    quint64 rateSamples_ = 0;
};
