# Entity readback

Register a reader before `begin()` using the same key as the command. Dashboard
GPIO commands use the decimal pin number. For `Entity relay(4)`, use `"4"` or
the entity object. Named keys work when the incoming command uses that name.

## ESP-IDF

Use a pin with input and output enabled to read the pad. This active LOW
example starts OFF. Set an appropriate external bias if the relay needs to
remain off during reset.

```cpp
#include <firmngin.h>
#include <driver/gpio.h>

Entity relay(4);
ON_ENTITY(relay, [](EntityCommand &cmd) {
    gpio_set_level(GPIO_NUM_4, cmd.value() == "1" ? 0 : 1);
});

ON_ENTITY_READ(relay, []() {
    return gpio_get_level(GPIO_NUM_4) == 0;
});

void configureRelay()
{
    ESP_ERROR_CHECK(gpio_set_level(GPIO_NUM_4, 1));
    ESP_ERROR_CHECK(gpio_set_direction(GPIO_NUM_4, GPIO_MODE_INPUT_OUTPUT));
}
```

Call `configureRelay()` before starting the device. To register a reader for
one instance, replace the global reader with this call before `device.begin()`.

```cpp
device.onEntityRead("4", []() -> bool {
    return gpio_get_level(GPIO_NUM_4) == 0;
});
```

## Connection direction

Set `device.setSyncOnConnect(false)` before `begin()` to keep the device's
current outputs and report registered readers (the default). This does not
persist outputs through a power cut. The sketch determines boot levels.

Use `device.setSyncOnConnect(true)` to apply the first INIT within five seconds
of requesting it on each MQTT connection. Each numeric output pin with a
matching `ON_ENTITY` or `onEntity` handler runs at most once. A live command
for the same pin takes priority. Inputs and global command handlers are skipped.
Boolean values are normalized to 1 and 0. Only use this with handlers that set
an absolute state. Reconnecting can energize an output.

The dashboard's per-entity setting controls the value in INIT (last report or
configured default). The library switch controls whether to apply that value.
Existing user INIT callbacks still run in both modes. Avoid writing the same
output again in those callbacks. Register a reader to send the actual result
after initialization. The library never treats INIT as a command echo.

## Behavior

- Instance readers override global readers for the same key.
- After a handled command, a manual `pushEntity()` for that key takes priority.
  Otherwise the reader supplies the report. Without a reader, the existing
  command echo applies. Disabling command echo leaves reconnect reports enabled.
- Each connection waits for INIT or five seconds. With local state selected,
  the library groups registered readings in a single `/psb` packet with
  `readback: true`. The first 1.1 seconds are reserved for startup traffic.
  Additional packets are spaced 1.1 seconds apart. An individual reading
  too large for an empty packet is skipped. Keep callbacks short and free
  of side effects because a split or failed local publish can resample them.
- Server restore keeps individual reports. Live commands use `/ps` in either
  mode. Automatic reports never enter the application's offline queue.
- Return a boolean (sent as 1 or 0), number, String or C string. Non-finite
  numbers and null C strings suppress the report. Use a feedback input to
  verify mechanical contact position. The reader never writes a pin.
