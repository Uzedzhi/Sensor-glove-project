#pragma once

namespace Config {
    inline constexpr char SerialPort[] = "/dev/ttyACM0";

    inline constexpr double NoiseThresholdDegS = 3.0;
    inline constexpr bool   CursorAcceleration = true;

    inline constexpr int PressMs = 50;
    inline constexpr int HoldPressMs = 100;
    inline constexpr int ReleaseMs = 40;
    inline constexpr int MaxSampleGapMs = 30;
    inline constexpr int MedianWindow = 3;
}
