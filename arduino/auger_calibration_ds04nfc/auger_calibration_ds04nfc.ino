#include <Servo.h>

// Auger calibration sketch - DS04-NFC 360 deg continuous-rotation servo.
// CALIBRATION ONLY. Not a feeder: no YOLO, no cooldown, no FEED command.
// Upload this sketch, measure grams per revolution / per second, write the
// results down, then upload the normal feeder sketch again.
//
// Wiring is the same as the feeder: signal D9, servo power from an external
// 5-6 V supply, servo GND tied to Arduino GND. D2 push button (to GND) is an
// immediate STOP in this sketch.
//
// Serial 115200 baud, one command per line:
//   PING              -> PONG
//   STATUS            -> current settings and state
//   STOP              -> stop now (writes STOP_US, then detaches if DETACH 1)
//   US <1000-2000>    -> hold a raw pulse width until STOP (to find stop point)
//   SETSTOP <us>      -> neutral pulse where the auger does not move
//   SETRUN <us>       -> pulse used for dispensing (fixes speed & direction)
//   SETMSREV <ms>     -> measured milliseconds per auger revolution
//   RUNMS <ms>        -> run at RUN_US for <ms>, then stop
//   SPIN <n>          -> run n revolutions = n * MS_PER_REV, then stop
//   UNJAM <ms>        -> run in reverse (mirror of RUN_US) for <ms>, then stop
//   DETACH <0|1>      -> 1 = detach servo while stopped (guaranteed no creep)
//
// Every run prints "RUN_START us=<us> ms=<ms>" and "RUN_DONE ms=<actual>",
// so the Pi script can log the exact time the motor was driven.

const uint8_t SERVO_PIN = 9;
const uint8_t STOP_BUTTON_PIN = 2;          // Momentary NO button: D2 <-> GND
const uint8_t LED_YELLOW_PIN = 5;           // ON while the auger is driven

const uint16_t PULSE_MIN_US = 1000;
const uint16_t PULSE_MAX_US = 2000;
const unsigned long MAX_RUN_MS = 15000UL;   // Safety limit for one run
const uint8_t MAX_SPIN_REVS = 20;

// Defaults; change at runtime with SETSTOP / SETRUN / SETMSREV.
uint16_t stopUs = 1500;     // DS04-NFC neutral is close to 1500 us
uint16_t runUs = 1300;      // Medium speed, one direction
uint16_t msPerRev = 0;      // 0 = not measured yet, SPIN refuses
bool detachWhenStopped = true;

Servo auger;

enum RunState : uint8_t { STOPPED, RUNNING, HOLDING };
RunState state = STOPPED;
unsigned long runStartedAt = 0;
unsigned long runDurationMs = 0;
uint16_t activeUs = 0;

char lineBuffer[32];
uint8_t lineLength = 0;

bool lastButtonRaw = HIGH;
bool stableButton = HIGH;
unsigned long lastButtonChangeAt = 0;
const unsigned long BUTTON_DEBOUNCE_MS = 35UL;

void driveServo(uint16_t us) {
  if (!auger.attached()) auger.attach(SERVO_PIN, PULSE_MIN_US, PULSE_MAX_US);
  auger.writeMicroseconds(us);
}

void stopServo(const __FlashStringHelper *reason) {
  const bool wasRunning = (state == RUNNING);
  const unsigned long actual = millis() - runStartedAt;
  driveServo(stopUs);
  if (detachWhenStopped) {
    delay(20); // Let at least one neutral pulse go out before detaching
    auger.detach();
  }
  state = STOPPED;
  digitalWrite(LED_YELLOW_PIN, LOW);
  if (wasRunning) {
    Serial.print(F("RUN_DONE ms="));
    Serial.print(actual);
    Serial.print(F(" reason="));
    Serial.println(reason);
  } else {
    Serial.print(F("STOPPED reason="));
    Serial.println(reason);
  }
}

void startTimedRun(uint16_t us, unsigned long ms) {
  if (ms == 0 || ms > MAX_RUN_MS) {
    Serial.print(F("ERR RANGE ms=1.."));
    Serial.println(MAX_RUN_MS);
    return;
  }
  if (state != STOPPED) {
    Serial.println(F("ERR BUSY"));
    return;
  }
  activeUs = us;
  runDurationMs = ms;
  runStartedAt = millis();
  state = RUNNING;
  digitalWrite(LED_YELLOW_PIN, HIGH);
  driveServo(us);
  Serial.print(F("RUN_START us="));
  Serial.print(us);
  Serial.print(F(" ms="));
  Serial.println(ms);
}

bool parsePulse(const char *arg, uint16_t *out) {
  const long v = atol(arg);
  if (v < PULSE_MIN_US || v > PULSE_MAX_US) {
    Serial.print(F("ERR RANGE us="));
    Serial.print(PULSE_MIN_US);
    Serial.print(F(".."));
    Serial.println(PULSE_MAX_US);
    return false;
  }
  *out = (uint16_t)v;
  return true;
}

void printStatus() {
  Serial.print(F("STATUS state="));
  if (state == RUNNING) Serial.print(F("RUNNING"));
  else if (state == HOLDING) Serial.print(F("HOLDING"));
  else Serial.print(F("STOPPED"));
  Serial.print(F(" stop_us="));
  Serial.print(stopUs);
  Serial.print(F(" run_us="));
  Serial.print(runUs);
  Serial.print(F(" ms_per_rev="));
  Serial.print(msPerRev);
  Serial.print(F(" detach="));
  Serial.println(detachWhenStopped ? 1 : 0);
}

void handleCommand(char *line) {
  char *cmd = strtok(line, " ");
  char *arg = strtok(nullptr, " ");
  if (cmd == nullptr) return;

  if (strcmp(cmd, "PING") == 0) { Serial.println(F("PONG")); return; }
  if (strcmp(cmd, "STATUS") == 0) { printStatus(); return; }
  if (strcmp(cmd, "STOP") == 0) { stopServo(F("COMMAND")); return; }

  if (arg == nullptr) {
    Serial.println(F("ERR MISSING_ARG"));
    return;
  }

  if (strcmp(cmd, "US") == 0) {
    uint16_t us;
    if (!parsePulse(arg, &us)) return;
    if (state == RUNNING) { Serial.println(F("ERR BUSY")); return; }
    activeUs = us;
    state = HOLDING;
    digitalWrite(LED_YELLOW_PIN, us == stopUs ? LOW : HIGH);
    driveServo(us);
    Serial.print(F("HOLD us="));
    Serial.println(us);
    return;
  }
  if (strcmp(cmd, "SETSTOP") == 0) {
    if (parsePulse(arg, &stopUs)) {
      Serial.print(F("OK stop_us="));
      Serial.println(stopUs);
    }
    return;
  }
  if (strcmp(cmd, "SETRUN") == 0) {
    if (parsePulse(arg, &runUs)) {
      Serial.print(F("OK run_us="));
      Serial.println(runUs);
    }
    return;
  }
  if (strcmp(cmd, "SETMSREV") == 0) {
    const long v = atol(arg);
    if (v < 100 || v > 10000) { Serial.println(F("ERR RANGE ms=100..10000")); return; }
    msPerRev = (uint16_t)v;
    Serial.print(F("OK ms_per_rev="));
    Serial.println(msPerRev);
    return;
  }
  if (strcmp(cmd, "DETACH") == 0) {
    detachWhenStopped = atoi(arg) != 0;
    Serial.print(F("OK detach="));
    Serial.println(detachWhenStopped ? 1 : 0);
    return;
  }
  if (strcmp(cmd, "RUNMS") == 0) {
    startTimedRun(runUs, (unsigned long)atol(arg));
    return;
  }
  if (strcmp(cmd, "UNJAM") == 0) {
    // Mirror RUN_US around STOP_US to reverse at the same speed.
    const long rev = 2L * stopUs - runUs;
    const uint16_t us = (uint16_t)constrain(rev, (long)PULSE_MIN_US, (long)PULSE_MAX_US);
    startTimedRun(us, (unsigned long)atol(arg));
    return;
  }
  if (strcmp(cmd, "SPIN") == 0) {
    if (msPerRev == 0) { Serial.println(F("ERR MS_PER_REV_NOT_SET")); return; }
    const long n = atol(arg);
    if (n < 1 || n > MAX_SPIN_REVS) {
      Serial.print(F("ERR RANGE revs=1.."));
      Serial.println(MAX_SPIN_REVS);
      return;
    }
    startTimedRun(runUs, (unsigned long)n * msPerRev);
    return;
  }

  Serial.println(F("ERR UNKNOWN_COMMAND"));
}

void readSerialCommands() {
  while (Serial.available() > 0) {
    const char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (lineLength > 0) {
        lineBuffer[lineLength] = '\0';
        handleCommand(lineBuffer);
        lineLength = 0;
      }
      continue;
    }
    if (lineLength < sizeof(lineBuffer) - 1) {
      lineBuffer[lineLength++] = c;
    } else {
      lineLength = 0;
      Serial.println(F("ERR LINE_TOO_LONG"));
    }
  }
}

void updateStopButton() {
  const bool raw = digitalRead(STOP_BUTTON_PIN);
  const unsigned long now = millis();
  if (raw != lastButtonRaw) {
    lastButtonRaw = raw;
    lastButtonChangeAt = now;
  }
  if (raw != stableButton && (now - lastButtonChangeAt) >= BUTTON_DEBOUNCE_MS) {
    stableButton = raw;
    if (stableButton == LOW && state != STOPPED) stopServo(F("BUTTON"));
  }
}

void updateRun() {
  if (state == RUNNING && (millis() - runStartedAt) >= runDurationMs) {
    stopServo(F("TIME"));
  }
}

void setup() {
  pinMode(LED_YELLOW_PIN, OUTPUT);
  digitalWrite(LED_YELLOW_PIN, LOW);
  pinMode(STOP_BUTTON_PIN, INPUT_PULLUP);
  lastButtonRaw = digitalRead(STOP_BUTTON_PIN);
  stableButton = lastButtonRaw;
  // Stay detached at boot: a continuous servo must never start spinning
  // just because the board reset.
  Serial.begin(115200);
  Serial.println(F("READY AUGER_CALIBRATION_DS04NFC"));
  Serial.println(F("CALIBRATION ONLY - NOT A FEEDER"));
  printStatus();
}

void loop() {
  updateStopButton();
  readSerialCommands();
  updateRun();
}
