#pragma once

namespace Config {
    inline constexpr char SerialPort[] = "/dev/ttyACM0";

    inline constexpr double NoiseThresholdDegS = 3.0;
    inline constexpr bool   CursorAcceleration = false;

    inline constexpr int PressMs = 40;
    inline constexpr int ReleaseMs = 50;
    inline constexpr int MedianWindow = 3;
    inline constexpr int MaxSampleGapMs = 40;
}