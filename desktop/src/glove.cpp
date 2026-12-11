#include "glove.hpp"
#include "../../common/radio_protocol.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <QRegularExpression>
#include <QJsonArray>
#include <QProcess>

namespace {
constexpr double DegreesPerRadian = 180.0 / M_PI;
constexpr double MaxMotionStepDegrees = 30.0;
constexpr double OrientationSmoothingSeconds = .035;
constexpr double PressThreshold = 70.0;
constexpr double ReleaseThreshold = 40.0;

constexpr qint64 SampleTimeoutMs = 250;
constexpr qint64 WarmupMs = 1000;
constexpr int ReconnectMs = 1000;

} // namespace

// Из служебных логов ничего не извлекаем. Проверяем строку один раз здесь,
// дальше расчёт работает с уже разобранным Sample.
std::optional<Sample> ParseSample(QByteArray line) {
    static const QRegularExpression AnsiCodes("\x1b\\[[0-?]*[ -/]*[@-~]");
    static const QRegularExpression Timestamp("\\((\\d+)\\)");

    const QString text = QString::fromUtf8(line).remove(AnsiCodes).trimmed();
    const auto stamp = Timestamp.match(text);

    Sample sample;
    if (stamp.hasMatch())
        sample.deviceMs = stamp.captured(1).toLongLong();

    const int quaternionStart = text.indexOf("Quaternion W=");
    const int flexStart = text.indexOf("Flex RAW ");

    if (quaternionStart >= 0) {
        double w, x, y, z;
        auto& calibration = sample.calibration;
        const auto data = text.mid(quaternionStart).toLatin1();

        const int read = std::sscanf(data.constData(),
                                     "Quaternion W=%lf X=%lf Y=%lf Z=%lf | Cal SYS=%d GYR=%d ACC=%d MAG=%d",
                                     &w,
                                     &x,
                                     &y,
                                     &z,
                                     &calibration[0],
                                     &calibration[1],
                                     &calibration[2],
                                     &calibration[3]);
        if (read != 8)
            return {};

        // Нулевой/испорченный кватернион не должен попадать в управление мышью.
        const double length = std::hypot(std::hypot(w, x), std::hypot(y, z));
        if (!std::isfinite(length) || length < .5 || length > 1.5)
            return {};

        sample.rotation = QQuaternion(w, x, y, z).normalized();
    } else if (flexStart >= 0) {
        sample.orientation = false;
        const auto fields = text.mid(flexStart + 9).split(' ');
        if (fields.size() != 4)
            return {};

        for (int i = 0; i < 4; ++i) {
            const auto pair = fields[i].split('=');
            if (pair.size() != 2 || pair[0] != FingerNames[i].toUpper())
                return {};

            // ERR сохраняем как -1: это не выпрямленный палец с raw=0.
            if (pair[1] == "ERR")
                continue;

            bool ok;
            sample.raw[i] = pair[1].toInt(&ok);
            if (!ok || sample.raw[i] < 0 || sample.raw[i] > 4095)
                return {};
        }
    } else {
        return {};
    }

    return sample;
}

// Считаем приращение ориентации, а не положение руки в пространстве.
// Входные кватернионы уже нормализованы при чтении, dt задаётся в секундах.
QPointF Motion(QQuaternion previous,
               QQuaternion current,
               QQuaternion reference,
               double dt,
               const Settings& settings) {
    if (previous == current || previous == -current)
        return {};

    // Переводим оба положения в систему опоры и находим поворот между ними.
    const auto before = reference.conjugated() * previous;
    const auto after = reference.conjugated() * current;
    auto delta = (after * before.conjugated()).normalized();

    // q и -q описывают одно положение. Выбираем короткое направление поворота.
    if (delta.scalar() < 0)
        delta = -delta;

    const double sineHalf = delta.vector().length();
    const double angleDegrees = 2 * std::atan2(sineHalf, delta.scalar()) * DegreesPerRadian;
    if (angleDegrees > MaxMotionStepDegrees)
        return {}; // Резкий скачок датчика не двигает курсор.

    // У вектора кватерниона длина sin(angle/2). Превращаем его компоненты
    // в углы вокруг X/Y/Z; около нуля используем предел angle/sin(angle/2).
    const double scale = sineHalf > 1e-8 ? angleDegrees / sineHalf : 2 * DegreesPerRadian;
    const auto turn = delta.vector() * scale;
    const int rotationAxis[] = {2, 1, 0}; // XY → Z, XZ → Y, YZ → X.

    std::array<double, 2> movement{};
    std::array<bool, 3> used{};

    for (int i = 0; i < 2; ++i) {
        const auto& axis = settings.axes[i];
        if (axis.plane == Off)
            continue;

        const int component = rotationAxis[axis.plane];
        const double angle = turn[component];
        const double magnitude = std::max(0.0, std::abs(angle) - settings.deadzone * dt);
        const double direction = axis.invert ? -1 : 1;

        movement[i] = std::copysign(magnitude, angle) * axis.gain * direction;
        used[component] = true;
    }

    const QPointF result(movement[0], movement[1]);
    if (!settings.acceleration)
        return result;

    // Одна назначенная плоскость учитывается один раз, даже если управляет X и Y.
    // Неиспользуемая компонента поворота не должна увеличивать чувствительность.
    const double speed = std::hypot(used[0] ? turn[0] : 0, used[1] ? turn[1] : 0, used[2] ? turn[2] : 0) / dt;
    const double multiplier = .5 + 1.5 * std::clamp((speed - 5) / 115, 0.0, 1.0);

    return result * multiplier;
}

// Yaw вокруг Z, pitch вокруг Y, roll вокруг X. Эти углы нужны только окну;
// движение выше считается по разности кватернионов и не зависит от углов Эйлера.
QVector3D Angles(QQuaternion rotation) {
    const double w = rotation.scalar();
    const double x = rotation.x();
    const double y = rotation.y();
    const double z = rotation.z();

    const double yaw = std::atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z));
    const double pitch = std::asin(std::clamp(2 * (w * y - z * x), -1.0, 1.0));
    const double roll = std::atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y));

    return QVector3D(yaw, pitch, roll) * DegreesPerRadian;
}

Glove::Glove(bool dryRun, QObject* parent) : QObject(parent), mouse_(dryRun) {
    clock_.start();
    mouse_.Open();

    // Данные обрабатываются по приходу байтов, а не по таймеру отрисовки GUI.
    serial_.setBaudRate(115200);
    connect(&serial_, &QSerialPort::readyRead, this, &Glove::ReadSerial);
    connect(&serial_, &QSerialPort::errorOccurred, this, [this](auto error) {
        if (error != QSerialPort::ResourceError && error != QSerialPort::ReadError)
            return;

        error_ = serial_.errorString();
        serial_.close();
        ResetInput();
        retryAt_ = Now() + ReconnectMs;
    });

    // Один периодический таймер обслуживает состояние связи и статистику.
    connect(&maintenance_, &QTimer::timeout, this, &Glove::Tick);
    maintenance_.start(20);

    // Таймер разносит клики по времени, не блокируя приём данных и окно.
    clickTimer_.setSingleShot(true);
    clickTimer_.setTimerType(Qt::PreciseTimer);
    connect(&clickTimer_, &QTimer::timeout, this, &Glove::RunClicks);
}

void Glove::ConnectPort(const QString& path) {
    Disconnect();
    wantedPort_ = path;

    serial_.setPortName(path);
    if (!serial_.open(QIODevice::ReadOnly))
        error_ = serial_.errorString();

    retryAt_ = Now() + ReconnectMs;
}

void Glove::Disconnect() {
    wantedPort_.clear();
    serial_.close();
    wirelessConnected_ = false;
    wirelessTime_.reset();
    lastWirelessAt_ = -1;

    ResetInput();
    error_.clear();
}

void Glove::SetWirelessConnected(bool connected) {
    if (connected == wirelessConnected_)
        return;

    Disconnect();
    wirelessConnected_ = connected;
}

bool Glove::ReceiveWireless(const QByteArray& frame, qint64 now) {
    if (!wirelessConnected_)
        return false;

    const auto* bytes = reinterpret_cast<const std::uint8_t*>(frame.constData());
    const auto packet = Radio::Decode(bytes, frame.size());
    if (!packet)
        return false;

    if (wirelessTime_) {
        // Беззнаковая разность корректна и при переходе через ноль.
        const quint16 delta = packet->timeMs - *wirelessTime_;
        if (delta == 0 || delta >= 0x8000)
            return false;
        wirelessDeviceMs_ += delta;
    } else {
        wirelessDeviceMs_ = packet->timeMs;
    }
    wirelessTime_ = packet->timeMs;

    if (lastWirelessAt_ >= 0 && now - lastWirelessAt_ > SampleTimeoutMs)
        ResetInput();
    lastWirelessAt_ = now;

    // Пауза с этого отсчёта Flex действует и на поворот из того же кадра.
    Sample flex;
    flex.orientation = false;
    flex.raw = packet->flex;
    Receive(flex, now);

    if (packet->orientation) {
        const auto& q = packet->quaternion;
        QQuaternion rotation(q[0] / 16384.0f, q[1] / 16384.0f, q[2] / 16384.0f, q[3] / 16384.0f);
        const auto length = rotation.length();
        if (length >= .5f && length <= 1.5f) {
            Sample sample;
            sample.rotation = rotation.normalized();
            sample.deviceMs = wirelessDeviceMs_;
            for (int i = 0; i < 4; ++i)
                sample.calibration[i] = (packet->calibration >> (6 - 2 * i)) & 3;
            Receive(sample, now);
        }
    }

    return true;
}

// Общий сброс для отключения USB, ошибки чтения и перезапуска часов ESP.
void Glove::ResetInput() {
    ResetMotion();
    ResetGestures();
    live_.orientationAt = -1;
    live_.flexAt = -1;
}

void Glove::ResetMotion() {
    live_.enabled = false;
    previous_.reset();
    reference_.reset();
    mouse_.Reset();

    warmupAt_ = -1;
    previousDevice_ = -1;
}

bool Glove::HasFreshOrientation() const {
    return live_.orientationAt >= 0 && Now() - live_.orientationAt <= SampleTimeoutMs;
}

bool Glove::HasFreshFlex() const {
    return live_.flexAt >= 0 && Now() - live_.flexAt <= SampleTimeoutMs;
}

bool Glove::Ready() const {
    return Connected() && HasFreshOrientation() && warmupAt_ >= 0 && Now() - warmupAt_ >= WarmupMs;
}

bool Glove::Enable(bool enabled) {
    if (enabled && (!Ready() || !mouse_.Open()))
        return false;

    if (!enabled)
        ResetGestures();
    live_.enabled = enabled;
    previous_.reset();
    mouse_.Reset();
    return true;
}

void Glove::Recenter() {
    if (!HasFreshOrientation())
        return;

    reference_ = live_.rotation;
    previous_.reset();
    mouse_.Reset();
    live_.total = {};
}

void Glove::Apply(const Settings& settings) {
    ResetGestures();
    settings_ = settings;
    bindings_ = settings.bindings.value_or(Bindings{});
    if (!settings.bindings) {
        for (int i = 0; i < 4; ++i) {
            const auto action = MouseAction(settings.fingers[i].action);
            if (!action.isEmpty())
                bindings_.append({FingerLabels[i], SinglePattern(i, Bend), action});
        }
    }
    previous_.reset();
    mouse_.Reset();
}

void Glove::ReadSerial() {
    while (serial_.canReadLine()) {
        const auto sample = ParseSample(serial_.readLine());
        if (sample)
            Receive(*sample, Now());
    }
}

// Проверка возраста находится здесь одна для всех путей: приём, Tick и второй клик.
// После сброса reference_ / flexAt больше не помечают поток как активный.
void Glove::ExpireSamples(qint64 now) {
    if (reference_ && now - live_.orientationAt > SampleTimeoutMs)
        ResetMotion();

    if (live_.flexAt >= 0 && now - live_.flexAt > SampleTimeoutMs) {
        live_.flexAt = -1;
        ResetGestures();
    }
}

void Glove::Receive(const Sample& sample, qint64 now) {
    ExpireSamples(now);

    if (!sample.orientation) {
        live_.raw = sample.raw;
        live_.flexAt = now;
        ProcessFlex(now);
        return;
    }

    // USB может остаться открытым при сбросе ESP. Старая опора и вооружённые
    // пальцы после такого сброса уже не относятся к новому потоку.
    if (previousDevice_ >= 0 && sample.deviceMs >= 0 && sample.deviceMs < previousDevice_)
        ResetInput();

    double dt = (now - live_.orientationAt) / 1000.0;
    if (previousDevice_ >= 0 && sample.deviceMs > previousDevice_)
        dt = (sample.deviceMs - previousDevice_) / 1000.0;
    dt = std::clamp(dt, .001, .25);

    if (!reference_) {
        reference_ = sample.rotation;
        warmupAt_ = now;
    }

    // Проверяем скачок по сырым отсчётам, чтобы сглаживание не превратило
    // его в серию мелких движений. После скачка начинаем фильтр заново.
    const auto minDot = std::cos(MaxMotionStepDegrees / (2 * DegreesPerRadian));
    const auto dot = std::abs(QQuaternion::dotProduct(live_.rotation, sample.rotation));
    auto filtered = sample.rotation;
    if (previous_ && dot >= minDot) {
        const auto weight = -std::expm1(-dt / OrientationSmoothingSeconds);
        filtered = QQuaternion::slerp(*previous_, sample.rotation, weight).normalized();
    }

    if (live_.enabled && !live_.motionHeld && previous_ && dot >= minDot) {
        const auto movement = Motion(*previous_, filtered, *reference_, dt, settings_);
        if (live_.scrolling) {
            mouse_.Scroll(movement.y());
        } else {
            const auto step = mouse_.Move(movement);
            if (mouse_.Available()) {
                live_.total += step;
                emit Moved(step);
            }
        }
        if (!mouse_.Available()) {
            // Ошибку записи обрабатываем там, где произошёл вывод.
            // Ждать очередного периодического Tick для этого не требуется.
            Enable(false);
            ResetGestures();
        }
    }

    // Для следующего шага храним сглаженную ориентацию, для окна — сырую.
    previous_ = filtered;
    previousDevice_ = sample.deviceMs;
    live_.rotation = sample.rotation;
    live_.angles = Angles(reference_->conjugated() * sample.rotation);
    live_.calibration = sample.calibration;
    live_.orientationAt = now;
    ++live_.samples;
}

void Glove::Tick() {
    const auto now = Now();
    ExpireSamples(now);

    if (deadline_ >= 0 && now >= deadline_)
        ResolveGestures();

    if (!Connected() && !wantedPort_.isEmpty() && now >= retryAt_) {
        const auto path = wantedPort_;
        ConnectPort(path);
    }

    // RX — число принятых ориентаций за секунду, а не обратная величина Sample age.
    if (now - rateAt_ >= 1000) {
        live_.rate = (live_.samples - rateSamples_) * 1000.0 / (now - rateAt_);
        rateSamples_ = live_.samples;
        rateAt_ = now;
    }
}

void Glove::SyncHolds() {
    bool left = false, right = false, pause = false, scroll = false;
    for (const auto& hold : holds_) {
        const auto& action = bindings_[hold.binding].action;
        pause |= action["type"] == "hold_motion";
        scroll |= action["type"] == "hold_scroll";
        left |= action["button"] == "left";
        right |= action["button"] == "right";
    }
    if (left != live_.leftHeld)
        mouse_.SetButton(LeftClick, left);
    if (right != live_.rightHeld)
        mouse_.SetButton(RightClick, right);
    live_.leftHeld = left && mouse_.Available();
    live_.rightHeld = right && mouse_.Available();
    if (pause != live_.motionHeld || scroll != live_.scrolling) {
        live_.motionHeld = pause;
        live_.scrolling = scroll;
        previous_.reset();
        mouse_.Reset();
    }
}

void Glove::ResetGestures() {
    fingers_ = {};
    pending_.clear();
    holds_.clear();
    deadline_ = -1;
    clicks_.clear();
    clickTimer_.stop();
    SyncHolds();
}

bool Glove::StillHeld(const Match& match) const {
    for (int i = 0; i < 4; ++i)
        if (match.activations[i] && match.activations[i] != fingers_[i].activation)
            return false;
    return true;
}

void Glove::ProcessFinger(int i, qint64 now) {
    auto& f = fingers_[i];
    const auto& cal = settings_.fingers[i];
    const auto& tuning = settings_.tuning;
    const int raw = live_.raw[i];
    if (raw < 0 || cal.straight < 0) {
        f = {};
        pending_.removeIf([i](const Match& m) { return m.activations[i] != 0; });
        clicks_.erase(std::remove_if(clicks_.begin(),
                                     clicks_.end(),
                                     [i](const Click& click) { return click.channels & (1u << i); }),
                      clicks_.end());
        return;
    }
    if (f.previousAt >= 0 && now - f.previousAt > tuning.maxGapMs) {
        f.values.clear();
        f.candidateAt = -1;
    }
    f.previousAt = now;
    f.values.push_back(raw);
    if (int(f.values.size()) > tuning.medianWindow)
        f.values.pop_front();
    if (int(f.values.size()) < tuning.medianWindow)
        return;
    auto sorted = f.values;
    std::sort(sorted.begin(), sorted.end());
    const int median = sorted[sorted.size() / 2];
    const auto percent = [&](int value, int endpoint) {
        if (endpoint < 0 || endpoint == cal.straight)
            return 0.0;
        return 100.0 * (value - cal.straight) / (endpoint - cal.straight);
    };
    const double bent = percent(median, cal.bent);
    const double extended = percent(median, cal.extended);
    QChar target;
    int delay = tuning.releaseMs;
    if (!f.direction.isNull()) {
        const int end = f.direction == Bend ? cal.bent : cal.extended;
        if (std::max(percent(raw, end), percent(median, end)) > ReleaseThreshold) {
            f.candidateAt = -1;
            return;
        }
    } else if (!f.armed) {
        if (std::max({bent, extended, percent(raw, cal.bent), percent(raw, cal.extended)}) >
            ReleaseThreshold) {
            f.candidateAt = -1;
            return;
        }
    } else {
        if (bent >= PressThreshold)
            target = Bend;
        else if (extended >= PressThreshold)
            target = Extend;
        else {
            f.candidateAt = -1;
            return;
        }
        int single = FindBinding(bindings_, SinglePattern(i, target));
        delay = single >= 0 && bindings_[single].action["type"] == "hold_button" ? tuning.holdPressMs
                                                                                 : tuning.pressMs;
    }
    if (target != f.candidate || f.candidateAt < 0) {
        f.candidate = target;
        f.candidateAt = now;
    }
    if (now - f.candidateAt < delay)
        return;
    f.candidateAt = -1;
    f.direction = target;
    f.armed = target.isNull();
    f.activation = f.armed ? 0 : ++sequence_;
    f.consumed = false;
}

void Glove::ProcessFlex(qint64 now) {
    if (!mouse_.Available()) {
        ResetGestures();
        return;
    }
    if (deadline_ >= 0 && now > deadline_)
        ResolveGestures();
    for (int i = 0; i < 4; ++i)
        ProcessFinger(i, now);

    const bool wasPaused = live_.motionHeld;
    holds_.removeIf([this](const Match& m) { return !StillHeld(m); });
    SyncHolds();
    if (wasPaused) {
        // A second pause finger may take over while the first is still held.
        for (int i = 0; live_.motionHeld && i < 4; ++i) {
            auto& f = fingers_[i];
            if (!f.activation || f.consumed)
                continue;
            const int n = FindBinding(bindings_, SinglePattern(i, f.direction));
            if (n >= 0 && bindings_[n].action["type"] == "hold_motion") {
                Match match{n};
                match.activations[i] = f.activation;
                Dispatch(match);
            }
        }
        for (auto& f : fingers_)
            if (f.activation)
                f.consumed = true;
        return;
    }

    bool possibleCombo = false;
    for (int n = 0; n < bindings_.size(); ++n) {
        const auto& pattern = bindings_[n].pattern;
        Match match{n};
        bool complete = true, participating = false;
        for (int i = 0; i < 4; ++i) {
            QChar wanted = pattern[PatternPosition[i]];
            if (wanted == AnyFinger)
                continue;
            const auto& f = fingers_[i];
            if (f.direction == wanted && !f.consumed) {
                match.activations[i] = f.activation;
                participating = true;
            } else {
                complete = false;
            }
        }
        if (participating && pattern.count(AnyFinger) < 3)
            possibleCombo = true;
        if (complete && std::none_of(pending_.begin(), pending_.end(), [&](const Match& m) {
                return m.binding == n && m.activations == match.activations;
            }))
            pending_.append(match);
    }
    if (deadline_ < 0 && (possibleCombo || !pending_.isEmpty()))
        deadline_ = possibleCombo ? now + Config::AssemblyMs : now;
    if (deadline_ >= 0 && now >= deadline_)
        ResolveGestures();
}

void Glove::ResolveGestures() {
    deadline_ = -1;
    auto matches = std::move(pending_);
    pending_.clear();
    // Consume participating poses even when the assembly produced no action.
    for (auto& f : fingers_)
        if (f.activation)
            f.consumed = true;
    if (matches.isEmpty())
        return;
    std::stable_sort(matches.begin(), matches.end(), [&](const Match& a, const Match& b) {
        const auto freeA = bindings_[a.binding].pattern.count(AnyFinger);
        const auto freeB = bindings_[b.binding].pattern.count(AnyFinger);
        if (freeA != freeB)
            return freeA < freeB;
        if (freeA < 3)
            return a.binding < b.binding;
        return bindings_[a.binding].action["type"] == "hold_motion" &&
               bindings_[b.binding].action["type"] != "hold_motion";
    });
    if (bindings_[matches.front().binding].pattern.count(AnyFinger) < 3)
        matches.resize(1);
    for (const auto& m : matches) {
        if (!live_.motionHeld || bindings_[m.binding].action["type"] == "hold_motion")
            Dispatch(m);
    }
    RunClicks();
}

void Glove::Dispatch(const Match& match) {
    const auto& b = bindings_[match.binding];
    const auto& action = b.action;
    const auto type = action["type"].toString();
    if (type == "command") {
        auto* process = new QProcess(this);
        connect(process,
                &QProcess::errorOccurred,
                this,
                [this, process, name = b.name](QProcess::ProcessError e) {
                    error_ = name + ": " + process->errorString();
                    if (e == QProcess::FailedToStart)
                        process->deleteLater();
                });
        connect(process,
                &QProcess::finished,
                this,
                [this, process, name = b.name](int code, QProcess::ExitStatus) {
                    if (code)
                        error_ = name + QString(": код завершения %1").arg(code);
                    process->deleteLater();
                });
        process->setStandardOutputFile(QProcess::nullDevice());
        process->setStandardErrorFile(QProcess::nullDevice());
        process->start(action["program"].toString(), action["args"].toVariant().toStringList());
        return;
    }
    if (type == "hold_motion" || type == "hold_scroll" || (type == "hold_button" && StillHeld(match))) {
        if (!StillHeld(match))
            return;
        if (type == "hold_motion") {
            holds_.removeIf([this](const Match& held) {
                return bindings_[held.binding].action["type"] != "hold_motion";
            });
            clicks_.clear();
            clickTimer_.stop();
        }
        holds_.append(match);
        SyncHolds();
        return;
    }
    const auto key = action["button"].toString();
    const Action button = key == "middle" ? MiddleClick : key == "right" ? RightClick : LeftClick;
    unsigned channels = 0;
    for (int i = 0; i < 4; ++i)
        if (match.activations[i])
            channels |= 1u << i;
    if (clicks_.size() < 16)
        clicks_.push_back({button, action["count"].toInt(1), channels});
}

void Glove::RunClicks() {
    ExpireSamples(Now());
    if (live_.motionHeld || clickTimer_.isActive())
        return;
    while (!clicks_.empty()) {
        auto& click = clicks_.front();
        const auto button = click.button;
        if ((button == LeftClick && live_.leftHeld) || (button == RightClick && live_.rightHeld)) {
            clicks_.pop_front();
            continue;
        }
        mouse_.Click(button);
        if (!mouse_.Available()) {
            Enable(false);
            ResetGestures();
            return;
        }
        if (--click.remaining == 0)
            clicks_.pop_front();
        clickTimer_.start(Config::ClickIntervalMs);
        emit Clicked(button);
        return;
    }
}
