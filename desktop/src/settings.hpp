#pragma once

#include <array>
#include <optional>

#include <QStringList>

#include "config.hpp"
#include "bindings.hpp"

// Плоскость XY означает вращение вокруг Z, XZ — вокруг Y, YZ — вокруг X.
enum Plane {
    XY,
    XZ,
    YZ,
    Off
};

enum Action {
    None,
    LeftClick,
    RightClick,
    MiddleClick,
    DoubleClick,
    HoldMotion
};

// Порядок вариантов совпадает с enum.
inline const QStringList PlaneNames{"XY", "XZ", "YZ", "None"};
inline const QStringList ActionNames{"none", "left_click", "right_click", "middle_click", "double_click", "hold_motion"};

// Исторические имена каналов D0–D3 в USB и ключах JSON-профиля.
inline const QStringList FingerNames{"thumb", "index", "middle", "ring"};
inline const QStringList FingerLabels{"Безымянный", "Указательный", "Средний", "Большой"};

struct Axis {
    Plane plane = XY;
    bool invert = true;
    double gain = 20; // Единиц относительного движения на градус поворота.
};

struct Finger {
    int straight = -1; // -1 — точка ещё не откалибрована.
    int bent = -1;
    Action action = None; // Legacy profile import
    int extended = -1;
};

// Общие параметры фильтра четырёх пальцев. Все времена — в миллисекундах.
struct GestureTuning {
    int pressMs = Config::PressMs;
    int releaseMs = Config::ReleaseMs;
    int medianWindow = Config::MedianWindow;
    int maxGapMs = Config::MaxSampleGapMs;
    int holdPressMs = Config::HoldPressMs;

    bool operator==(const GestureTuning& other) const {
        return pressMs == other.pressMs && releaseMs == other.releaseMs &&
               medianWindow == other.medianWindow && maxGapMs == other.maxGapMs &&
               holdPressMs == other.holdPressMs;
    }
};

struct Settings {
    std::array<Axis, 2> axes{{{}, {YZ, true, 20}}};
    // В обычном приложении берутся из config.hpp; поля нужны расчёту движения.
    double deadzone = Config::NoiseThresholdDegS;
    bool acceleration = Config::CursorAcceleration;

    std::array<Finger, 4> fingers{};
    GestureTuning tuning;
    std::optional<Bindings> bindings;
};

bool Calibrated(const Finger& finger);
std::optional<double> BendPercent(int raw, const Finger& finger);

QString ProfilePath();
Settings LoadSettings(const QString& path, QString& error);
bool SaveSettings(const QString& path, const Settings& settings, QString& error);

std::optional<Bindings> LoadOrCreateBindings(const QString& profile, const Settings& legacy, QString& error);
