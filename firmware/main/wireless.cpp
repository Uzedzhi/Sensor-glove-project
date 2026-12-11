#include "wireless.hpp"

#include "sdkconfig.h"
#if CONFIG_BT_NIMBLE_ENABLED

#include <atomic>
#include <cstring>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "latest_frame.hpp"
#include "wifi_stream.hpp"

#include "freertos/queue.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

extern "C" void ble_store_config_init();

namespace {
constexpr char Tag[] = "glove-radio";
LatestFrame latest;
std::atomic_bool bleStreaming{false};

constexpr auto NoPeer = BLE_HS_CONN_HANDLE_NONE;
constexpr ble_uuid128_t Uuid(std::uint8_t index) {
    return {{BLE_UUID_TYPE_128},
            {0x65, 0x5f, 0x72, 0x3f, 0x8f, 0x20, 0x3c, 0x8a,
             0x24, 0x4a, 0x34, 0x4f, index, 0x00, 0xab, 0xea}};
}

constexpr auto serviceUuid = Uuid(1);
constexpr auto commandUuid = Uuid(2);
constexpr auto sampleUuid = Uuid(3);
constexpr auto statusUuid = Uuid(4);

struct Control {
    std::uint16_t peer;
    std::uint8_t size;
    Radio::Frame bytes;
};

QueueHandle_t commands;
TaskHandle_t worker;
std::atomic<std::uint16_t> peer{NoPeer};
std::atomic<std::uint32_t> peerGeneration{0};
std::atomic_bool sampleSubscribed{false};
std::atomic_bool statusSubscribed{false};
std::uint16_t sampleHandle, statusHandle;
std::uint8_t ownAddress;
ble_gatt_chr_def characteristics[4]{};
ble_gatt_svc_def services[2]{};

bool Authenticated(std::uint16_t handle) {
    ble_gap_conn_desc connection{};
    return handle != NoPeer && ble_gap_conn_find(handle, &connection) == 0 &&
           connection.sec_state.encrypted && connection.sec_state.authenticated;
}

int Access(std::uint16_t handle, std::uint16_t, ble_gatt_access_ctxt* ctxt, void*) {
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR)
        return BLE_ATT_ERR_READ_NOT_PERMITTED;
    if (!Authenticated(handle))
        return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;

    const auto size = OS_MBUF_PKTLEN(ctxt->om);
    Control command{handle, static_cast<std::uint8_t>(size), {}};
    if (size == 0 || size > command.bytes.size())
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    if (os_mbuf_copydata(ctxt->om, 0, size, command.bytes.data()) != 0 ||
        xQueueSend(commands, &command, 0) != pdTRUE)
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    return 0;
}

void Advertise();

int Gap(ble_gap_event* event, void*) {
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0)
            Advertise();
        else
            peer = event->connect.conn_handle;
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        peer = NoPeer;
        ++peerGeneration;
        bleStreaming = false;
        sampleSubscribed = false;
        statusSubscribed = false;
        xQueueReset(commands);
        Advertise();
        break;
    case BLE_GAP_EVENT_CONN_UPDATE: {
        ble_gap_conn_desc connection{};
        if (event->conn_update.status == 0 && ble_gap_conn_find(event->conn_update.conn_handle, &connection) == 0)
            ESP_LOGI(Tag, "BLE connection interval %.2f ms, latency %u", connection.conn_itvl * 1.25, connection.conn_latency);
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == sampleHandle)
            sampleSubscribed = event->subscribe.cur_notify;
        if (event->subscribe.attr_handle == statusHandle)
            statusSubscribed = event->subscribe.cur_notify;
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // Linux мог потерять свою копию ключа. Разрешаем новое сопряжение с PIN.
        const auto& pairing = event->repeat_pairing;
        ble_gap_conn_desc connection{};
        if (!pairing.new_authenticated || !pairing.new_bonding ||
            ble_gap_conn_find(pairing.conn_handle, &connection) != 0 ||
            ble_store_util_delete_peer(&connection.peer_id_addr) != 0)
            return BLE_GAP_REPEAT_PAIRING_IGNORE;
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            ble_sm_io answer{};
            answer.action = BLE_SM_IOACT_DISP;
            answer.passkey = CONFIG_GLOVE_BLE_PASSKEY;
            ble_sm_inject_io(event->passkey.conn_handle, &answer);
        }
        break;
    default:
        break;
    }
    return 0;
}

void Advertise() {
    ble_hs_adv_fields advert{};
    advert.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    auto uuid = serviceUuid;
    advert.uuids128 = &uuid;
    advert.num_uuids128 = 1;
    advert.uuids128_is_complete = 1;
    ble_gap_adv_set_fields(&advert);

    ble_hs_adv_fields scan{};
    const auto* name = ble_svc_gap_device_name();
    scan.name = reinterpret_cast<const std::uint8_t*>(name);
    scan.name_len = std::strlen(name);
    scan.name_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&scan);

    ble_gap_adv_params parameters{};
    parameters.conn_mode = BLE_GAP_CONN_MODE_UND;
    parameters.disc_mode = BLE_GAP_DISC_MODE_GEN;
    const auto error = ble_gap_adv_start(ownAddress, nullptr, BLE_HS_FOREVER, &parameters, Gap, nullptr);
    if (error)
        ESP_LOGW(Tag, "BLE advertising: %d", error);
}

void Sync() {
    if (ble_hs_util_ensure_addr(0) == 0 && ble_hs_id_infer_auto(0, &ownAddress) == 0)
        Advertise();
}

bool Notify(std::uint16_t handle, const std::uint8_t* bytes, std::size_t count) {
    const auto connection = peer.load();
    if (!Authenticated(connection))
        return false;
    auto* buffer = ble_hs_mbuf_from_flat(bytes, count);
    return buffer && ble_gatts_notify_custom(connection, handle, buffer) == 0;
}

void BeginBle() {
    if (CONFIG_GLOVE_BLE_PASSKEY < 100000) {
        ESP_LOGI(Tag, "Wireless inactive. Set Glove wireless pairing code in menuconfig.");
        return;
    }
    if (nimble_port_init() != ESP_OK) {
        ESP_LOGE(Tag, "Could not initialize NimBLE");
        return;
    }

    commands = xQueueCreate(12, sizeof(Control));
    if (!commands)
        return;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set(CONFIG_GLOVE_BLE_NAME);

    characteristics[0].uuid = &commandUuid.u;
    characteristics[0].access_cb = Access;
    characteristics[0].flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_AUTHEN;
    characteristics[1].uuid = &sampleUuid.u;
    characteristics[1].access_cb = Access;
    characteristics[1].flags = BLE_GATT_CHR_F_NOTIFY;
    characteristics[1].val_handle = &sampleHandle;
    characteristics[2].uuid = &statusUuid.u;
    characteristics[2].access_cb = Access;
    characteristics[2].flags = BLE_GATT_CHR_F_NOTIFY;
    characteristics[2].val_handle = &statusHandle;
    services[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
    services[0].uuid = &serviceUuid.u;
    services[0].characteristics = characteristics;

    if (ble_gatts_count_cfg(services) || ble_gatts_add_svcs(services)) {
        ESP_LOGE(Tag, "Could not register Glove GATT service");
        return;
    }

    ble_hs_cfg.sync_cb = Sync;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();

    nimble_port_freertos_init([](void*) {
        nimble_port_run();
        nimble_port_freertos_deinit();
    });
}

esp_netif_t* accessPoint;
bool wifiStarted = false;
std::optional<Radio::WifiAccess> accessInfo;
std::size_t accessOffset = 0;

bool InitAccessPoint() {
    if (accessPoint)
        return true;

    if (esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK)
        return false;

    auto* netif = esp_netif_create_default_wifi_ap();
    const wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    if (!netif || esp_wifi_init(&config) != ESP_OK ||
        esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK || esp_wifi_set_mode(WIFI_MODE_AP) != ESP_OK)
        return false;

    accessPoint = netif;
    return true;
}

void StopWifi() {
    WifiStream::Close();
    accessInfo.reset();
    if (wifiStarted)
        esp_wifi_stop();
    wifiStarted = false;
}

bool StartWifi() {
    StopWifi();
    if (!InitAccessPoint())
        return false;

    wifi_config_t config{};
    std::memcpy(config.ap.ssid, Radio::WifiSsid, sizeof(Radio::WifiSsid) - 1);
    config.ap.ssid_len = sizeof(Radio::WifiSsid) - 1;
    config.ap.channel = 6;
    config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    config.ap.max_connection = 1;

    // Новый пароль для каждого запуска точки. Передаём его через защищённый BLE.
    std::array<std::uint8_t, Radio::WifiPasswordBytes> random;
    esp_fill_random(random.data(), random.size());
    for (std::size_t i = 0; i < random.size(); ++i)
        config.ap.password[i] = "0123456789abcdef"[random[i] & 15];

    if (esp_wifi_set_config(WIFI_IF_AP, &config) != ESP_OK || esp_wifi_start() != ESP_OK)
        return false;
    wifiStarted = true;

    esp_netif_ip_info_t ip{};
    if (esp_netif_get_ip_info(accessPoint, &ip) != ESP_OK || !ip.ip.addr) {
        StopWifi();
        return false;
    }

    const auto endpoint = WifiStream::Open(ip.ip.addr);
    if (!endpoint) {
        StopWifi();
        return false;
    }

    accessInfo.emplace();
    std::copy(endpoint->begin(), endpoint->end(), accessInfo->begin());
    std::copy_n(config.ap.password, Radio::WifiPasswordBytes, accessInfo->begin() + Radio::EndpointBytes);
    accessOffset = 0;
    return true;
}

void SendAccessInfo() {
    if (!accessInfo || !statusSubscribed)
        return;

    // Уведомления по умолчанию вмещают 20 байт, два занимает заголовок.
    Radio::Frame part{};
    part[0] = Radio::WifiAccessInfo;
    part[1] = accessOffset;
    const auto count = std::min<std::size_t>(part.size() - 2, accessInfo->size() - accessOffset);
    std::copy_n(accessInfo->data() + accessOffset, count, part.data() + 2);
    if (Notify(statusHandle, part.data(), count + 2)) {
        accessOffset += count;
        if (accessOffset == accessInfo->size())
            accessInfo.reset();
    }
}

void ProcessControl(const Control& command) {
    if (command.size != 1)
        return;

    if (command.bytes[0] == Radio::StartBle) {
        StopWifi();
        latest.Take();
        // Единица интервала 1,25 мс. Central утверждает итоговый интервал.
        ble_gap_upd_params params{};
        params.itvl_min = 6;
        params.itvl_max = 8;
        params.supervision_timeout = 200;
        ble_gap_update_params(command.peer, &params);
        bleStreaming = true;
    } else if (command.bytes[0] == Radio::StartWifi) {
        bleStreaming = false;
        if (!StartWifi()) {
            constexpr std::uint8_t error[] = {Radio::WifiError};
            Notify(statusHandle, error, sizeof(error));
        }
    }
}

void Worker(void*) {
    auto generation = peerGeneration.load();
    for (;;) {
        const auto current = peerGeneration.load();
        if (generation != current || peer == NoPeer) {
            generation = current;
            if (wifiStarted)
                StopWifi();
        }

        Control command;
        while (xQueueReceive(commands, &command, 0) == pdTRUE) {
            if (command.peer == peer && Authenticated(command.peer))
                ProcessControl(command);
        }

        SendAccessInfo();
        WifiStream::Poll();

        if (const auto sample = latest.Take()) {
            if (bleStreaming && sampleSubscribed)
                Notify(sampleHandle, sample->data(), sample->size());
            else
                WifiStream::Send(*sample);
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
    }
}
} // namespace

namespace Wireless {
void Begin() {
    if (nvs_flash_init() != ESP_OK) {
        ESP_LOGE(Tag, "Could not initialize NVS");
        return;
    }
    BeginBle();
    if (commands && xTaskCreate(Worker, "glove-radio", 4096, nullptr, 4, &worker) != pdPASS)
        ESP_LOGE(Tag, "Could not start wireless worker");
}

bool Active() {
    return bleStreaming || WifiStream::Active();
}

void Publish(const Radio::Frame& frame) {
    latest.Publish(frame);
    if (worker)
        xTaskNotifyGive(worker);
}
} // namespace Wireless
#endif
