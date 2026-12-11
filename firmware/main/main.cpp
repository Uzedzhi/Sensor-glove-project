#include <algorithm>
#include <array>
#include <cstdint>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "flex_sensors.hpp"
#include "../../common/radio_protocol.hpp"
#if CONFIG_BT_NIMBLE_ENABLED
#include "wireless.hpp"
#endif

namespace {
using u8 = std::uint8_t;
constexpr char Tag[] = "bno055";
constexpr int I2cTimeoutMs = 20;

// Используем регистры страницы 0. Адреса оставлены рядом с именами,
// чтобы последовательность настройки ниже читалась без числовых констант.
enum Register : u8 {
    ChipId = 0,
    Page = 7,
    Quaternion = 0x20,
    Calibration = 0x35,
    SystemStatus = 0x39,
    SystemError = 0x3A,
    Units = 0x3B,
    Mode = 0x3D,
    Power = 0x3E,
    Trigger = 0x3F
};

constexpr u8 Ndof = 0x0C;

// FreeRTOS считает время в ticks. Округляем вверх до целого tick.
constexpr TickType_t TicksForMs(unsigned ms) {
    return (static_cast<std::uint64_t>(ms) * configTICK_RATE_HZ + 999) / 1000;
}

class SleepButton {
public:
    void Begin() {
        // Кнопка без фиксации между D10 и GND, отпущенный вход подтянут к питанию.
        gpio_config_t config{};
        config.pin_bit_mask = 1ULL << Pin;
        config.mode = GPIO_MODE_INPUT;
        config.pull_up_en = GPIO_PULLUP_ENABLE;
        gpio_config(&config);
        stable_ = raw_ = gpio_get_level(Pin);
    }

    bool Pressed() {
        const int level = gpio_get_level(Pin);
        const auto now = esp_timer_get_time();
        if (level != raw_) {
            raw_ = level;
            changedAt_ = now;
        }
        if (raw_ == stable_ || now - changedAt_ < 30000)
            return false;

        stable_ = raw_;
        return stable_ == 0;
    }

private:
    static constexpr auto Pin = GPIO_NUM_10;
    int raw_ = 1, stable_ = 1;
    std::int64_t changedAt_ = 0;
};

// Порядок кватерниона — W/X/Y/Z, калибровки — SYS/GYR/ACC/MAG.
struct BnoSample {
    std::array<float, 4> quaternion{};
    std::array<unsigned, 4> calibration{};
};

// Два little-endian байта дают signed Q14: реальное число = значение / 2^14.
BnoSample DecodeSample(const std::array<u8, 8>& bytes, u8 calibration) {
    BnoSample sample;
    for (unsigned i = 0; i < 4; ++i) {
        const int word = bytes[2 * i] | (bytes[2 * i + 1] << 8);
        sample.quaternion[i] = (word >= 0x8000 ? word - 0x10000 : word) / 16384.0f;
        sample.calibration[i] = (calibration >> (6 - 2 * i)) & 3;
    }
    return sample;
}

// Порядок работы задаёт app_main: BeginBus → Detect → Initialize → чтение.
// ReadSample вызывается после успешного Initialize в основном цикле.
class Bno055 {
public:
    ~Bno055() {
        RemoveDevice();
        if (bus_)
            i2c_del_master_bus(bus_);
    }

    bool BeginBus() {
        static_assert(CONFIG_BNO055_I2C_SDA_GPIO != CONFIG_BNO055_I2C_SCL_GPIO);

        // На XIAO D4/D5 соответствуют GPIO6/GPIO7.
        i2c_master_bus_config_t config{};
        config.i2c_port = I2C_NUM_0;
        config.sda_io_num = static_cast<gpio_num_t>(CONFIG_BNO055_I2C_SDA_GPIO);
        config.scl_io_num = static_cast<gpio_num_t>(CONFIG_BNO055_I2C_SCL_GPIO);
        config.clk_source = I2C_CLK_SRC_DEFAULT;
        config.glitch_ignore_cnt = 7;
        config.flags.enable_internal_pullup = true;

        const auto result = i2c_new_master_bus(&config, &bus_);
        ESP_LOGI(Tag,
                 "I2C SDA=GPIO%d SCL=GPIO%d, %d Hz; bus=%s",
                 config.sda_io_num,
                 config.scl_io_num,
                 CONFIG_BNO055_I2C_FREQUENCY_HZ,
                 esp_err_to_name(result));
        return result == ESP_OK;
    }

    bool Detect() {
        RemoveDevice();

        // Адрес определяется подключением ADR у конкретного модуля BNO055.
        for (u8 address : {0x28, 0x29}) {
            if (i2c_master_probe(bus_, address, I2cTimeoutMs) != ESP_OK)
                continue;

            i2c_device_config_t config{};
            config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
            config.device_address = address;
            config.scl_speed_hz = CONFIG_BNO055_I2C_FREQUENCY_HZ;

            u8 id = 0;
            if (i2c_master_bus_add_device(bus_, &config, &device_) == ESP_OK && Read(ChipId, &id) == ESP_OK &&
                id == 0xA0) {
                ESP_LOGI(Tag, "BNO055 confirmed at 0x%02X, CHIP_ID=0xA0", address);
                return true;
            }
            RemoveDevice();
        }
        ESP_LOGW(Tag, "BNO055 not found at 0x28/0x29");
        return false;
    }

    bool Initialize() {
        // После отдельного сброса ESP датчик может всё ещё спать.
        if (!NormalPower())
            return false;

        // 1. Переключаем датчик в CONFIG и выполняем soft reset.
        if (!Write(Page, 0) || !Write(Mode, 0))
            return false;
        vTaskDelay(TicksForMs(30));
        if (!Write(Trigger, 0x20))
            return false; // Soft reset устраняет прежний сбой NDOF.

        // 2. Во время загрузки I2C временно не отвечает. Ждём CHIP_ID=0xA0.
        const auto boot = esp_timer_get_time();
        vTaskDelay(TicksForMs(650));
        u8 id = 0;
        while (Read(ChipId, &id) != ESP_OK || id != 0xA0) {
            if (esp_timer_get_time() - boot > 2000000) {
                ESP_LOGE(Tag, "BNO055 boot timeout");
                return false;
            }
            vTaskDelay(TicksForMs(20));
        }

        // 3. После загрузки задаём питание и единицы измерений.
        vTaskDelay(TicksForMs(50));
        if (!Write(Page, 0) || !Write(Power, 0))
            return false;
        vTaskDelay(TicksForMs(10));
        if (!Write(Units, 0) || !Write(Trigger, 0))
            return false;
        vTaskDelay(TicksForMs(20));

        return StartFusion();
    }

    bool Suspend() {
        if (!Write(Mode, 0))
            return false;
        vTaskDelay(TicksForMs(30)); // Дождаться CONFIGMODE перед сменой питания.
        return Write(Power, 0x02);
    }

    bool Resume() {
        return NormalPower() && StartFusion();
    }

private:
    bool NormalPower() {
        if (!Write(Power, 0))
            return false;
        vTaskDelay(TicksForMs(30));
        return true;
    }

    bool StartFusion() {
        // Ждём реального статуса fusion как при загрузке, так и после сна.
        if (!Write(Mode, Ndof))
            return false;
        const auto fusion = esp_timer_get_time();
        vTaskDelay(TicksForMs(30));

        u8 mode = 0, status = 0, error = 0;
        while (esp_timer_get_time() - fusion < 2000000) {
            const bool ok = Read(Mode, &mode) == ESP_OK && Read(SystemStatus, &status) == ESP_OK &&
                            Read(SystemError, &error) == ESP_OK;
            if (ok && status == 1)
                break; // SYS_ERR имеет смысл только при SYS_STATUS=1.
            if (ok && (mode & 15) == Ndof && status == 5) {
                ESP_LOGI(Tag, "NDOF ready; system_status=5; poll=%d ms", CONFIG_BNO055_OUTPUT_INTERVAL_MS);
                return true;
            }
            vTaskDelay(TicksForMs(20));
        }

        ESP_LOGE(Tag, "NDOF failed: mode=0x%02X, system_status=%u, system_error=%u", mode, status, error);
        return false;
    }

    esp_err_t ReadSample(BnoSample& sample) {
        // BNO055 хранит четыре компоненты последовательно, по два байта.
        std::array<u8, 8> bytes{};
        u8 calibration = 0;

        auto result = Read(Quaternion, bytes.data(), bytes.size());
        if (result == ESP_OK)
            result = Read(Calibration, &calibration);
        if (result == ESP_OK)
            sample = DecodeSample(bytes, calibration);
        return result;
    }

public:
    bool ReadOrientation(BnoSample& sample) {
        const auto result = ReadSample(sample);

        // Первые samples fusion могут быть нулевыми; их ещё нельзя использовать.
        if (result != ESP_OK ||
            std::all_of(sample.quaternion.begin(), sample.quaternion.end(), [](float x) { return x == 0; })) {
            if (esp_timer_get_time() - lastError_ >= 1000000) {
                ESP_LOGW(Tag, "No orientation: %s", esp_err_to_name(result));
                lastError_ = esp_timer_get_time();
            }
            return false;
        }

        return true;
    }

private:
    esp_err_t Read(u8 reg, u8* data, unsigned size = 1) {
        return i2c_master_transmit_receive(device_, &reg, 1, data, size, I2cTimeoutMs);
    }

    bool Write(u8 reg, u8 value) {
        const u8 bytes[] = {reg, value};
        const auto result = i2c_master_transmit(device_, bytes, sizeof(bytes), I2cTimeoutMs);
        if (result != ESP_OK)
            ESP_LOGE(Tag, "Write 0x%02X: %s", reg, esp_err_to_name(result));
        return result == ESP_OK;
    }

    void RemoveDevice() {
        if (device_)
            i2c_master_bus_rm_device(device_);
        device_ = nullptr;
    }

    i2c_master_bus_handle_t bus_ = nullptr;
    i2c_master_dev_handle_t device_ = nullptr;
    std::int64_t lastError_ = -1000000;
};

struct Measurement {
    std::int64_t atUs;
    BnoSample bno;
    std::array<int, 4> flex;
    bool orientationValid;
};

Measurement Measure(Bno055& sensor, FlexSensors& flex, bool orientationEnabled = true) {
    const auto atUs = esp_timer_get_time();
    BnoSample bno;
    const bool valid = orientationEnabled && sensor.ReadOrientation(bno);
    return {atUs, bno, flex.Read(), valid};
}

[[maybe_unused]] Radio::Frame RadioFrame(const Measurement& measurement) {
    Radio::Measurement sample;
    sample.timeMs = measurement.atUs / 1000;
    sample.orientation = measurement.orientationValid;
    sample.flex = measurement.flex;
    for (int i = 0; i < 4; ++i) {
        sample.quaternion[i] = static_cast<std::int16_t>(measurement.bno.quaternion[i] * 16384);
        sample.calibration = (sample.calibration << 2) | measurement.bno.calibration[i];
    }
    return Radio::Encode(sample);
}

void LogMeasurement(const Measurement& measurement) {
    if (measurement.orientationValid) {
        const auto& q = measurement.bno.quaternion;
        const auto& c = measurement.bno.calibration;
        ESP_LOGI(Tag,
                 "Quaternion W=%.4f X=%.4f Y=%.4f Z=%.4f | Cal SYS=%u GYR=%u ACC=%u MAG=%u",
                 q[0], q[1], q[2], q[3], c[0], c[1], c[2], c[3]);
    }
    FlexSensors::Log(measurement.flex);
}

// Диагностика цикла: частота по времени начала samples, стоимость чтения
// вместе с логами и число пропущенных сроков. Record вызывается перед Report.
struct TimingStats {
    unsigned polls = 0, samples = 0, overruns = 0;
    std::int64_t total = 0, maximum = 0, first = 0, last = 0, since = esp_timer_get_time();

    void Record(std::int64_t start, std::int64_t end, bool valid) {
        if (polls == 0)
            first = start;
        last = start;
        ++polls;
        samples += valid;
        total += end - start;
        maximum = std::max(maximum, end - start);
    }

    void ReportIfDue() {
        constexpr auto interval = CONFIG_BNO055_TIMING_REPORT_INTERVAL_MS * 1000LL;
        if (!interval || esp_timer_get_time() - since < interval)
            return;
        const double rate = polls > 1 ? (polls - 1) * 1000000.0 / (last - first) : 0;
        ESP_LOGI(
            Tag,
            "Timing: poll_hz=%.2f polls=%u samples=%u read_log_avg_us=%.1f read_log_max_us=%lld overruns=%u",
            rate,
            polls,
            samples,
            double(total) / polls,
            static_cast<long long>(maximum),
            overruns);
        *this = TimingStats{};
    }
};

} // namespace

extern "C" void app_main() {
    ESP_LOGI(Tag, "Starting BNO055 on XIAO ESP32-C3");
    vTaskDelay(TicksForMs(700));

    // Инициализация полностью заканчивается до перехода к измерениям.
    Bno055 sensor;
    if (!sensor.BeginBus())
        return;
    while (!sensor.Detect() || !sensor.Initialize()) {
        ESP_LOGW(Tag, "Retrying BNO055 initialization in 2 seconds");
        vTaskDelay(TicksForMs(2000));
    }

    FlexSensors flex;
    flex.Begin();
    SleepButton button;
    button.Begin();
    bool orientationEnabled = true;

    #if CONFIG_BT_NIMBLE_ENABLED
    Wireless::Begin();
    #endif

    // Основной цикл — один sample каждые 10 мс при исходной настройке.
    TimingStats timing;
    constexpr auto period = TicksForMs(CONFIG_BNO055_OUTPUT_INTERVAL_MS);
    auto lastPoll = xTaskGetTickCount() - period;

    while (true) {
        if (button.Pressed()) {
            if (orientationEnabled && sensor.Suspend()) {
                orientationEnabled = false;
                ESP_LOGI(Tag, "BNO055 suspended");
            } else {
                // Если вход в сон прервался в CONFIGMODE, тоже восстанавливаем NDOF.
                orientationEnabled = sensor.Resume();
                if (!orientationEnabled)
                    ESP_LOGW(Tag, "Orientation paused; press the button to retry");
            }
        }

        // Даже при редкой телеметрии проверяем кнопку каждые 10 мс.
        auto now = xTaskGetTickCount();
        const auto elapsed = now - lastPoll;
        if (elapsed < period) {
            xTaskDelayUntil(&now, std::min(period - elapsed, TicksForMs(10)));
            continue;
        }
        lastPoll = now;
        const auto measurement = Measure(sensor, flex, orientationEnabled);
        #if CONFIG_BT_NIMBLE_ENABLED
        if (Wireless::Active())
            Wireless::Publish(RadioFrame(measurement));
        else
        #endif
            LogMeasurement(measurement);
        timing.Record(measurement.atUs, esp_timer_get_time(), measurement.orientationValid);
        timing.ReportIfDue();
        if (xTaskGetTickCount() - lastPoll >= period) {
            ++timing.overruns;
            lastPoll = xTaskGetTickCount(); // Пропускаем срок вместо серии быстрых чтений.
        }
    }
}
