#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Keypad.h>

// ===== RTC DS1302 (Rtc by Makuna) =====
#include <ThreeWire.h>
#include <RtcDS1302.h>

// DS1302: DAT, CLK, RST(CE)
const uint8_t RTC_DAT = 12;
const uint8_t RTC_CLK = 11;
const uint8_t RTC_RST = 13;

ThreeWire myWire(RTC_DAT, RTC_CLK, RTC_RST);
RtcDS1302<ThreeWire> Rtc(myWire);

// ===== LCD I2C =====
LiquidCrystal_I2C lcd(0x27, 16, 2);  // jeśli masz 0x3F, zmień tutaj

// ===== KLAWIATURA 4x4 =====
const byte ROWS = 4;
const byte COLS = 4;

char keys[ROWS][COLS] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','D'}
};

// P1..P4 -> D2..D5, P5..P8 -> D6..D9
byte rowPins[ROWS] = {2, 3, 4, 5};
byte colPins[COLS] = {6, 7, 8, 9};

Keypad klawiatura = Keypad(makeKeymap(keys), rowPins, colPins, ROWS, COLS);

// ===== CZUJNIK WILGOTNOŚCI =====
const byte SOIL_PIN = A0;
const int RAW_MIN = 100;   // sucha (skalibruj)
const int RAW_MAX = 1000;  // mokra (skalibruj)

const uint8_t  BURST_SAMPLES   = 20;
const uint16_t SAMPLE_DELAY_MS = 5;

// ===== PRZEKAŹNIK (pompa) =====
const byte RELAY_PIN = 10;
const bool RELAY_ACTIVE_LOW = true;

void relayOn()  { digitalWrite(RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH); }
void relayOff() { digitalWrite(RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW); }

// ===== USTAWIENIA =====
int moistureThresholdPct = 40;   // A -> próg 0..100
uint8_t pumpDurationSec  = 1;    // C -> 1..5s

// B-ustawienia
uint8_t waterEveryHours  = 0;    // B1: co ile godzin podlew (0=OFF)
uint8_t checkEveryHours  = 0;    // B3: co ile godzin auto-check (0=OFF)

bool waterAtEnabled      = false; // B2: podlewanie o godzinie
uint8_t waterAtHour      = 7;
uint8_t waterAtMin       = 30;

// automatyka: timery oparte o millis
unsigned long nextCheckMs = 0;
unsigned long nextWaterMs = 0;

// blokada dla podlewania o stałej godzinie (żeby nie lało 60 razy)
uint32_t lastFixedDateKey = 0;      // YYYYMMDD
int lastFixedMinuteKey = -1;        // hour*60 + min

// ===== TRYBY UI =====
enum Mode {
  MODE_IDLE,
  MODE_SET_THRESHOLD,     // A
  MODE_SET_PUMP_DURATION, // C
  MODE_MENU_B,            // B menu
  MODE_SET_WATER_EVERY,   // B1
  MODE_SET_WATER_AT,      // B2
  MODE_SET_CHECK_EVERY,   // B3
  MODE_SET_CLOCK          // B4
};

Mode currentMode = MODE_IDLE;

// bufor do wpisywania liczb
char inputBuf[6] = "";
uint8_t inputLen = 0;

void resetInput() { inputLen = 0; inputBuf[0] = '\0'; }

void appendDigit(char d, uint8_t maxDigits) {
  if (inputLen < maxDigits) {
    inputBuf[inputLen++] = d;
    inputBuf[inputLen] = '\0';
  }
}

// ===== CZUJNIK =====
int readSoilRaw() {
  long acc = 0;
  for (uint8_t i = 0; i < BURST_SAMPLES; i++) {
    acc += analogRead(SOIL_PIN);
    delay(SAMPLE_DELAY_MS);
  }
  return (int)(acc / BURST_SAMPLES);
}

int rawToPercent(int raw) {
  int r = raw;
  if (r < RAW_MIN) r = RAW_MIN;
  if (r > RAW_MAX) r = RAW_MAX;

  float pct = 100.0f * (r - RAW_MIN) / float(RAW_MAX - RAW_MIN);
  int ipct = (int)(pct + 0.5f);
  if (ipct < 0) ipct = 0;
  if (ipct > 100) ipct = 100;
  return ipct;
}

// ===== LCD =====
void showMenuB() {
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("B:1Int 2Godz");
  lcd.setCursor(0,1);
  lcd.print("3Chk 4Czas *=wyj");
}

void drawIdleLine0(const RtcDateTime& now) {
  // "HH:MM P:xxx%"
  char line0[17];
  snprintf(line0, sizeof(line0), "%02u:%02u P:%3d%%",
           now.Hour(), now.Minute(), moistureThresholdPct);
  lcd.setCursor(0,0);
  lcd.print(line0);
  int len = strlen(line0);
  for (int i=len; i<16; i++) lcd.print(' ');
}

void showHomeScreen(bool clearAll = true) {
  if (clearAll) lcd.clear();
  lcd.setCursor(0,1);
  lcd.print("*Pom DRec AProg");
  // linia 0 będzie odświeżana w loop() co ~1s
}

// ===== POMPA =====
void pumpRunSeconds(uint8_t sec) {
  if (sec < 1) sec = 1;
  if (sec > 5) sec = 5;

  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Podlewam ");
  lcd.print(sec);
  lcd.print("s");

  lcd.setCursor(0,1);
  lcd.print("ON");
  relayOn();
  delay((unsigned long)sec * 1000UL);
  relayOff();
  lcd.setCursor(0,1);
  lcd.print("OFF          ");
  delay(600);
  showHomeScreen(true);
}

void manualWaterOnce() {
  pumpRunSeconds(pumpDurationSec);
}

void showSoilOnLCD(int raw, int pct) {
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Wilg: ");
  if (pct < 10) lcd.print(' ');
  lcd.print(pct);
  lcd.print('%');

  lcd.setCursor(0,1);
  lcd.print("RAW:");
  lcd.print(raw);

  Serial.print(F("soilRaw=")); Serial.print(raw);
  Serial.print(F(" soilPct=")); Serial.println(pct);
}

void measureAndAutoWaterIfNeeded() {
  int raw = readSoilRaw();
  int pct = rawToPercent(raw);

  showSoilOnLCD(raw, pct);
  delay(700);

  if (pct < moistureThresholdPct) {
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Zbyt sucho!");
    lcd.setCursor(0,1);
    lcd.print("Podlewam...");
    relayOn();
    delay((unsigned long)pumpDurationSec * 1000UL);
    relayOff();
    delay(600);
  } else {
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Wilg OK");
    lcd.setCursor(0,1);
    lcd.print("Bez podlew.");
    delay(900);
  }

  showHomeScreen(true);
}

// ===== Harmonogram (millis) =====
void scheduleTimersFromNow() {
  unsigned long nowMs = millis();
  nextCheckMs = (checkEveryHours > 0) ? (nowMs + (unsigned long)checkEveryHours * 3600000UL) : 0;
  nextWaterMs = (waterEveryHours > 0) ? (nowMs + (unsigned long)waterEveryHours * 3600000UL) : 0;
}

uint32_t dateKeyFromRtc(const RtcDateTime& now) {
  return (uint32_t)now.Year() * 10000UL + (uint32_t)now.Month() * 100UL + (uint32_t)now.Day();
}

void autoCheckIfDue() {
  if (checkEveryHours == 0) return;
  unsigned long nowMs = millis();
  if (nextCheckMs == 0) nextCheckMs = nowMs + (unsigned long)checkEveryHours * 3600000UL;
  if ((long)(nowMs - nextCheckMs) >= 0) {
    Serial.println(F("[AUTO] check interval"));
    measureAndAutoWaterIfNeeded();
    nextCheckMs = nowMs + (unsigned long)checkEveryHours * 3600000UL;
  }
}

void autoWaterIntervalIfDue() {
  if (waterEveryHours == 0) return;
  unsigned long nowMs = millis();
  if (nextWaterMs == 0) nextWaterMs = nowMs + (unsigned long)waterEveryHours * 3600000UL;
  if ((long)(nowMs - nextWaterMs) >= 0) {
    Serial.println(F("[AUTO] water interval"));
    pumpRunSeconds(pumpDurationSec);
    nextWaterMs = nowMs + (unsigned long)waterEveryHours * 3600000UL;
  }
}

void autoWaterAtTimeIfDue() {
  if (!waterAtEnabled) return;

  RtcDateTime now = Rtc.GetDateTime();
  if (now.Hour() == waterAtHour && now.Minute() == waterAtMin) {
    uint32_t dkey = dateKeyFromRtc(now);
    int mkey = (int)now.Hour() * 60 + (int)now.Minute();
    if (dkey != lastFixedDateKey || mkey != lastFixedMinuteKey) {
      Serial.println(F("[AUTO] water at time"));
      lastFixedDateKey = dkey;
      lastFixedMinuteKey = mkey;
      pumpRunSeconds(pumpDurationSec);
    }
  }
}

// ===== Parsowanie HHMM =====
bool parseHHMM(const char* buf, uint8_t& hh, uint8_t& mm) {
  if (strlen(buf) != 4) return false;
  if (!isDigit(buf[0]) || !isDigit(buf[1]) || !isDigit(buf[2]) || !isDigit(buf[3])) return false;
  int H = (buf[0]-'0')*10 + (buf[1]-'0');
  int M = (buf[2]-'0')*10 + (buf[3]-'0');
  if (H < 0 || H > 23) return false;
  if (M < 0 || M > 59) return false;
  hh = (uint8_t)H; mm = (uint8_t)M;
  return true;
}

// ===== WEJŚCIA: A, C, B =====
void enterSetThresholdMode() {
  currentMode = MODE_SET_THRESHOLD;
  resetInput();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Prog 0-100");
  lcd.setCursor(0,1);
  lcd.print("Wpisz, #=OK");
}

void enterSetPumpDurationMode() {
  currentMode = MODE_SET_PUMP_DURATION;
  resetInput();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Czas podlew 1-5");
  lcd.setCursor(0,1);
  lcd.print("Wpisz, #=OK");
}

void enterSetWaterEveryMode() {
  currentMode = MODE_SET_WATER_EVERY;
  resetInput();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Podlew co h");
  lcd.setCursor(0,1);
  lcd.print("0=OFF 1-99 #OK");
}

void enterSetWaterAtMode() {
  currentMode = MODE_SET_WATER_AT;
  resetInput();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Podlew o HHMM");
  lcd.setCursor(0,1);
  lcd.print("np0730 #OK *=OFF");
}

void enterSetCheckEveryMode() {
  currentMode = MODE_SET_CHECK_EVERY;
  resetInput();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Check co h");
  lcd.setCursor(0,1);
  lcd.print("0=OFF 1-99 #OK");
}

void enterSetClockMode() {
  currentMode = MODE_SET_CLOCK;
  resetInput();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Ustaw czas HHMM");
  lcd.setCursor(0,1);
  lcd.print("np2137 #=OK");
}

void handleSetThreshold(char k) {
  if (k >= '0' && k <= '9') {
    appendDigit(k, 3);
    lcd.setCursor(0,1);
    lcd.print("Wartosc:      ");
    lcd.setCursor(9,1);
    lcd.print(inputBuf);
  } else if (k == '*') {
    resetInput();
    lcd.setCursor(0,1);
    lcd.print("Wartosc:      ");
  } else if (k == '#') {
    if (inputLen == 0) return;
    int val = atoi(inputBuf);
    if (val < 0 || val > 100) {
      lcd.setCursor(0,1);
      lcd.print("Zla wartosc!  ");
      delay(900);
      enterSetThresholdMode();
      return;
    }
    moistureThresholdPct = val;
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Prog = ");
    lcd.print(moistureThresholdPct);
    lcd.print('%');
    delay(900);
    currentMode = MODE_IDLE;
    showHomeScreen(true);
  }
}

void handleSetPumpDuration(char k) {
  if (k >= '1' && k <= '5') {
    resetInput();
    appendDigit(k, 1);
    lcd.setCursor(0,1);
    lcd.print("Wybrane: ");
    lcd.print(inputBuf);
    lcd.print("s    ");
  } else if (k == '*') {
    resetInput();
    lcd.setCursor(0,1);
    lcd.print("Wpisz 1-5, #OK");
  } else if (k == '#') {
    if (inputLen == 0) return;
    int val = atoi(inputBuf);
    if (val < 1 || val > 5) return;
    pumpDurationSec = (uint8_t)val;
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Czas = ");
    lcd.print(pumpDurationSec);
    lcd.print("s");
    delay(900);
    currentMode = MODE_IDLE;
    showHomeScreen(true);
  }
}

void handleSetWaterEvery(char k) {
  if (k >= '0' && k <= '9') {
    appendDigit(k, 2);
    lcd.setCursor(0,1);
    lcd.print("H: ");
    lcd.print(inputBuf);
    lcd.print("           ");
  } else if (k == '*') {
    resetInput();
    lcd.setCursor(0,1);
    lcd.print("H: _           ");
  } else if (k == '#') {
    if (inputLen == 0) return;
    int val = atoi(inputBuf);
    if (val < 0 || val > 99) {
      lcd.setCursor(0,1);
      lcd.print("Zla wartosc!   ");
      delay(900);
      enterSetWaterEveryMode();
      return;
    }
    waterEveryHours = (uint8_t)val;
    scheduleTimersFromNow();
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Podlew co:");
    lcd.setCursor(0,1);
    if (waterEveryHours == 0) lcd.print("OFF");
    else { lcd.print(waterEveryHours); lcd.print("h"); }
    delay(1000);
    currentMode = MODE_IDLE;
    showHomeScreen(true);
  }
}

void handleSetCheckEvery(char k) {
  if (k >= '0' && k <= '9') {
    appendDigit(k, 2);
    lcd.setCursor(0,1);
    lcd.print("H: ");
    lcd.print(inputBuf);
    lcd.print("           ");
  } else if (k == '*') {
    resetInput();
    lcd.setCursor(0,1);
    lcd.print("H: _           ");
  } else if (k == '#') {
    if (inputLen == 0) return;
    int val = atoi(inputBuf);
    if (val < 0 || val > 99) {
      lcd.setCursor(0,1);
      lcd.print("Zla wartosc!   ");
      delay(900);
      enterSetCheckEveryMode();
      return;
    }
    checkEveryHours = (uint8_t)val;
    scheduleTimersFromNow();
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Auto-check:");
    lcd.setCursor(0,1);
    if (checkEveryHours == 0) lcd.print("OFF");
    else { lcd.print(checkEveryHours); lcd.print("h"); }
    delay(1000);
    currentMode = MODE_IDLE;
    showHomeScreen(true);
  }
}

void handleSetWaterAt(char k) {
  if (k >= '0' && k <= '9') {
    appendDigit(k, 4);
    lcd.setCursor(0,1);
    lcd.print("HHMM: ");
    lcd.print(inputBuf);
    lcd.print("        ");
  } else if (k == '*') {
    waterAtEnabled = false;
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Podlew o godz");
    lcd.setCursor(0,1);
    lcd.print("OFF");
    delay(900);
    currentMode = MODE_IDLE;
    showHomeScreen(true);
  } else if (k == '#') {
    uint8_t hh, mm;
    if (!parseHHMM(inputBuf, hh, mm)) {
      lcd.setCursor(0,1);
      lcd.print("Zly format!   ");
      delay(900);
      enterSetWaterAtMode();
      return;
    }
    waterAtHour = hh;
    waterAtMin  = mm;
    waterAtEnabled = true;
    lastFixedDateKey = 0;
    lastFixedMinuteKey = -1;

    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Podlew o ");
    lcd.print(hh < 10 ? "0" : ""); lcd.print(hh);
    lcd.print(":");
    lcd.print(mm < 10 ? "0" : ""); lcd.print(mm);
    delay(1000);

    currentMode = MODE_IDLE;
    showHomeScreen(true);
  }
}

void handleSetClock(char k) {
  if (k >= '0' && k <= '9') {
    appendDigit(k, 4);
    lcd.setCursor(0,1);
    lcd.print("HHMM: ");
    lcd.print(inputBuf);
    lcd.print("        ");
  } else if (k == '*') {
    resetInput();
    lcd.setCursor(0,1);
    lcd.print("HHMM:           ");
  } else if (k == '#') {
    uint8_t hh, mm;
    if (!parseHHMM(inputBuf, hh, mm)) {
      lcd.setCursor(0,1);
      lcd.print("Zly format!   ");
      delay(900);
      enterSetClockMode();
      return;
    }
    RtcDateTime now = Rtc.GetDateTime();
    RtcDateTime updated(now.Year(), now.Month(), now.Day(), hh, mm, 0);
    Rtc.SetDateTime(updated);

    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("RTC ustawione");
    lcd.setCursor(0,1);
    lcd.print("OK");
    delay(900);

    currentMode = MODE_IDLE;
    showHomeScreen(true);
  }
}

// ---------- SETUP / LOOP ----------
void setup() {
  Serial.begin(9600);

  lcd.init();
  lcd.backlight();

  pinMode(SOIL_PIN, INPUT);

  pinMode(RELAY_PIN, OUTPUT);
  relayOff();

  // RTC init
  Rtc.Begin();
  if (Rtc.GetIsWriteProtected()) Rtc.SetIsWriteProtected(false);
  if (!Rtc.GetIsRunning()) Rtc.SetIsRunning(true);

  // jeśli RTC ma śmieci -> ustaw na czas kompilacji
  RtcDateTime now = Rtc.GetDateTime();
  if (!now.IsValid()) {
    Rtc.SetDateTime(RtcDateTime(__DATE__, __TIME__));
  }

  scheduleTimersFromNow();

  currentMode = MODE_IDLE;
  showHomeScreen(true);
}

void loop() {
  // odśwież zegar i odpal automatyki tylko w IDLE (żeby nie mieszać ekranów)
  if (currentMode == MODE_IDLE) {
    static unsigned long lastUi = 0;
    if (millis() - lastUi > 900) {
      lastUi = millis();
      RtcDateTime now = Rtc.GetDateTime();
      drawIdleLine0(now);

      autoCheckIfDue();
      autoWaterIntervalIfDue();
      autoWaterAtTimeIfDue();
    }
  }

  char k = klawiatura.getKey();
  if (!k) { delay(5); return; }

  Serial.print("Key: "); Serial.println(k);

  // tryby wpisywania
  switch (currentMode) {
    case MODE_SET_THRESHOLD:     handleSetThreshold(k);   return;
    case MODE_SET_PUMP_DURATION: handleSetPumpDuration(k); return;
    case MODE_MENU_B:
      if (k == '*') { currentMode = MODE_IDLE; showHomeScreen(true); return; }
      if (k == '1') { enterSetWaterEveryMode(); return; }
      if (k == '2') { enterSetWaterAtMode();    return; }
      if (k == '3') { enterSetCheckEveryMode(); return; }
      if (k == '4') { enterSetClockMode();      return; }
      return;
    case MODE_SET_WATER_EVERY:   handleSetWaterEvery(k); return;
    case MODE_SET_WATER_AT:      handleSetWaterAt(k);    return;
    case MODE_SET_CHECK_EVERY:   handleSetCheckEvery(k); return;
    case MODE_SET_CLOCK:         handleSetClock(k);      return;
    default: break;
  }

  // MODE_IDLE
  if (k == '*') {
    measureAndAutoWaterIfNeeded();
  } else if (k == 'A') {
    enterSetThresholdMode();
  } else if (k == 'C') {
    enterSetPumpDurationMode();
  } else if (k == 'B') {
    currentMode = MODE_MENU_B;
    showMenuB();
  } else if (k == 'D') {
    manualWaterOnce();
  } else {
    lcd.clear();
    lcd.setCursor(0,0);
    lcd.print("Klawisz: ");
    lcd.print(k);
    delay(700);
    showHomeScreen(true);
  }

  delay(5);
}
