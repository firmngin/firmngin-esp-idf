# Gateway and sub devices

## Pair two ESP32 boards

Create a Gateway and a Sub Device in the same workspace and mode. Install the
gateway’s full `keys.h` on the gateway and the child's own `keys.h` on the child.
Use the Arduino EspNowSubDevice example with EspNowGateway, GatewayDiscovery
or the ESP-IDF gateway_discovery example. Wait for the gateway to connect.
Hold BOOT for one second on each board, one pair at a time. The examples use
active-low GPIO 0 on classic ESP32. Adjust the pin for your board.

Call `radio.openPairing()` and `node.openPairing()` from the application loop
after local user actions. Each opens a 60-second window. A pairing hello
(`+J`) selects a candidate. The gateway requests a server challenge for that
DEVICE_ID on its synchronized session. The child only answers a challenge
(`+Q`) matching its latest hello during pairing. It sends a proof (`+D`) using
HMAC-SHA256 with DEVICE_KEY over `firmngin-bind-v1|<DEVICE_ID>|<challenge>`.
Only an authenticated route snapshot enables the regular radio handshake.
Install the challenge-capable backend before using these examples.
If pairing times out, repeat the button presses. Existing routes reconnect
automatically. To move a child, unpair it in the dashboard first and wait
for its old connection to close.

`FirmnginRadioGateway` handles the route exchange. `FirmnginNode` uses the
child key locally. The gateway receives a key scoped to the gateway UUID and
route revision on a correlated, authenticated route refresh. A new challenge
from each board establishes a session. Session counters reject duplicate or
out-of-order frames. Payloads are readable on the local link.

The node remembers its last authenticated gateway and route revision in NVS.
After a reboot it needs a new handshake. An expired radio session returns it to
discovery after 75 seconds without a signed keepalive response. The gateway
stops authorizing messages when its route is removed or its signed-in cloud
route snapshot is older than 45 seconds. Unpairing does not undo an output
already applied by the child.

## Custom links and simulated devices

A gateway connects devices that cannot reach Firmngin themselves (ESP-NOW, LoRa,
RS485, BLE). In the sketch each one is a `ChildNode` that works like `Firmngin`:

```cpp
#include <WiFi.h>
#include <firmngin.h>

Firmngin fngin(DEVICE_ID, DEVICE_KEY);
ChildNode greenhouse(fngin, "greenhouse-1");  // Existing route ID
Entity temperature(1);
Entity pump(4);

void setup() {
  greenhouse.onEntity(pump, [](ChildCommand &cmd) {
    return sendToGreenhouse(cmd.isOn());      // true only when the child did it
  });

  WiFi.begin("YOUR_SSID", "YOUR_PASSWORD");
  while (WiFi.status() != WL_CONNECTED) delay(500);
  fngin.begin();
}

void loop() {
  fngin.loop();
  if (newReading()) greenhouse.pushEntity(temperature, readGreenhouse());
}
```

The library asks for the assigned children, reports them online and offline,
answers commands and starts over after a reconnect. There is nothing to enable.

## Use an existing route

The simulated ChildNode example needs a dedicated, already bound test route.
Replace `greenhouse-1` with its local ID. New radio routes use DEVICE_ID.
Keep real devices offline when simulating their readings. A local ID alone
cannot create a binding. Add the GPIO entities to the child.

## Entity keys

The dashboard gives an entity with a GPIO Pin that number as its key, and commands
always arrive under it. Use the number, or an `Entity` that names it:

```cpp
greenhouse.onEntity(4, ...);
greenhouse.pushEntity(1, 27.5);
```

A handler for `"pump"` is never called. Text keys work for readings only when an
entity really has that key.

## Readings

```cpp
greenhouse.pushEntity(temperature, 27.53, 1);
greenhouse.pushBatchEntities().add(temperature, 27.5).add(2, 60).send();
```

The platform accepts about 5 messages per second from one gateway, for all
children together, so the library paces them. A batch is one message: prefer it.
The platform refuses a whole batch when one of its keys does not exist.

`pushEntity()` returns `false` when the reading will not be sent, either because the
gateway is not connected yet or because 32 items are already waiting for `loop()`.
Readings are not stored and sent later.

## Commands

Return `true` when the child did it and `false` when it failed. The library then
updates the entity in the dashboard, so there is no need to push it again.

When the answer arrives later, return nothing, keep a copy and answer within 30
seconds:

```cpp
ChildCommand waiting;

greenhouse.onEntity(pump, [](ChildCommand &cmd) {
  waiting = cmd;
  radioSend(cmd.id(), cmd.isOn());
});

void onRadioAck(bool ok) {
  if (ok) waiting.confirm();   // or confirm(value) when the child reports another one
  else waiting.fail();
}
```

Only the first answer counts. A command nobody answers ends as *unconfirmed*.

`onCommand()` receives every key of a child without its own `onEntity()`, and
`fngin.onChildCommand()` the commands of children without either.

## Online and offline

A child is online once it was heard: any push, `confirm()` or `seen()`. It goes
offline after 3 minutes of silence. A child that sleeps longer needs a longer limit:

```cpp
greenhouse.setOfflineAfter(20 * 60 * 1000);
```

A child that only receives commands never speaks first, and the platform sends no
commands to a child that is offline. Let the library ask it, once a minute:

```cpp
greenhouse.onProbe([] { return pingGreenhouse(); });
```

The probe runs inside `fngin.loop()`, so keep it short. `isBound()` and `isOnline()`
tell the current state.

## ESP-NOW and children known only at runtime

`fngin.child(id)` addresses a child without declaring it. Pushing is safe from
another task, so it can be called straight from a radio callback (not from an ISR):

```cpp
struct Packet { char id[24]; float temperature; };

void onReceive(const esp_now_recv_info_t *, const uint8_t *data, int length) {
  if (length != sizeof(Packet)) return;
  Packet packet;
  memcpy(&packet, data, sizeof(packet));
  packet.id[sizeof(packet.id) - 1] = '\0';
  fngin.child(packet.id).pushEntity(1, packet.temperature);
}
```

Ids that are not bound to this gateway are ignored. Register callbacks (`onEntity`,
`onProbe`, ...) in `setup()`; they always run in `fngin.loop()`.

ESP-NOW must use the channel of the WiFi network the gateway is connected to.

## Troubleshooting

| What you see | Check |
| --- | --- |
| `Child "x" is not bound to this gateway` in Serial | Gateway and Local device ID of the child, spelling included; same workspace and environment |
| The child stays offline | It was not heard yet. Push, call `seen()`, or add `onProbe()` |
| Online, but a value never changes | The key does not exist for this child, or one key in the batch does not |
| `got a command for "4" but the sketch has no onEntity(4, ...)` | Register it with the GPIO Pin number |
| Command ends as unconfirmed | Nothing called `confirm()` or `fail()` within 30 seconds |
| `pushEntity()` returns `false` | Not connected yet, or `fngin.loop()` runs too rarely |

`fngin.setDebug(true)` also prints online/offline changes and unknown ids. The
dashboard lists every message of a child under **Transmissions**.

## Protocol reference (contract v1)

The rest describes the wire contract and the lower level API that `ChildNode` is
built on. Apps that track presence themselves can use that API directly:
`enableGateway()`, `onGatewayRoutes()`, `publishChild()`, `reportChildStatus()`,
`onChildCommand()` with a `GatewayChildCommand`, and `reportChildCommandResult()`.
Do not mix both levels for the same child.

`ChildNode` announces a child after its first contact in a session, renews the
report every 60 seconds and waits 1.5 seconds before the first reading, because the
platform rejects a reading that overtakes the status it depends on. A confirmed
command sends `sensor_confirmed` followed by the applied value as telemetry, since
the acknowledgment itself never changes a reported value.

Platform MQTT uses clean sessions and QoS 1. The broker discards offline
deliveries across reconnects for all platform topics, including payment events.
Reconcile active service state from init and deduplicate transaction IDs.
The separate user MQTT client retains its own session policy. The firmware
drops retained, previous-session and queued messages aged 15 seconds or more
on gateway, entity command and init topics.

The ESP-IDF core owns `firmngin_gateway.cpp` and `firmngin_gateway.h`; the Arduino port mirrors those same sources. Enable the feature before `begin()` using `enableGateway()`.

Register `onGatewayRoutes` to inspect the current assignments, probe each sensor through the application's local transport, and call `reportChildStatus(id, online)`. Probe each child on every route refresh (normally once a minute). Online status expires after three minutes without a fresh report. Never report online from a cached reading. Every reconnect clears readiness and requests fresh routes. Unsynchronized or lost route requests retry every 5 seconds, and synchronized routes refresh every 60 seconds. Route requests carry their own message ID and observation time. Each child needs a fresh online report before commands or telemetry are accepted. An explicit `syncGatewayRoutes()` requests a new snapshot; applying a changed snapshot clears readiness only for changed routes and triggers local probing again. Unchanged routes preserve readiness and valid in-flight commands. Valid in-flight commands survive a refresh of the same route, while changed routes and reconnect discard them.

Use `publishChild(localId, entitiesJson, sensorAt)` for an entity map and `onChildCommand` for local commands. Callback and relay APIs belong to the main loop task. They are separate from the gateway's own entity APIs. `reportChildCommandResult` accepts `sensor_confirmed`, `failed`, `expired`, or `unconfirmed`; gateway receipt is acknowledged automatically and never updates sensor reported values. Only report sensor confirmation when the local protocol provides it.

Relay sends require an active connection, a synchronized clock within 30 seconds of platform UTC and assigned route. Gateway publishes and subscriptions use QoS 1. Publishes are non-retained and bypass the library offline queue, but ESP-MQTT can retry in-flight packets. Broker acceptance does not establish cloud persistence or sensor execution. Deploy the backend first. On reconnect the initial snapshot must echo the latest routes request message ID as `request_id`. Unsolicited route updates are accepted only for the established session. No command execution occurs before route/status readiness. Expired, stale-route and remembered duplicate commands are rejected. Pending commands without sensor confirmation become unconfirmed at expiry.

The in-memory duplicate cache is bounded (256 IDs), pending commands are bounded (64), and routes are bounded (512) and the route snapshot is bounded to 64 KiB; allocation failure leaves the gateway unsynchronized. Entries stay until command expiry; a full cache rejects new commands rather than evicting live deduplication entries. Duplicate knowledge is lost after reboot. Exactly-once sensor execution requires the sensor protocol to persist command deduplication and acknowledgements. E2EE authenticates the gateway transport, not the local sensor.

`examples/Connectivity/GatewayRelayExample` in the Arduino port simulates sensors; local communication adapters remain application-owned. The same methods work in a pure ESP-IDF app using the existing `linkUp()` and `loop()` integration.

The route snapshot carries `gateway_session`, bound to the current cloud MQTT
connection. The core echoes it in child telemetry, status and ACK envelopes and
accepts commands only for that session. Reconnect clears it; a new session drops
previous child readiness and pending commands. Periodic snapshots from the same
session retain unchanged routes. This prevents a delayed old status packet from
marking a child online after reconnect. Deploy the matching backend contract and
gateway firmware together; Standard devices keep their existing protocol.

Opaque platform commands use their original suffix as `GatewayChildCommand.key` (for example `app/cmd`); `valueJson` is JSON encoding of the original payload string. JSON-decode it once to recover the exact original UTF-8 payload before the application forwards it over its own local protocol. Numeric GPIO commands use a numeric-string key. The library does not invent sensor framing or claim sensor authentication.

The lower level gateway API, including result reporting, must run on the application loop task. `ChildNode` and `ChildCommand` queue their work for it instead. MQTT callbacks are first queued by the MQTT event task and then delivered by `Firmngin::loop()`. An adapter with its own task/ISR must marshal its results to that loop; the gateway maps and callbacks are not thread-safe. The two connection readiness flags are atomic, but this does not make the lower level relay API thread-safe.

Security scope: Use verified mutual TLS and no payload decryptor for the current JSON gateway backend. A configured payload key selects the legacy encrypted protocol and requires a matching backend. Invalid keys cannot fall back to JSON. A backend route mutation can invalidate a command already in transit; fresh configuration and command expiry bound local acceptance, while the backend rejects stale-route messages. Preventing an already delivered physical operation requires local sensor protocol support. Neither the memory deduplicator nor route checks promise exactly-once execution across reboot.
