# Device health (firmware side)

Status: firmware wired to the agreed device-owned contract, **nothing executed**
(project policy: the agent never builds, flashes, tests or deploys). The rules that
decide *when* a report is due and *what* it looks like are host-tested; the collector
and the MQTT path are static implementation only.

The core owns `firmngin_health.h` / `firmngin_health.cpp` (portable schedule, batch
shape and wire encoding) and `firmngin_health_idf.cpp` (the ESP-IDF collector). The
Arduino port mirrors the same sources; nothing here uses an Arduino API.

## Wire contract

The device identity and E2EE framing are the existing ones: the topic is
`/d/{device_secret_id}/dh` (up only), every payload rides the existing authenticated
MQTT transport, and the device id lives in the topic — never in the payload.

| Direction | Topic | Payload | QoS / retain |
| --- | --- | --- | --- |
| device → server | `/d/{id}/dh` | `{"t":"r","ts":1730000000123,"iv":300000,"m":{…}}` | 1 / no |

- **Report (`t":"r"`)** is one message per sample. `ts` is epoch milliseconds and is
  **omitted** while the clock is not synchronised (the server then stamps its receive
  time). `iv` is the interval in milliseconds this device reports under — device-owned
  metadata, so a consumer can tell two cadences or two firmware builds apart. `m`
  carries only the metrics this device can measure; a report with an empty `m` is
  still a valid "alive" heartbeat.
- **No config downlink, no ack.** `/c/{id}/dh` was removed together with the
  server-owned schedule: the firmware decides whether it reports and how often, and
  the server only consumes what arrives.

## Behaviour

Health reporting is **off** by default. Only the firmware turns it on, and nothing on
the server can change or confirm that setting.

```cpp
Firmngin device(DEVICE_ID, DEVICE_KEY);

// … WiFi/Ethernet up, device.linkUp(true) …
device.setHealthTelemetry(true, 1000); // Send one batch per second when connected.
device.begin();
```

- `setHealthTelemetry(bool enabled, uint32_t intervalMs = 300000)` returns `false`
  only when enabling with an interval outside `1000` … `86400000` ms; nothing changes
  in that case. An out-of-range interval is refused, never clamped.
- Call `setHealthTelemetry(false)` to stop reporting. No interval is required.
  Calling `setHealthTelemetry(true)` later uses the default five-minute interval.
- Turning it on sends the first report at once. So does every reconnect. After that:
  one report per interval.
- **No persistence.** The setting lives in RAM because it is the firmware's own:
  nothing is written to NVS, and nothing is restored from the NVS record an earlier
  (server-driven) build may have left behind. A device that boots without the call
  reports nothing.
- **No backfill, no queue.** A report describes the moment it was taken: nothing is
  collected while the link is down, and the report path bypasses the offline queue
  (`publishPayload(..., queueable=false)`), so a reconnect never replays stale
  samples over fresher entity updates.
- A repeated identical call changes nothing (no schedule reset). Changing the
  interval while enabled keeps the current window: the new value applies from the
  last send, and it never produces a second immediate report.
- The schedule compares the platform millisecond clock with unsigned 32-bit
  arithmetic, so it survives the ~49-day wrap.

## What a report carries

One report is the complete set of metrics this device supports. Every optional group
has a `*Known` flag; `false` means "unsupported here" and the group is **omitted**,
never sent as zero — a device without PSRAM never reports 0 bytes free.

| Wire key | Source | Availability |
| --- | --- | --- |
| `core_total` | `CONFIG_FREERTOS_NUMBER_OF_CORES` | always |
| `cpu` | FreeRTOS run-time stats (idle task per core) | only with the gate below |
| `hi` | `heap_caps_*` with `MALLOC_CAP_INTERNAL` | always (`total`/`free`/`largest`/`min`) |
| `he` | `heap_caps_*` with `MALLOC_CAP_SPIRAM` | only when the pool total is > 0 (PSRAM) |
| `fs[]` | LittleFS + FAT probes, then the app's storage source | see below |
| `flash` | `esp_flash_get_size` | when the call succeeds |
| `ota_capacity` | running partition size (`esp_ota_get_running_partition`) | when a partition is found |
| `nvs_total`, `nvs_used` | `nvs_get_stats` entry counts × 32 bytes | when the call succeeds |
| `reset` | `esp_reset_reason()` mapped to a short string | when the reason is known |

Per-core usage comes from FreeRTOS run-time statistics — the idle task's accounted
run time per core over the sample window. That is the only first-party source, and it
is reported only where it cannot lie:

- The per-core idle task API requires ESP-IDF 5.2 or newer with the ESP-IDF
  FreeRTOS kernel. Builds using the experimental `CONFIG_FREERTOS_SMP` kernel
  still report `core_total`.
- The FreeRTOS trace facility and `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS` must
  be enabled.
- The kernel must count time with the ESP timer
  (`CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER`). The CPU clock counter is
  excluded: its wrap period depends on the core frequency.
- The window between two reports must stay under an hour, well inside the ~71 minute
  wrap of that 32-bit microsecond counter. With a longer interval the group is
  omitted instead of reported wrong.
- The first report after boot only records the baseline; usage arrives with the
  following one.

An idle-hook call counter is deliberately not used: the hook runs once per interrupt,
not once per tick, so a percentage built from it understates usage.

### Storage volumes

`fs[]` reports `{"id":…, "total":…, "free":…}`. The id is the volume identity: it must
be 1–16 characters of `[a-z0-9_-]` (the id is folded to lower case, an unusable one is
skipped instead of rewritten — a renamed volume is a new entity with no history).
A volume with total 0, or a used count larger than total, is corrected or dropped
rather than published as a figure.

Measured without the app's help, never mounting or formatting anything:

| Volume | Probe | Note |
| --- | --- | --- |
| LittleFS on the library's partition (`spiffs`) | `esp_littlefs_info` | only while mounted |
| `/sd`, `/sdcard`, `/ffat` | `esp_vfs_fat_info` | IDF ≥ 5.0 only |

Wiring an extra volume at a custom mount point (the only thing the app has to do):

```cpp
device.setHealthStorageSource([](FirmnginHealthStorage *out, uint8_t capacity) {
    if (capacity < 1) return 0;
    uint64_t total = 0, free_space = 0;
    if (esp_vfs_fat_info("/data", &total, &free_space) != ESP_OK) return 0;
    snprintf(out[0].label, sizeof(out[0].label), "%s", "data");
    out[0].totalBytes = total;
    out[0].usedBytes = total - free_space;
    return 1;
});

device.begin();
```

The source runs on the application loop task, from `Firmngin::loop()`, only while
health is enabled and connected. Like every other callback in this library it is not
safe to call the public API from another task.

## Limits (by design)

- **`ota_used` is not reported.** ESP-IDF exposes the running image length only
  through `esp_image_verify`, which reads and hashes the whole partition on every
  report. `ota_capacity` (slot size) is cheap and exact, so only that is sent.
- **`nvs_*` are byte counts derived from entry counts** (`total_entries`,
  `free_entries`, 32 bytes per entry). The entry size is an NVS implementation
  constant, not a public API; it is unchanged across IDF 4.x/5.x.
- **FAT/SD is measured on IDF 5.0+.** Arduino-ESP32 2.x (IDF 4.4) has no
  `esp_vfs_fat_info`; there an SD card is reported only through the storage source.
  The probe list is fixed (`/sd`, `/sdcard`, `/ffat`): VFS cannot enumerate mount
  points, so a custom base path needs the storage source.
- **Filesystem probing costs a FAT walk** on the first call after mount (tens of ms
  on a large card); later calls reuse the driver's cached figures. It only happens
  while enabled, once per interval, on the loop task — never from a timer or an ISR.
  At the 1 s floor that is one probe per second, so pick the cadence with that in mind.
- **A report is capped at `FNG_HEALTH_REPORT_MAX` (1 KiB).** Groups that would
  overflow the buffer are dropped whole, so the payload is always valid JSON;
  a batch from a real ESP32 (heap, PSRAM, three volumes, flash/NVS/reset) is well
  under half of it.
- **No history, no backfill.** Metrics the server stores come from what this device
  sent; a device that was offline reports nothing for that window.
- **The reset reason string is limited to the portable subset** (`poweron`,
  `sw_reset`, `panic`, `int_wdt`, `task_wdt`, `wdt`, `deep_sleep`, `brownout`,
  `external`, `sdio`). Newer IDF reasons map to "unknown", so the field is omitted
  instead of inventing a label.

## Verification state

`test/native/test/test_firmngin_health` covers the schedule (bounds, enable/disable,
reconnect, interval changes, the 32-bit rollover) and the wire encoding (contract
keys, `iv`, omitted optional groups, omitted `ts`, volume id folding, `free`
derivation, buffer exhaustion). The collector and the MQTT wiring are static
implementation only: no build, no device run, no backend interoperability test was
performed.
