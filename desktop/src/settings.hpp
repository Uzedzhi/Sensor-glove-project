#pragma once

#include <array>

#include <QStringList>

#include "config.hpp"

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
    DoubleClick
};

// Порядок элементов совпадает с enum и порядком пальцев в пакете ESP.
inline const QStringList PlaneNames{"XY", "XZ", "YZ", "None"};
inline const QStringList ActionNames{"none", "left_click", "right_click", "middle_click", "double_click"};
inline const QStringList FingerNames{"thumb", "index", "middle", "ring"};
inline const QStringList FingerLabels{"Большой", "Указательный", "Средний", "Безымянный"};

struct Axis {
    Plane plane = XY;
    bool invert = true;
    double gain = 20; // Единиц относительного движения на градус поворота.
};

struct Finger {
    int straight = -1; // -1 — точка ещё не откалибрована.
    int bent = -1;
    Action action = None;
};

// Общие параметры фильтра четырёх пальцев. Все времена — в миллисекундах.
struct GestureTuning {
    int pressMs = Config::PressMs;
    int releaseMs = Config::ReleaseMs;
    int medianWindow = Config::MedianWindow;
    int maxGapMs = Config::MaxSampleGapMs;

    bool operator==(const GestureTuning& other) const {
        return pressMs == other.pressMs && releaseMs == other.releaseMs &&
               medianWindow == other.medianWindow && maxGapMs == other.maxGapMs;
    }
};

struct Settings {
    std::array<Axis, 2> axes{{{}, {YZ, true, 20}}};
    // В обычном приложении берутся из config.hpp; поля нужны расчёту движения.
    double deadzone = Config::NoiseThresholdDegS;
    bool acceleration = Config::CursorAcceleration;

    std::array<Finger, 4> fingers{};
    GestureTuning tuning;
};

bool Calibrated(const Finger& finger);
double BendPercent(int raw, const Finger& finger);

QString ProfilePath();
Settings LoadSettings(const QString& path, QString& error);
bool SaveSettings(const QString& path, const Settings& settings, QString& error);
