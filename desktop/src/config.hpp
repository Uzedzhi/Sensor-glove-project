#pragma once

namespace Config {
    enum class Mode { Usb, Ble, Wifi };
    inline constexpr Mode Transport = Mode::Usb;
    inline constexpr char BleName[] = "Glove";

    inline constexpr unsigned BlePasskey = 123321;

    inline constexpr char SerialPort[] = "/dev/ttyACM0";

    inline constexpr double NoiseThresholdDegS = 3.0;
    inline constexpr bool   CursorAcceleration = true;
    inline constexpr double CursorUnitsPerWheelStep = 40.0;

    inline constexpr int AssemblyMs = 120;
    inline constexpr int ClickIntervalMs = 80;
    inline constexpr int PressMs = 50;
    inline constexpr int HoldPressMs = 100;
    inline constexpr int ReleaseMs = 40;
    inline constexpr int MaxSampleGapMs = 30;
    inline constexpr int MedianWindow = 3;
}
