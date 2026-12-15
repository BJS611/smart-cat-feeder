#include <Servo.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <TM1637Display.h>
#include <EEPROM.h>

const uint8_t BUTTON_PIN = 2, TRIG_PIN = 3, LED_WHITE = 4, LED_BLUE = 5, IR_PIN = 6,
              LED_RED = 7, ECHO_PIN = 8, SERVO_PIN = 9, TM_CLK = 10, TM_DIO = 11;

const uint16_t SERVO_STOP_US = 1500, SERVO_RUN_US = 1700;
const uint8_t AUGER_REVOLUTIONS = 6;
const uint16_t AUGER_TARGET_GRAMS = 25;
const unsigned long REVOLUTION_MS = 4000UL;
const unsigned long RUN_MS = AUGER_REVOLUTIONS * REVOLUTION_MS;
const unsigned long SETTLE_MS = 750UL;
const unsigned long COOLDOWN_MS = 60000UL;

const uint16_t HOPPER_FULL_MM = 50, HOPPER_EMPTY_MM = 138;
const uint8_t HOPPER_MIN_PERCENT = 10;
const unsigned long HOPPER_SAMPLE_MS = 500UL, ECHO_TIMEOUT_US = 12000UL;

const unsigned long BOWL_FULL_CONFIRM_MS = 800UL, BOWL_EMPTY_CONFIRM_MS = 3000UL;
const unsigned long DEBOUNCE_MS = 35UL, MANUAL_ANTI_REPEAT_MS = 2000UL;
const uint32_t EEPROM_MAGIC = 0x43465431UL;

Servo servo;
TM1637Display counterDisplay(TM_CLK, TM_DIO);
LiquidCrystal_I2C lcd27(0x27, 16, 2), lcd3f(0x3F, 16, 2);
LiquidCrystal_I2C *lcd = nullptr;

enum State : uint8_t { IDLE, RUNNING, SETTLING };
enum Screen : uint8_t { SCREEN_IDLE, SCREEN_FEEDING, SCREEN_EMERGENCY };

State state = IDLE;
Screen screen = SCREEN_IDLE;
bool lcdDrawn = false, emergency = false;
unsigned long stageAt = 0, lastFeedAt = 0, lastManualAt = 0;
bool hasFed = false, manualHasRun = false;
uint32_t feedCount = 0;

bool bowlKnown = false, bowlFull = false, bowlRaw = false;
unsigned long bowlRawAt = 0;

bool hopperKnown = false;
uint8_t hopperPercent = 0, hopperMisses = 0;
uint16_t hopperMm = 0;
unsigned long hopperSampleAt = 0;

bool buttonRaw = HIGH, buttonStable = HIGH;
unsigned long buttonChangedAt = 0;

char line[24];
uint8_t lineLen = 0;

struct StoredCount { uint32_t magic, count, inverted; };

bool elapsed(unsigned long since, unsigned long ms) { return millis() - since >= ms; }
bool hopperLow() { return !hopperKnown || hopperPercent <= HOPPER_MIN_PERCENT; }

void lcdLine(uint8_t row) {
  lcd->setCursor(0, row);
  lcd->print(F("                "));
  lcd->setCursor(0, row);
}

void showScreen(Screen next) {
  const bool changed = screen != next;
  screen = next;
  if (!lcd || (lcdDrawn && !changed)) return;

  lcdLine(0);
  if (!hopperKnown) lcd->print(F("Stok: Cek Sensor"));
  else {
    lcd->print(F("Stok: "));
    lcd->print(hopperPercent);
    lcd->print('%');
    if (hopperPercent <= HOPPER_MIN_PERCENT) lcd->print(F(" LOW"));
  }

  lcdLine(1);
  if (next == SCREEN_EMERGENCY) lcd->print(F("Emergency"));
  else if (next == SCREEN_FEEDING) lcd->print(F("Feeding"));
  else if (!bowlKnown) lcd->print(F("Mangkuk: Cek"));
  else lcd->print(bowlFull ? F("Mangkuk: Ada") : F("Mangkuk: Kosong"));
  lcdDrawn = true;
}

void updateLEDs() {
  const bool busy = state != IDLE || emergency;
  digitalWrite(LED_WHITE, !busy && !hopperLow());
  digitalWrite(LED_BLUE, busy);
  digitalWrite(LED_RED, hopperLow());
}

void refreshOutputs() {
  updateLEDs();
  lcdDrawn = false;
  showScreen(screen);
}

bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

void initLCD() {
  Wire.begin();
  if (i2cPresent(0x27)) { lcd = &lcd27; Serial.println(F("LCD FOUND 0x27")); }
  else if (i2cPresent(0x3F)) { lcd = &lcd3f; Serial.println(F("LCD FOUND 0x3F")); }
  else { Serial.println(F("LCD NOT CONNECTED - continue without LCD")); return; }
  lcd->init();
  lcd->backlight();
  lcdDrawn = false;
  showScreen(screen);
}

void printFeedCount() {
  Serial.print(F("FEED_COUNT "));
  Serial.println(feedCount);
}

void loadFeedCount() {
  StoredCount s;
  EEPROM.get(0, s);
  feedCount = (s.magic == EEPROM_MAGIC && s.inverted == ~s.count) ? s.count : 0;
  counterDisplay.showNumberDec(feedCount % 10000UL, false, 4, 0);
}

void saveFeedCount() {
  if (feedCount != 0xFFFFFFFFUL) feedCount++;
  StoredCount s = {EEPROM_MAGIC, feedCount, ~feedCount};
  EEPROM.put(0, s);
  counterDisplay.showNumberDec(feedCount % 10000UL, false, 4, 0);
  printFeedCount();
}

unsigned long cooldownLeftSec() {
  const unsigned long passed = millis() - lastFeedAt;
  if (!hasFed || passed >= COOLDOWN_MS) return 0;
  return (COOLDOWN_MS - passed + 999UL) / 1000UL;
}

void readHopper() {
  if (!elapsed(hopperSampleAt, HOPPER_SAMPLE_MS)) return;
  hopperSampleAt = millis();
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  const unsigned long echoUs = pulseIn(ECHO_PIN, HIGH, ECHO_TIMEOUT_US);
  const unsigned long mm = echoUs * 343UL / 2000UL;

  if (echoUs == 0 || mm < 20 || mm > 2000) {
    if (hopperMisses < 3) hopperMisses++;
    if (hopperMisses >= 3 && hopperKnown) {
      hopperKnown = false;
      refreshOutputs();
      Serial.println(F("HOPPER SENSOR_ERROR"));
    }
    return;
  }

  hopperMisses = 0;
  const long pct = constrain(((long)HOPPER_EMPTY_MM - (long)mm) * 100L /
                             (HOPPER_EMPTY_MM - HOPPER_FULL_MM), 0L, 100L);
  const bool changed = !hopperKnown || pct != hopperPercent;
  hopperKnown = true;
  hopperPercent = pct;
  hopperMm = mm;
  if (changed) refreshOutputs();
}

void readBowl() {
  const bool seen = digitalRead(IR_PIN) == LOW;
  if (seen != bowlRaw) { bowlRaw = seen; bowlRawAt = millis(); }
  if (bowlKnown && seen == bowlFull) return;
  if (!elapsed(bowlRawAt, seen ? BOWL_FULL_CONFIRM_MS : BOWL_EMPTY_CONFIRM_MS)) return;

  bowlFull = seen;
  bowlKnown = true;
  refreshOutputs();
  Serial.println(bowlFull ? F("FOOD PRESENT") : F("FOOD EMPTY"));
}

void startFeed(bool manual) {
  stageAt = lastFeedAt = millis();
  state = RUNNING;
  hasFed = true;
  if (manual) {
    lastManualAt = stageAt;
    manualHasRun = true;
    showScreen(SCREEN_EMERGENCY);
    Serial.println(F("EVENT MANUAL_FEED"));
  } else {
    showScreen(SCREEN_FEEDING);
  }
  servo.writeMicroseconds(SERVO_RUN_US);
  digitalWrite(LED_BUILTIN, HIGH);
  updateLEDs();
}

void stopServo(Screen next) {
  servo.writeMicroseconds(SERVO_STOP_US);
  state = IDLE;
  digitalWrite(LED_BUILTIN, LOW);
  showScreen(next);
  updateLEDs();
}

void updateServo() {
  if (state == RUNNING && elapsed(stageAt, RUN_MS)) {
    servo.writeMicroseconds(SERVO_STOP_US);
    state = SETTLING;
    stageAt = millis();
    Serial.println(F("STATE CLOSING"));
  }
  if (state == SETTLING && elapsed(stageAt, SETTLE_MS)) {
    stopServo(emergency ? SCREEN_EMERGENCY : SCREEN_IDLE);
    saveFeedCount();
    Serial.println(F("DONE"));
  }
}

void readButton() {
  const bool raw = digitalRead(BUTTON_PIN);
  if (raw != buttonRaw) { buttonRaw = raw; buttonChangedAt = millis(); }
  if (raw == buttonStable || !elapsed(buttonChangedAt, DEBOUNCE_MS)) return;
  buttonStable = raw;
  if (buttonStable != LOW) return;

  if (emergency) Serial.println(F("MANUAL_IGNORED EMERGENCY_LOCK"));
  else if (state != IDLE) Serial.println(F("MANUAL_IGNORED BUSY"));
  else if (manualHasRun && !elapsed(lastManualAt, MANUAL_ANTI_REPEAT_MS))
    Serial.println(F("MANUAL_IGNORED ANTI_REPEAT"));
  else startFeed(true);
}

const __FlashStringHelper *feedError() {
  if (emergency) return F("ERR EMERGENCY");
  if (state != IDLE) return F("ERR BUSY");
  if (hasFed && !elapsed(lastFeedAt, COOLDOWN_MS)) return F("ERR COOLDOWN");
  if (hopperLow()) return F("ERR HOPPER_LOW");
  if (!bowlKnown) return F("ERR BOWL_UNKNOWN");
  if (bowlFull) return F("ERR BOWL_FULL");
  return nullptr;
}

void printHopperStatus() {
  Serial.print(F("HOPPER_STATUS STATE="));
  if (!hopperKnown) { Serial.println(F("UNKNOWN PERCENT=NA DIST_CM=NA")); return; }
  Serial.print(F("OK PERCENT="));
  Serial.print(hopperPercent);
  Serial.print(F(" DIST_CM="));
  Serial.print(hopperMm / 10);
  Serial.print('.');
  Serial.println(hopperMm % 10);
}

void printBowlStatus() {
  Serial.print(F("FOOD_STATUS RAW="));
  Serial.print(digitalRead(IR_PIN) == LOW ? F("LOW") : F("HIGH"));
  Serial.print(F(" STATE="));
  Serial.println(!bowlKnown ? F("CHECKING") : bowlFull ? F("PRESENT") : F("EMPTY"));
}

void printStatus() {
  Serial.print(F("STATUS "));
  Serial.println(emergency ? F("EMERGENCY") : state == RUNNING ? F("OPENING")
                 : state == SETTLING ? F("CLOSING") : F("IDLE"));
}

void printAugerStatus() {
  Serial.print(F("AUGER_STATUS TARGET_G="));
  Serial.print(AUGER_TARGET_GRAMS);
  Serial.print(F(" REVOLUTIONS="));
  Serial.print(AUGER_REVOLUTIONS);
  Serial.print(F(" RUN_MS="));
  Serial.print(RUN_MS);
  Serial.println(F(" CALIBRATED=NO"));
}

void scanI2C() {
  uint8_t found = 0;
  Serial.println(F("I2C_SCAN_START"));
  for (uint8_t addr = 1; addr <= 126; addr++) {
    if (!i2cPresent(addr)) continue;
    Serial.print(F("I2C_FOUND 0x"));
    if (addr < 16) Serial.print('0');
    Serial.println(addr, HEX);
    found++;
  }
  Serial.print(F("I2C_SCAN_DONE "));
  Serial.println(found);
}

void handleCommand(const char *cmd) {
  auto is = [cmd](const char *name) { return strcmp(cmd, name) == 0; };

  if (is("FEED")) {
    const __FlashStringHelper *err = feedError();
    if (err) { Serial.println(err); return; }
    startFeed(false);
    Serial.println(F("ACK FEED"));
  }
  else if (is("EMERGENCY")) { emergency = true; stopServo(SCREEN_EMERGENCY); Serial.println(F("ACK EMERGENCY")); }
  else if (is("RESET")) { emergency = false; stopServo(SCREEN_IDLE); Serial.println(F("ACK RESET")); }
  else if (is("STATUS")) printStatus();
  else if (is("FOOD_STATUS") || is("BOWL_STATUS")) printBowlStatus();
  else if (is("HOPPER_STATUS")) printHopperStatus();
  else if (is("COOLDOWN_STATUS")) { Serial.print(F("COOLDOWN ")); Serial.println(cooldownLeftSec()); }
  else if (is("FEED_COUNT")) printFeedCount();
  else if (is("AUGER_STATUS")) printAugerStatus();
  else if (is("I2C_SCAN")) scanI2C();
  else if (is("PING")) Serial.println(F("PONG"));
  else Serial.println(F("ERR UNKNOWN_COMMAND"));
}

void readSerial() {
  while (Serial.available() > 0) {
    const char c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (lineLen > 0) { line[lineLen] = '\0'; handleCommand(line); lineLen = 0; }
    } else if (lineLen < sizeof(line) - 1) {
      line[lineLen++] = c;
    } else {
      lineLen = 0;
      Serial.println(F("ERR LINE_TOO_LONG"));
    }
  }
}

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  pinMode(LED_WHITE, OUTPUT);
  pinMode(LED_BLUE, OUTPUT);
  pinMode(LED_RED, OUTPUT);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(IR_PIN, INPUT_PULLUP);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  digitalWrite(LED_BUILTIN, LOW);
  digitalWrite(TRIG_PIN, LOW);

  counterDisplay.setBrightness(4, true);
  loadFeedCount();
  bowlRaw = digitalRead(IR_PIN) == LOW;
  buttonRaw = buttonStable = digitalRead(BUTTON_PIN);
  bowlRawAt = buttonChangedAt = millis();
  updateLEDs();

  servo.writeMicroseconds(SERVO_STOP_US);
  servo.attach(SERVO_PIN);
  Serial.begin(115200);
  initLCD();
  showScreen(SCREEN_IDLE);
  Serial.println(F("READY SMART_CAT_FEEDER_V1"));
  Serial.println(F("SAFE MODE: BENCH TEST ONLY / NO WEIGHT CONTROL"));
}

void loop() {
  readHopper();
  readBowl();
  readButton();
  readSerial();
  updateServo();
}
