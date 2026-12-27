# Flash layout: firmware and OTA

The core links mbedTLS (mTLS client and the server handshake), MQTT,
`esp_http_client`, the WebSocket stream, LittleFS and `esp_ota_ops` into every app.
Nothing in `src/` has a compile-time switch to drop the features a given firmware
does not use, so the app image is large before the application adds anything.

This page gives the partition tables that keep two OTA slots, a filesystem and a
core dump on 4, 8 and 16 MB modules, plus the `sdkconfig` settings OTA depends on.

## Firmware size

Measured with the Arduino port of the same `src/` tree on ESP32-C3 (Arduino core
3.3.12), which is a good upper bound: a pure IDF build of the same code omits the
Arduino core and `Print`/`String` shims.

| Build | bytes |
| --- | --- |
| WiFi only | 932,501 |
| Firmngin app (entities, mTLS, health) | 1,325,951 |

The library costs about **390 KB** over a WiFi-only app: ~110 KB of its own
sources, ~100 KB of extra TLS (including `ssl_tls12_server` and the ciphersuite
table), ~50 KB of MQTT/HTTP/WebSocket, ~30 KB of `printf`/`scanf` variants and
~15 KB of I2S/RMT. Certificates in `keys.h` add about 7 KB — not the problem.

Measure your own app after changing it:

```sh
idf.py size          # total
idf.py size-components   # per component
```

Plan for **1.3 MB app** on a fresh project and re-check with `idf.py size` before
committing a partition table.

## Recommended partitions

All layouts have no gaps and end exactly at the module size. `spiffs` is the label
`fng_fs.h` mounts with LittleFS (`FNG_FS_PARTITION_LABEL`), so the name matters even
though the filesystem is LittleFS, not SPIFFS. `coredump` is optional but is the
only way to get a panic dump out of a device in the field.

### 4 MB — `examples/basic/partitions.csv`

| Partition | Offset | Size | Purpose |
| --- | --- | --- | --- |
| `nvs` | `0x9000` | 20 KB | provisioning, WiFi, OTA rollback state |
| `otadata` | `0xE000` | 8 KB | which app slot boots |
| `ota_0` | `0x10000` | 1,792 KB | app slot A |
| `ota_1` | `0x1D0000` | 1,792 KB | app slot B (OTA target) |
| `spiffs` | `0x390000` | 384 KB | LittleFS, mounted at `/littlefs` |
| `coredump` | `0x3F0000` | 64 KB | panic dumps |

```csv
# Name,   Type, SubType, Offset,   Size,     Flags
nvs,      data, nvs,     0x9000,   0x5000,
otadata,  data, ota,     0xE000,   0x2000,
app0,     app,  ota_0,   0x10000,  0x1C0000,
app1,     app,  ota_1,   0x1D0000, 0x1C0000,
spiffs,   data, spiffs,  0x390000, 0x60000,
coredump, data, coredump,0x3F0000, 0x10000,
```

The example in this repository ships a 4 MB table with more filesystem and no core
dump: `ota_0`/`ota_1` at `0x180000` (1.5 MB) each and `spiffs` at `0xF0000`
(960 KB). Both are valid; pick one and keep it. Whatever table you use, the app
must never exceed the slot size — 1.3 MB firmware at 1,792 KB per slot leaves
about 490 KB of headroom for growth.

### 8 MB and 16 MB

| Flash | App slot | Filesystem | 1.3 MB firmware |
| --- | --- | --- | --- |
| 4 MB | 1,792 KB × 2 | 384 KB | 72 % |
| 8 MB | 3,072 KB × 2 | 1,920 KB | 42 % |
| 16 MB | 4,096 KB × 2 | 8,064 KB | 32 % |

```csv
# 8 MB
# Name,   Type, SubType, Offset,   Size,     Flags
nvs,      data, nvs,     0x9000,   0x5000,
otadata,  data, ota,     0xE000,   0x2000,
app0,     app,  ota_0,   0x10000,  0x300000,
app1,     app,  ota_1,   0x310000, 0x300000,
spiffs,   data, spiffs,  0x610000, 0x1E0000,
coredump, data, coredump,0x7F0000, 0x10000,
```

```csv
# 16 MB
# Name,   Type, SubType, Offset,   Size,     Flags
nvs,      data, nvs,     0x9000,   0x5000,
otadata,  data, ota,     0xE000,   0x2000,
app0,     app,  ota_0,   0x10000,  0x400000,
app1,     app,  ota_1,   0x410000, 0x400000,
spiffs,   data, spiffs,  0x810000, 0x7E0000,
coredump, data, coredump,0xFF0000, 0x10000,
```

## sdkconfig

These are the settings the example ships (`examples/basic/sdkconfig.defaults`) and
the ones OTA needs. They belong in `sdkconfig.defaults`, not in a checked-in
`sdkconfig`.

```ini
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
```

| Setting | Why |
| --- | --- |
| `CONFIG_ESPTOOLPY_FLASHSIZE_*` | must equal the physical flash size, or the app refuses to boot (see below) |
| `CONFIG_PARTITION_TABLE_CUSTOM` | use the table from this page instead of `partitions_singleapp.csv` |
| `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` | bootloader reverts an image that never confirms itself; without it `esp_ota_set_boot_partition()` has no way back |
| `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY` | leave **off**; `setInsecure(true)` is refused without it, and verified HTTPS needs a CA instead |

## Flash size must match the chip

A binary built for 8 MB flashed onto a 4 MB module does not boot:

```
E (236) spi_flash: Detected size(4096k) smaller than the size in the binary image header(8192k). Probe failed.
assert failed: __esp_system_init_fn_init_flash startup_funcs.c:118 (flash_ret == ESP_OK)
```

The panic is inside `init_flash`, before the app's entry point, and it reboots in a
loop. The `esp_core_dump_flash: Core dump flash config is corrupted!` lines that
follow are a symptom of the early panic, not the cause.

`idf.py menuconfig → Serial flasher config → Flash size`, or the
`CONFIG_ESPTOOLPY_FLASHSIZE_*` line above, must match the module. Byte 3 of a built
image carries the value in the header:

```sh
python3 -c "d=open('build/firmngin-example-basic.bin','rb').read(4);print({0x2:'4MB',0x3:'8MB'}[d[3]>>4])"
```

## OTA requirements

The partition table is one of several conditions. `performOTA()` is refused unless
all of the following hold:

| Condition | Failure message |
| --- | --- |
| a second app slot exists | `Firmware size or partition is invalid` |
| OTA base URL is `https://` | `OTA requires HTTPS` |
| a service CA is configured | `Service CA certificate is not configured` |
| `setOTAFirmwarePublicKey()` was called with a valid PEM | `OTA publisher verification key is missing or invalid` |
| `begin()` succeeded | `Call begin() successfully before starting OTA` |
| no boot confirmation pending | `Previous OTA boot confirmation is still pending` |
| manifest `target_model` matches | *(silently no update: status stays `uptodate`)* |

The trust store holds up to 4 OTA publisher keys: the default key from
`setOTAFirmwarePublicKey()` (key id `FIRMNGIN_OTA_KEY_ID`, default `default`) takes
one slot, and `setOtaTrustedKeys()` registers up to 3 extra `keyId` + PEM pairs. A
manifest whose `key_id` is not trusted is rejected with `OTA_MANIFEST_KEY_UNKNOWN`.
A provisioned `keys.h` defines `FIRMNGIN_OTA_KEY_ID` when the active signing key is not
`default`; include it before `firmngin.h` so `setOTAFirmwarePublicKey()` picks it up, or
pass the id as its second argument.
For key rotation, ship a signed firmware that adds the new key while keeping the old
one, and keep both trusted until the fleet has migrated.

`setFirmwareInfo(version, targetBoard, targetModel)` — the third argument is the
manifest query key. Building for `esp32c3` while the device reports a different
model means the backend never offers a firmware, and no error is reported.

Boot confirmation: with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` a freshly installed
app boots in `PENDING_VERIFY`; any reset before it is confirmed makes the bootloader
revert to the previous image on the next boot. `OTA_ROLLBACK_MAX_BOOTS` only counts
reporting attempts (`boot_failed`); it is not a 3-boot revert threshold. An installed
app is marked valid after 60 s of uptime (`OTA_ROLLBACK_BOOT_OK_MS`) once identity and
network are ready **and** the authenticated platform MQTT session to the Firmngin
server was established at least once during this boot. The session latch is set once
the platform MQTT session is up (broker accepted the device credentials and the
device issued its subscriptions and online LWT); it is latched for the boot, so a
later brief disconnect does not block confirmation. An image that never reaches the server is not
confirmed and is reverted at the 10-minute deadline.

Applications can gate confirmation on their own health flag with
`setOtaHealthCheck(callback, ctx)`: after the grace period the callback is asked at
most once a second, and the image is marked valid only when it returns true; false
keeps it pending. Leaving it unset keeps the default 60 s-uptime confirmation. The
server-session requirement still applies and the health check is honoured on top of
it.

A pending image still unconfirmed after 10 minutes
(`FIRMNGIN_OTA_CONFIRM_TIMEOUT_MS`, default `600000UL`, overridable at build time) is
reverted with `esp_ota_mark_app_invalid_rollback_and_reboot()` when
`esp_ota_check_rollback_is_possible()` is true; otherwise the app keeps running and
reports the timeout. The deadline is driven by an `esp_timer` watchdog armed at boot
(independent of `loop()`), so it also fires when setup blocks forever. Non-pending
images are never reverted.

Arduino builds: the library defines a strong `verifyRollbackLater()` returning true
for ESP32 with `CONFIG_APP_ROLLBACK_ENABLE`, so the Arduino core no longer marks a
pending image valid before `setup()`. Define `FIRMNGIN_NO_VERIFY_ROLLBACK_LATER` to opt
out. Because the hook defers verification for every pending image, images installed by
ArduinoOTA/`Update.h` (no NVS pending state) are also confirmed by the library under
the same rules (including the server-session requirement and health check).

## Checking a device

```cpp
const esp_partition_t *running = esp_ota_get_running_partition();
const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
ESP_LOGI(TAG, "running=%s @0x%" PRIx32 ", next=%s size=%" PRIu32,
         running->label, running->address,
         next ? next->label : "(none)", next ? next->size : 0);

size_t total = 0, used = 0;
if (esp_littlefs_info("spiffs", &total, &used) == ESP_OK)
    ESP_LOGI(TAG, "littlefs %u/%u bytes", (unsigned)used, (unsigned)total);
```

`setHealthTelemetry(true)` reports flash size, OTA slot size, NVS usage and
filesystem usage to the dashboard — the fastest way to confirm a provisioned device
has somewhere to install an update. See [device-health.md](device-health.md).

## See also

- [device-health.md](device-health.md) — storage and flash metrics in the telemetry report
- `examples/basic/partitions.csv` — the table the example flashes
- The Arduino port mirrors these numbers and adds IDE/PlatformIO specifics in its
  own `docs/flash-partitions.md`.
