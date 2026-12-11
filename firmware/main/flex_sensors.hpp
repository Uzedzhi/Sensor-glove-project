#pragma once

#include <array>
#include <cstdint>

#include "esp_adc/adc_oneshot.h"

// D0–D2 используют ADC1, большой палец на D3 — ADC2.
// Begin вызывается один раз перед циклом измерений.
class FlexSensors {
public:
    ~FlexSensors();

    void Begin();
    std::array<int, 4> Read(); // -1 — ошибка ADC; порядок каналов D0–D3.
    static void Log(const std::array<int, 4>& values);

private:
    std::array<adc_oneshot_unit_handle_t, 2> units_{};
    std::array<bool, 4> ready_{};
    std::array<std::int64_t, 4> lastError_{{-1000000, -1000000, -1000000, -1000000}};
};
