// Pure ESP-IDF startup. An app-local keys.h is passed through the runtime API;
// it never needs to be on the library component's private include path.
#include <stdint.h>
#include <stdio.h>
#include <nvs_flash.h>

// Arduino-generated keys use PROGMEM; const data already lives in ESP flash.
#ifndef PROGMEM
#define PROGMEM
#endif
#if __has_include("keys.h")
#include "keys.h"
#endif
#include <FirmnginDiscoveryCLI.h>
#include <esp_now.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <unistd.h>
#include <atomic>
#include <string.h>
#include <freertos/task.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>
#include <driver/gpio.h>

namespace
{
std::atomic<bool> connected{false};

void wifi_event(void *, esp_event_base_t base, int32_t id, void *)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START)
        esp_wifi_connect();
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
    {
        connected = false;
        esp_wifi_connect();
    }
    else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        connected = true;
}
}

constexpr size_t frameSize = fng_radio::capacity;

const uint8_t broadcastMac[6] = {255,255,255,255,255,255};
QueueHandle_t inbox;

void receivePacket(const esp_now_recv_info_t *, const uint8_t *data, int len)
{
  if (len <= 0 || len >= (int)frameSize || memchr(data, 0, len)) return;
  char line[frameSize] = {};
  memcpy(line, data, len);
  xQueueSend(inbox, line, 0);
}

void startLink() {
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
  inbox = xQueueCreate(8, frameSize);
  if (!inbox) abort();
  ESP_ERROR_CHECK(esp_now_init());
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, broadcastMac, 6);
  peer.ifidx = WIFI_IF_STA;
  ESP_ERROR_CHECK(esp_now_add_peer(&peer));
  ESP_ERROR_CHECK(esp_now_register_recv_cb(receivePacket));
}

bool readFrame(char *frame) {
  return xQueueReceive(inbox, frame, 0) == pdTRUE;
}

bool sendFrame(const char *frame) {
  return esp_now_send(broadcastMac, (const uint8_t *)frame, strlen(frame)) == ESP_OK;
}

// Keep even a blocking console driver away from the MQTT loop.
static QueueHandle_t inputBytes;
static void readConsole(void *) {
    uint8_t c;
    for (;;) {
        if (read(STDIN_FILENO, &c, 1) == 1) xQueueSend(inputBytes, &c, portMAX_DELAY);
        else vTaskDelay(pdMS_TO_TICKS(20));
    }
}

extern "C" void app_main(void)
{
    // Never erase persistent credentials/rollback state to hide an init failure.
    // Recovery or factory reset is an explicit operator action.
    ESP_ERROR_CHECK(nvs_flash_init());
    static Firmngin device(nullptr, nullptr); // Without runtime keys, load a provisioned flash identity.
#if defined(USE_CA_CERT)
    FirmnginIdentityRecord identity;
    identity.deviceId = DEVICE_ID;
    identity.deviceKey = DEVICE_KEY;
    identity.tlsMode = "ca";
    identity.caCert = CA_CERT;
    identity.clientCert = CLIENT_CERT;
    identity.privateKey = PRIVATE_KEY;
#if defined(HAS_SERVICE_CA_CERT)
    identity.serviceCaCert = SERVICE_CA_CERT;
#else
    identity.serviceCaCert = CA_CERT; // Only suitable when the API shares the broker's CA.
#endif
    identity.brokerAddr = FIRMNGIN_SERVER_ADDR;
    identity.brokerPort = FIRMNGIN_SERVER_PORT;
    identity.apiBaseUrl = FIRMNGIN_API_BASE_URL;
    identity.otaBaseUrl = FIRMNGIN_OTA_BASE_URL;
    if (!device.setIdentity(identity))
    {
        printf("Invalid runtime identity; check CA-mode keys.h\n");
        return;
    }
#endif
#if defined(FIRMNGIN_HAS_OTA_FIRMWARE_PUBLIC_KEY)
    device.setOTAFirmwarePublicKey(OTA_FIRMWARE_PUBLIC_KEY);
#endif

    const char *ssid = "YOUR_WIFI_SSID";
    const char *password = "YOUR_WIFI_PASSWORD";
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, wifi_event, nullptr));
    wifi_config_t wifi = {};
    strncpy(reinterpret_cast<char *>(wifi.sta.ssid), ssid, sizeof(wifi.sta.ssid) - 1);
    strncpy(reinterpret_cast<char *>(wifi.sta.password), password, sizeof(wifi.sta.password) - 1);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi));
    ESP_ERROR_CHECK(esp_wifi_start());

    static FirmnginRadioGateway radio(device);
    static FirmnginDiscoveryCLI cli(device, radio);
    inputBytes = xQueueCreate(128, sizeof(uint8_t));
    if (!inputBytes || xTaskCreate(readConsole, "console_rx", 3072, nullptr, 2, nullptr) != pdPASS) abort();
    startLink();
    constexpr gpio_num_t pairPin = GPIO_NUM_0; // Classic ESP32 BOOT
    ESP_ERROR_CHECK(gpio_set_direction(pairPin, GPIO_MODE_INPUT));
    ESP_ERROR_CHECK(gpio_set_pull_mode(pairPin, GPIO_PULLUP_ONLY));
    fng_radio::PairButton pairButton;
    radio.begin(sendFrame);
    cli.begin();
    bool started = false;
    for (;;) {
        if (pairButton.pressed(gpio_get_level(pairPin) == 0, fng_now_ms())) {
            radio.openPairing();
            printf("Pairing requested for 60 seconds\n");
        }
        uint8_t c;
        for (int i = 0; i < 64 && xQueueReceive(inputBytes, &c, 0) == pdTRUE; ++i) cli.input(c);
        const bool online = connected.load();
        if (online && !started) {
            device.linkUp(true);
            device.begin();
            started = true;
        }
        if (started) {
            device.linkUp(online);
            device.loop();
            radio.loop();
        }
        char frame[frameSize];
        if (readFrame(frame)) cli.receive(frame);
        vTaskDelay(pdMS_TO_TICKS(10) + 1);
    }
}
