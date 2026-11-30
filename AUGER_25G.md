# Auger target: 25 grams per revolution (nominal)

Firmware normal and bench now explicitly define an intended portion of **25 g per single auger revolution**:

```cpp
const uint8_t AUGER_TARGET_REVOLUTIONS = 1;
const uint16_t AUGER_NOMINAL_GRAMS_PER_REVOLUTION = 25;
const unsigned long AUGER_ESTIMATED_REVOLUTION_MS = 4000UL;
const unsigned long OPEN_MS = AUGER_TARGET_REVOLUTIONS * AUGER_ESTIMATED_REVOLUTION_MS;
```

The servo is a continuous-rotation 360-degree servo. It **does not have position feedback**. Therefore 4000 ms is only an estimate for a revolution; the program cannot guarantee one physical revolution or 25 grams of dry cat food. The auger pitch, diameter, kibble shape, friction, motor load and power supply all affect output. Without an encoder, the displayed revolution count is a commanded estimate. Without a scale/load cell, measured food output is unknown.

### Serial diagnostics

With `live_cam.py` stopped and Arduino on USB serial, send `AUGER_STATUS\n` to receive:

```text
AUGER_STATUS TARGET_G=25 REVOLUTIONS=1 RUN_MS=4000 CALIBRATED=NO
```

`CALIBRATED=NO` is deliberately honest: this configuration has not been verified on hardware. It does **not** mean that a 25g portion was weighed.

### Hardware calibration

1. Remove the cat and keep the output away from its bowl during initial tests; use a collection cup and digital scale.
2. Verify the auger rotates freely with no food, and that the separate servo 5V supply is adequate.
3. Manually mark the auger shaft and run one controlled cycle to observe if 4000 ms equals a full 360-degree revolution under realistic load. Do not continue if the motor stalls, jams, or heats up.
4. Weigh the kibble actually collected, repeat several trials and average the grams per rotation.
5. Adjust `AUGER_ESTIMATED_REVOLUTION_MS` only after measuring shaft rotation. If one measured rotation dispenses substantially less or more than 25g, **redesign or change the auger geometry**; simply changing the rotation speed cannot guarantee exactly 25g per full turn.
6. For true one-revolution control, add a shaft Hall sensor or encoder. For true 25g delivery, use a load cell such as HX711 and a calibrated stopping algorithm.
7. Do not rely on the displayed seven-segment feed counter as a weight measurement: it counts completed motor cycles.

### Arduino deployment

```bash
cd ~/smart-cat-feeder
git fetch origin
git switch -c feature/auger-25g-nominal-dose --track origin/feature/auger-25g-nominal-dose
arduino-cli compile --fqbn arduino:avr:uno arduino/smart_cat_feeder_servo
arduino-cli upload -p /dev/ttyUSB0 --fqbn arduino:avr:uno arduino/smart_cat_feeder_servo
```

Stop `live_cam.py` before the upload or any separate serial test. The existing auto-FEED interlocks, 60s cooldown (5s bench), LCD, IR, HC-SR04 and feed-cycle counter remain unchanged.
