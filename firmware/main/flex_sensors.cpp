#include "flex_sensors.hpp"

#include <cstdio>

#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

namespace {
constexpr char Tag[] = "flex";
// Порядок: D0/GPIO2, D1/GPIO3, D2/GPIO4, D3/GPIO5.
constexpr std::array<adc_channel_t, 4> Channels{{ADC_CHANNEL_2, ADC_CHANNEL_3, ADC_CHANNEL_4, ADC_CHANNEL_0}};
constexpr std::array<const char*, 4> Names{{"THUMB", "INDEX", "MIDDLE", "RING"}};
} // namespace

FlexSensors::~FlexSensors() {
    for (auto unit : units_)
        if (unit)
            adc_oneshot_del_unit(unit);
}

void FlexSensors::Begin() {
    ESP_LOGI(Tag, "XIAO: THUMB D0/GPIO2, INDEX D1/GPIO3, MIDDLE D2/GPIO4, RING D3/GPIO5");
    ESP_LOGW(Tag, "D3 uses forced ADC2; readings may be unstable");

    // Создаём по одному handle на ADC-unit, а не на каждый палец.
    for (unsigned u = 0; u < 2; ++u) {
        adc_oneshot_unit_init_cfg_t config{};
        config.unit_id = u == 0 ? ADC_UNIT_1 : ADC_UNIT_2;
        config.ulp_mode = ADC_ULP_MODE_DISABLE;
        const auto result = adc_oneshot_new_unit(&config, &units_[u]);
        if (result != ESP_OK)
            ESP_LOGE(Tag, "ADC%u init: %s", u + 1, esp_err_to_name(result));
    }

    // Общий режим измерения, затем настройка четырёх каналов.
    adc_oneshot_chan_cfg_t config{};
    config.bitwidth = ADC_BITWIDTH_12;
    config.atten = ADC_ATTEN_DB_12;
    for (unsigned i = 0; i < 4; ++i) {
        const auto unit = units_[i == 3 ? 1 : 0];
        ready_[i] = unit && adc_oneshot_config_channel(unit, Channels[i], &config) == ESP_OK;
    }
}

std::array<int, 4> FlexSensors::Read() {
    std::array<int, 4> values{{-1, -1, -1, -1}};

    // Ошибка одного канала не должна останавливать остальные три.
    for (unsigned i = 0; i < 4; ++i) {
        if (!ready_[i])
            continue;

        int raw;
        const auto result = adc_oneshot_read(units_[i == 3 ? 1 : 0], Channels[i], &raw);
        if (result == ESP_OK)
            values[i] = raw;
        // Ограничиваем только повтор ошибок, обычные samples идут каждый цикл.
        else if (esp_timer_get_time() - lastError_[i] >= 1000000) {
            ESP_LOGW(Tag, "%s ADC read: %s", Names[i], esp_err_to_name(result));
            lastError_[i] = esp_timer_get_time();
        }
    }
    return values;
}

void FlexSensors::ReadAndLog() {
    const auto values = Read();
    char text[4][12];
    for (unsigned i = 0; i < 4; ++i) {
        if (values[i] < 0)
            std::snprintf(text[i], sizeof(text[i]), "ERR");
        else
            std::snprintf(text[i], sizeof(text[i]), "%d", values[i]);
    }
    ESP_LOGI(Tag, "Flex RAW THUMB=%s INDEX=%s MIDDLE=%s RING=%s", text[0], text[1], text[2], text[3]);
}
