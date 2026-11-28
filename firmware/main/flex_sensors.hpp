#pragma once

#include <array>
#include <cstdint>

#include "esp_adc/adc_oneshot.h"

// Первые три пальца используют ADC1, безымянный — ADC2.
// Begin вызывается один раз перед циклом измерений.
class FlexSensors {
public:
    ~FlexSensors();

    void Begin();
    std::array<int, 4> Read(); // -1 — ошибка ADC; порядок: большой → безымянный.
    void ReadAndLog();

private:
    std::array<adc_oneshot_unit_handle_t, 2> units_{};
    std::array<bool, 4> ready_{};
    std::array<std::int64_t, 4> lastError_{{-1000000, -1000000, -1000000, -1000000}};
};
