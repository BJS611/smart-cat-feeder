# Auger calibration: nominal target 25 g per feed cycle

## Geometry estimate supplied for the printed auger

- Outer diameter: 35 mm; shaft: 10 mm; pitch: 20 mm; flight thickness: 2 mm.
- Theoretical cavity volume: ~15.9 cm³ for each shaft revolution.
- Assumed kibble bulk density: 0.40 g/cm³; assumed fill factor: 0.60.
- Estimated dry kibble per physical revolution: 15.9 × 0.40 × 0.60 ≈ **3.8 g**.
- Estimated physical revolutions for 25 g: 25 / 3.8 ≈ **6.6 revolutions**.
- **Initial test setting: 6 estimated revolutions** ≈ 22.9 g theoretical. This prioritizes a conservative first trial; it has NOT been weighed or verified.

Housing bore ~36 mm and outlet geometry, feed stability, pellet shape and stall/slip can significantly change actual dose. The ~5.5 physical helical flights along auger length do not limit how many turns the shaft can make.

## Arduino configuration (normal and 5s bench firmware)

```cpp
const uint8_t AUGER_TARGET_REVOLUTIONS = 6;
const uint16_t AUGER_NOMINAL_TARGET_GRAMS = 25;
const unsigned long AUGER_ESTIMATED_REVOLUTION_MS = 4000UL;
const unsigned long OPEN_MS = AUGER_TARGET_REVOLUTIONS * AUGER_ESTIMATED_REVOLUTION_MS;
```

This runs the continuous-rotation servo for **24,000 ms** followed by the existing 750ms settling period. The standard firmware keeps its 60s cooldown; bench firmware keeps 5s cooldown. Existing safety gating, seven-segment completed-feed counter, LCD, and sensor logic are unchanged. A completed feed *cycle* is not confirmation that 25 g was dispensed.

**IMPORTANT:** This is a timed open-loop servo, not a stepper or encoder. Neither the assumed 4000 ms per actual revolution nor 25 g delivered has been confirmed on hardware. Long runs can stall, heat the motor or jam the auger. Test with supervision, separate regulated servo power and an accessible stop/disconnect.

## Read-only serial status

With Python feeder stopped, send `AUGER_STATUS\n` to the Arduino over its configured USB serial port:

```text
AUGER_STATUS TARGET_G=25 REVOLUTIONS=6 RUN_MS=24000 CALIBRATED=NO
```

`TARGET_G` is a nominal target only, not a measured weight.

## Calibrate with a cup and scale before giving food to the cat

1. Confirm the auger rotates freely while empty, then mark the shaft and use a short test to measure actual rotation time under load. Stop for stalling, binding, abnormal heating or inadequate power.
2. Test the six-revolution timed cycle into a cup, not the animal's bowl, and measure output on a digital scale. Repeat several trials.
3. Establish **actual grams per observed physical revolution**. Calibrate `AUGER_ESTIMATED_REVOLUTION_MS` to actual RPM; do not assume 4 seconds per turn.
4. Determine the target from measured data: `25 / actual grams per turn`; integer timed settings may need smaller time increments or an encoder/stepper to avoid overshoot.
5. For an accurate stop after shaft revolutions, add a shaft Hall sensor/encoder; for accurate 25 g dosing, add an HX711 load cell.

## Flash Arduino Uno

```bash
cd ~/smart-cat-feeder
git fetch origin
git switch feature/auger-25g-nominal-dose || git switch --track origin/feature/auger-25g-nominal-dose
git pull --ff-only
arduino-cli compile --fqbn arduino:avr:uno arduino/smart_cat_feeder_servo
arduino-cli upload -p /dev/ttyUSB0 --fqbn arduino:avr:uno arduino/smart_cat_feeder_servo
```

Stop `live_cam.py` before serial access and uploading. Do not flash until the Arduino hardware is ready and safe to test.
