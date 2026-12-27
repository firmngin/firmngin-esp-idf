# Gateway discovery over ESP-NOW

Use an ESP32 with ESP-IDF 5.1–5.5 and a second board running the Arduino
`EspNowSubDevice` example. This project is the gateway. Put its dashboard
`keys.h` in `main/`, set the Wi-Fi credentials in `main/main.cpp`, and use the
default UART console at 115200 baud. The node needs its own `keys.h`.

Discovery starts automatically. Type a command or its number followed by Enter.

| Command | Effect |
| --- | --- |
| help | Display the menu |
| 1 or scan | Resume listening for unassigned devices |
| 2 or list | List ESP-NOW discovery IDs heard in the past 90 seconds |
| 3 or bound | Show synchronized assignments and current handshake status |
| 4 or sync | Request a route refresh from Firmngin |
| 5 or stop | Pause discovery while continuing to handle bound devices |
| 6 or clear | Clear only this console's local list |

After connecting, hold BOOT for one second on each board within the same
60-second window. Adjust GPIO 0 for other boards. Use `bound` to check progress.
Wait for `authenticated` before testing the child's Analog Input 1 and
Digital Output 4. A sighting alone never grants access. **Unpair** in the
dashboard removes the assignment. These frames are authenticated cleartext.
The ESP-NOW callback and console task queue input for the main task.
