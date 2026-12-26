# ESP32-C6 IAS Zone Proximity Switch

An Arduino Zigbee end device exposing an IAS Contact Switch zone at endpoint
10. A proximity sensor's digital output is read on GPIO4: HIGH means an object
is detected and reports the zone open/alarm; LOW reports the zone closed/clear.
The BOOT button factory-resets Zigbee when held for 3 seconds.

## Build with PlatformIO

Install PlatformIO Core, open this folder in a terminal, and run:

```powershell
pio run
```

PlatformIO downloads the pinned pioarduino ESP32 platform and build tools on the
first run. The environment targets the ESP32-C6-DevKitC-1 with 8 MB flash,
Arduino-ESP32 3.3.8, Zigbee end-device mode, and its 8 MB Zigbee OTA partition
layout in `partitions.csv`.

## Sensor wiring

- Connect the sensor's 3.3 V-compatible digital output to GPIO4.
- Connect sensor ground to board ground.
- The input uses a pulldown and expects HIGH while proximity is detected.

The device requests IAS Zone enrollment after joining a network and retries
until the coordinator accepts. It restores saved enrollment after a reboot.
Pair with a coordinator that supports IAS Zone enrollment.

## Power saving

After reporting its current IAS state, the ESP32-C6 enters deep sleep and
wakes on GPIO4 when the sensor output changes level. It restarts Zigbee, rejoins
the saved network, and reports the current state before sleeping again. If it
cannot join, it retries after five minutes; a sensor change also wakes it.
Keep the sensor output at its new level long enough for the device to rejoin
and report it. Short pulses may be missed while the radio and MCU are asleep.

Deep sleep disconnects the device from Zigbee. Coordinators may show it as
offline or age it out while it sleeps; rejoin and IAS reporting behavior should
be verified with the specific coordinator. GPIO4 must be driven by a
3.3 V-compatible output. The BOOT button cannot wake the MCU from deep sleep;
hold it for 3 seconds during the brief awake period after a sensor-triggered
wake to factory-reset Zigbee. USB bridges, LEDs, and board regulators also
consume power and are not disabled by this firmware.

To upload, connect the board and run:

```powershell
pio device list
pio run --target upload --upload-port COMx
pio device monitor --port COMx --baud 115200
```

Replace `COMx` with the port reported for the board. In VS Code, open this
folder as the PlatformIO project; the selected environment is
`esp32-c6-devkitc-1`.

## Pairing

Open permit-joining on the Zigbee coordinator, then pair this device as an IAS
Contact Switch. To factory-reset a sleeping device, first change the sensor
state to wake it, then hold BOOT for at least 3 seconds during the awake
window. Pair again after it resets.
