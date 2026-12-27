# Firmngin ESP-IDF

<p align="center">
  <img src="https://raw.githubusercontent.com/firmngin/firmngin-esp-idf/main/logo.png" alt="Firmngin" width="96">
</p>

IoT library for ESP32 on **pure ESP-IDF**: secure mTLS communication, OTA firmware
updates, image upload, GPS location, payment/verification flows, and gateways that
relay sub devices for the [Firmngin platform](https://firmngin.dev).

Arduino version: [Firmngin-Arduino](https://github.com/firmngin/Firmngin-Arduino).

## Features

- **ESP-IDF 5.1+**, no Arduino core
- **Event-driven API** using `on()` callbacks: raw or typed
- **Typed objects**: `Verifications`, `Payments`, `Dispenses`, `Usages`, `DeviceStates`, `Inits`, `EntityCommand`
- **Vending mode** with SKU dispense callbacks
- **Image Upload** for camera-equipped devices
- **OTA updates** with bootloader rollback
- **Health telemetry** (opt-in, device-scheduled via `setHealthTelemetry()`):
  per-core CPU, internal/PSRAM heap, mounted storage and flash/NVS/reset
  diagnostics, one report per interval on `/d/{id}/dh`; see
  `docs/device-health.md`
- **Secure connection** via mTLS

## Layout

```
firmngin/           IDF component wrapper (CMakeLists.txt, idf_component.yml)
src/                the core: public headers sit next to the implementation
examples/basic/     pure IDF example (WiFi via esp_wifi/esp_netif)
examples/gateway_discovery/  ESP-NOW gateway and UART discovery CLI
examples/keys.h.template
scripts/            IDF purity gate, version sync
test/native/        host unit tests (no ESP_PLATFORM)
```

## Install as a component

```cmake
# project CMakeLists.txt, before project(...) discovers components
list(APPEND EXTRA_COMPONENT_DIRS "<path>/firmngin-esp-idf/firmngin")
```

Then `REQUIRES firmngin` in your own component. The component manifest
(`firmngin/idf_component.yml`) pulls `espressif/esp_websocket_client` and
`joltwallet/littlefs`.

## Example

```sh
cd examples/basic
python -m pip install 'idf-component-manager>=1.5.2,<2'
idf.py set-target esp32
idf.py build
```

or with PlatformIO: `pio run -d examples/basic -e espidf`.

Flash layout matters: the app is about 1.3 MB, so the default single-app partition
table does not fit and OTA needs a second slot. Recommended tables for 4, 8 and
16 MB modules, the `sdkconfig` settings OTA requires, and the measured sizes are in
[docs/flash-partitions.md](docs/flash-partitions.md).

`main/keys.h` is app-local. Select `USE_CA_CERT` and pass its values through
`setIdentity(FirmnginIdentityRecord)` **before** `begin()`; the library copies the
record, and malformed keys are rejected. Without CA-mode keys the example loads a
previously provisioned flash identity. It never erases NVS on an initialization
error; storage recovery or factory reset is an explicit operator action.

When the Firmngin component itself can include a CA-mode `keys.h`, the
constructor without certificate arguments uses that header's MQTT certificates.

New runtime and provisioned identities require `tls=ca` and a broker CA certificate. On upgrade, a legacy flash identity tagged `tls=fingerprint` can use its existing broker CA without re-provisioning. The firmware interprets it as CA mode at load time and preserves the on-disk identity for OTA rollback. A legacy identity with no broker CA still needs a CA-mode provisioning bundle.

Typed `on()` registrations must match their event. For example, use `FngEvent::Payments` with `Payments &`. A mismatch leaves the existing handler unchanged.

Application code activates WiFi with `esp_wifi`/`esp_netif` and reports link state
through `fngin.linkUp(bool)`, which keeps the network seam framework-neutral.
Verified HTTPS is the default; `setInsecure(true)` requires an SDK built with
`CONFIG_ESP_TLS_INSECURE` and `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY`.

## Entity command confirmation

The [basic app](examples/basic/components/device_app/device_app.cpp) simulates
a relay on pin 2. Configure digital output 2 in the dashboard to try it without
wiring hardware. Inside `run_device()`, register both callbacks before starting MQTT.

```cpp
// Simulated digital output 2. No physical GPIO is driven.
static bool relayOn = false;
ON_ENTITY(Entity("2"), [](EntityCommand &cmd) {
    relayOn = cmd.value() == "1";
    printf("Simulated relay 2 is %s\n", relayOn ? "ON" : "OFF");
});
device.onEntityRead("2", []() { return relayOn; });
// Set true to apply the dashboard INIT on each MQTT connection.
device.setSyncOnConnect(false);
device.begin();
```

### Choosing the state on reconnect

Call `setSyncOnConnect()` before `begin()`. The setting applies to the whole
device at startup and on every MQTT reconnect.

| Setting | What happens when the device connects |
| --- | --- |
| `false` (default) | Keep local outputs and report their current readings to the dashboard. After a power cut, the sketch sets the boot levels. |
| `true` | Apply the server's INIT values through registered output handlers, then report the resulting readings. This can turn a relay on. |

With `false`, the library sends registered readings together in one MQTT
batch on reconnect. Larger snapshots split across packets. Individual live
commands still get an immediate report. No manual batch call is needed.

For example, suppose a relay was last reported ON and the sketch starts it OFF.
With `false`, the dashboard receives OFF. With `true`, the relay returns to ON
if **Continue last state after restart** is enabled for that dashboard entity.
Otherwise the server sends its configured default.

Use the same numeric pin for the command and reader. Register a reader with
`ON_ENTITY_READ(relay, callback)` or `device.onEntityRead("2", callback)`.
Without a reader, the library normally echoes the requested value after a
handled command. A manual `pushEntity()` for that key takes priority.
`setReportEntityCommands(false)` disables automatic command reports and
leaves reconnect readings enabled.

Only the first INIT within five seconds of the request can restore outputs.
A newer live command takes priority for its pin. Existing INIT callbacks still
run in both modes, so avoid applying the same output twice. See the
[readback guide](docs/entity-readback.md) for details.

## Compatibility with Arduino

`src/fng_compat.h` is the single framework seam. Text is `FngText`
(`src/fng_text.h`) on every framework: up to 23 characters stay inline, longer
text is allocated, and running out of memory never aborts. `FString` remains as an
alias. Under `ARDUINO` it converts to and from the Arduino `String`.
`scripts/check_idf_purity.sh` fails the build when Arduino-only APIs leak outside
that layer or an `#if defined(ARDUINO)` fence.

Arduino-ESP32 core 3.x stopped bundling `esp_websocket_client`; the port carries a
vendored copy (`src/esp_websocket_client_vendored.*`) that this repository does
**not** contain. Those two files plus `keys.h.template` are the only files that
differ between the two repositories.

## Versioning

One `VERSION` file drives the component manifest and `src/firmngin_version.h`:

```sh
python3 scripts/sync_version.py          # write
python3 scripts/sync_version.py --check  # CI gate
```

The Arduino port releases under the same version number, so a PlatformIO registry
release always maps to a core tag.

## Test

```sh
bash scripts/check_idf_purity.sh
cd test/native && pio test -e native --without-uploading   # 82 cases
```

Verified: IDF 5.1 and 5.3 builds of `examples/basic`, 82 native cases. OTA
end-to-end, provisioning, and audio on real hardware are not yet tested.
