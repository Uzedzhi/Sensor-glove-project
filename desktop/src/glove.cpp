#include "glove.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <QRegularExpression>

namespace {
constexpr double DegreesPerRadian = 180.0 / M_PI;
constexpr double MaxMotionStepDegrees = 30.0;
constexpr double OrientationSmoothingSeconds = .035;
constexpr double PressThreshold = 70.0;
constexpr double ReleaseThreshold = 40.0;

constexpr qint64 SampleTimeoutMs = 250;
constexpr qint64 WarmupMs = 1000;
constexpr int ReconnectMs = 1000;
constexpr int ClickIntervalMs = 80;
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

    ResetInput();
    error_.clear();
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
    const bool tuningChanged = !(settings_.tuning == settings.tuning);

    for (int i = 0; i < 4; ++i) {
        const auto& oldFinger = settings_.fingers[i];
        const auto& newFinger = settings.fingers[i];
        const bool calibrationChanged =
            oldFinger.straight != newFinger.straight || oldFinger.bent != newFinger.bent;

        if (calibrationChanged || oldFinger.action != newFinger.action || tuningChanged)
            ResetFinger(i);
    }

    settings_ = settings;
    SyncHolds();

    // Новые gain/плоскости/ускорение не должны применяться к старому шагу.
    // Опора остаётся прежней; очередь неизменённых жестов тоже сохраняется.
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
        const auto step = mouse_.Move(movement);
        if (mouse_.Available()) {
            live_.total += step;
            emit Moved(step);
        } else {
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
    const auto held = [this](Action action) {
        return std::any_of(fingers_.begin(), fingers_.end(), [action](const Filter& finger) {
            return finger.hold == action;
        });
    };

    // Сверяем кнопки после обработки всех пальцев из одного отсчёта.
    // Если кнопку всё ещё держит другой палец, отпускать её не нужно.
    const bool left = held(LeftClick);
    const bool right = held(RightClick);
    if (left != live_.leftHeld)
        mouse_.SetButton(LeftClick, left);
    if (right != live_.rightHeld)
        mouse_.SetButton(RightClick, right);

    const bool available = mouse_.Available();
    live_.leftHeld = available && left;
    live_.rightHeld = available && right;
    if (!available) {
        fingers_ = {};
        clicks_.clear();
        clickTimer_.stop();
        Enable(false);
    }

    const bool motionHeld = held(HoldMotion);
    if (live_.motionHeld == motionHeld)
        return;

    // После паузы первый отсчёт задаёт новую базу для следующего шага.
    live_.motionHeld = motionHeld;
    previous_.reset();
    mouse_.Reset();
}

void Glove::ResetFinger(int index) {
    fingers_[index] = {};

    clicks_.erase(std::remove_if(clicks_.begin(),
                                 clicks_.end(),
                                 [index](const Click& click) { return click.finger == index; }),
                  clicks_.end());
}

void Glove::ResetGestures() {
    fingers_ = {};
    clicks_.clear();
    clickTimer_.stop();
    SyncHolds();
}

void Glove::ProcessFlex(qint64 now) {
    if (!mouse_.Available())
        return;

    // Пауза имеет приоритет над любым действием из этого отсчёта.
    const bool wasPaused = live_.motionHeld;
    bool paused = false;
    for (int i = 0; i < 4; ++i) {
        if (settings_.fingers[i].action == HoldMotion) {
            ProcessFinger(i, now);
            paused |= fingers_[i].hold == HoldMotion;
        }
    }

    if (paused && !wasPaused) {
        for (int i = 0; i < 4; ++i) {
            if (settings_.fingers[i].action != HoldMotion)
                fingers_[i] = {};
        }
        clicks_.clear();
        clickTimer_.stop();
    }

    // На отсчёте выхода из паузы тоже не обрабатываем остальные пальцы.
    // Со следующего отсчёта они заново ждут подтверждённого разгибания.
    if (!paused && !wasPaused) {
        for (int i = 0; i < 4; ++i) {
            if (settings_.fingers[i].action != HoldMotion)
                ProcessFinger(i, now);
        }
    }

    SyncHolds();
    RunClicks();
}

void Glove::ProcessFinger(int index, qint64 now) {
    auto& filter = fingers_[index];
    const auto& finger = settings_.fingers[index];
    const auto& tuning = settings_.tuning;
    const double bend = BendPercent(live_.raw[index], finger);

    // BendPercent возвращает -1 при ошибке ADC или незаданной калибровке.
    if (finger.action == None || bend < 0) {
        ResetFinger(index);
        return;
    }

    // Пропуск samples не подтверждает удержание. При коротком разрыве
    // сохраняем защёлкнутую фазу, но заново собираем медиану и выдержку.
    if (filter.previousAt >= 0 && now - filter.previousAt > tuning.maxGapMs) {
        filter.values.clear();
        filter.candidateAt = -1;
    }
    filter.previousAt = now;

    filter.values.push_back(bend);
    const auto window = static_cast<std::size_t>(tuning.medianWindow);
    if (filter.values.size() > window)
        filter.values.pop_front();
    if (filter.values.size() < window)
        return;

    auto sorted = filter.values;
    std::sort(sorted.begin(), sorted.end());
    const double median = sorted[window / 2];

    // У готового пальца ждём сгиб >=70%, у остальных — разгибание <=40%.
    // Для разгибания проверяем и raw: короткий высокий выброс не перевооружит жест.
    const bool pressing = filter.armed;
    const bool candidate =
        pressing ? median >= PressThreshold : median <= ReleaseThreshold && bend <= ReleaseThreshold;
    if (!candidate) {
        filter.candidateAt = -1;
        return;
    }

    if (filter.candidateAt < 0)
        filter.candidateAt = now;
    const bool buttonHold = finger.action == LeftClick || finger.action == RightClick;
    const int pressMs = buttonHold ? tuning.holdPressMs : tuning.pressMs;
    const int confirmationMs = pressing ? pressMs : tuning.releaseMs;
    if (now - filter.candidateAt < confirmationMs)
        return;

    filter.candidateAt = -1;
    filter.armed = !pressing;

    if (finger.action == HoldMotion || buttonHold) {
        filter.hold = pressing ? finger.action : None;
    } else if (pressing && clicks_.size() < 16) {
        clicks_.push_back({index, finger.action});
    }
}

void Glove::RunClicks() {
    ExpireSamples(Now());
    if (live_.motionHeld)
        return;

    // Двойной клик отпустил бы ЛКМ посреди перетаскивания.
    if (live_.leftHeld) {
        clicks_.erase(std::remove_if(clicks_.begin(), clicks_.end(),
                                     [](const Click& click) { return click.action == DoubleClick; }),
                      clicks_.end());
    }

    if (clicks_.empty() || clickTimer_.isActive())
        return;

    // За один вызов отдаём один клик, даже если несколько пальцев
    // подтвердили сгиб в одном отсчёте. Двойной остаётся в начале очереди.
    auto& click = clicks_.front();
    const auto action = click.action == DoubleClick ? LeftClick : click.action;
    mouse_.Click(action);
    if (!mouse_.Available()) {
        Enable(false);
        ResetGestures();
        return;
    }

    if (click.action == DoubleClick && !click.second)
        click.second = true;
    else
        clicks_.pop_front();

    clickTimer_.start(ClickIntervalMs);
    emit Clicked(action);
}
