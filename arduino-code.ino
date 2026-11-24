#include <Arduino.h>
#include <SPI.h>
#include <EEPROM.h>
#include <math.h>
#include <avr/interrupt.h>
#include <util/atomic.h>

#define SENSOR_LM35 0

constexpr uint8_t PIN_CS = 10, PIN_SENSOR = A0;
constexpr uint8_t PIN_MODE = 2, PIN_THRESHOLD = 3;
constexpr uint8_t PIN_GREEN = 4, PIN_RED = 5, PIN_BUZZER = 8;
constexpr uint8_t EEPROM_MAGIC_ADDR = 0, EEPROM_LIMIT_ADDR = 1;
constexpr uint8_t EEPROM_MAGIC = 0xA7;
constexpr uint8_t MIN_LIMIT = 20, MAX_LIMIT = 40, STEP_LIMIT = 5;

volatile uint32_t ticksMs = 0;
volatile bool modeEdge = false, limitEdge = false;

uint32_t lastModeMs = 0, lastLimitMs = 0;
uint32_t lastSampleMs = 0, lastScrollMs = 0, lastStatusMs = 0;
uint8_t limitC = 30, displayMode = 0;

float temperatureC = NAN;
bool alarm = false;
bool buzzerOn = false;
uint8_t scrollColumn = 0;

ISR(TIMER1_COMPA_vect){ 
  ++ticksMs; 
}

void onModeEdge(){ 
  modeEdge = true; 
}

void onLimitEdge(){ 
  limitEdge = true; 
}

uint32_t nowMs(){
  uint32_t t;

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE){
    t = ticksMs; 
  }

  return t;
}

void setupTimer1(){
  noInterrupts();

  TCCR1A = 0;
  TCCR1B = 0;
  TCNT1 = 0;
  OCR1A = 249;                 // 16 MHz / 64 / (249 + 1) = 1000 Hz
  TCCR1B = _BV(WGM12) | _BV(CS11) | _BV(CS10);
  TIMSK1 |= _BV(OCIE1A);

  interrupts();
}

void maxWrite(uint8_t reg, uint8_t value){
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));
  digitalWrite(PIN_CS, LOW);

  SPI.transfer(reg);
  SPI.transfer(value);
  digitalWrite(PIN_CS, HIGH);

  SPI.endTransaction();
}

void matrixBegin(){
  maxWrite(0x0F, 0);   // Display test off
  maxWrite(0x0C, 1);   // Wake up
  maxWrite(0x0B, 7);   // Eight rows
  maxWrite(0x09, 0);   // No BCD decode
  maxWrite(0x0A, 4);   // Brightness

  for (uint8_t row = 1; row <= 8; ++row){
    maxWrite(row, 0);
  }
}

// 3x5 font: digits, minus, C and blank. Bits 4..0 represent top..bottom.
const uint8_t font[][3] PROGMEM = {
  {31,17,31}, {0,31,0}, {29,21,23}, {21,21,31}, {7,4,31},
  {23,21,29}, {31,21,29}, {1,1,31}, {31,21,31}, {23,21,31},
  {4,4,4}, {31,17,17}, {0,0,0}
};

uint8_t glyphIndex(char c){
  if (c >= '0' && c <= '9') return c - '0';
  if (c == '-') return 10;
  if (c == 'C') return 11;

  return 12;
}

char message[9] = " 25C ";
uint8_t messageLength = 5;

void buildMessage(){
  if (isnan(temperatureC)){
    strcpy(message, " ERR ");
    // E/R are unsupported by the compact font: show blanks until sensor recovers.
    strcpy(message, " --- ");
  } else {
    int v = constrain((int)round(temperatureC), -40, 99);
    snprintf(message, sizeof(message), " %dC ", v);
  }

  messageLength = strlen(message);
}

// Returns one scrolling column, including a one-column gap per character.
uint8_t textColumn(uint8_t index){
  uint8_t charIndex = index / 4;
  uint8_t within = index % 4;

  if (charIndex >= messageLength || within == 3) return 0;
  return pgm_read_byte(&font[glyphIndex(message[charIndex])][within]);
}

void updateMatrix(){
  uint8_t rows[8] = {0};
  uint8_t cycle = messageLength * 4;

  for (uint8_t x = 0; x < 8; ++x){
    uint8_t bits = 0;

    if (displayMode == 0){
      bits = textColumn((scrollColumn + x) % cycle);
    } else {
      // Alternative mode: thermometer-style bar, height 0..8 for 0..40 C.
      uint8_t height = isnan(temperatureC) ? 0 : (uint8_t)constrain((int)round(temperatureC * 8.0 / 40.0), 0, 8);

      for (uint8_t y = 0; y < height; ++y){
        rows[7 - y] = 0xFF;
      }

      break;
    }

    for (uint8_t y = 0; y < 5; ++y){
      if (bits & (1 << (4 - y))){
        rows[y + 1] |= (uint8_t)(0x80 >> x);
      }
    }
  }

  for (uint8_t r = 0; r < 8; ++r){
    maxWrite(r + 1, rows[r]);
  }

  if (displayMode == 0){
    scrollColumn = (scrollColumn + 1) % cycle;
  }
}

float readTemperature(){
  int adc = analogRead(PIN_SENSOR);

#if SENSOR_LM35
  // LM35: 10 mV per C, nominal ADC reference 5 V.
  return (adc * (5.0f / 1023.0f)) * 100.0f;
#else
  // Wokwi analog NTC: 10k fixed resistor, 10k NTC at 25 C, beta=3950 K.
  if (adc <= 0 || adc >= 1023) return NAN;

  float resistance = 10000.0f * adc / (1023.0f - adc);
  float kelvin = 1.0f / (1.0f / 298.15f + log(resistance / 10000.0f) / 3950.0f);

  return kelvin - 273.15f;
#endif
}

void saveLimit(){
  EEPROM.update(EEPROM_MAGIC_ADDR, EEPROM_MAGIC);
  EEPROM.update(EEPROM_LIMIT_ADDR, limitC);
}

void setup() {
  Serial.begin(9600);

  pinMode(PIN_CS, OUTPUT);
  digitalWrite(PIN_CS, HIGH);

  pinMode(PIN_MODE, INPUT_PULLUP);
  pinMode(PIN_THRESHOLD, INPUT_PULLUP);
  pinMode(PIN_GREEN, OUTPUT);
  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);

  SPI.begin();
  matrixBegin();

  if (EEPROM.read(EEPROM_MAGIC_ADDR) == EEPROM_MAGIC){
    uint8_t stored = EEPROM.read(EEPROM_LIMIT_ADDR);
    if (stored >= MIN_LIMIT && stored <= MAX_LIMIT && (stored - MIN_LIMIT) % STEP_LIMIT == 0){
      limitC = stored;
    }
  }

  setupTimer1();

  attachInterrupt(digitalPinToInterrupt(PIN_MODE), onModeEdge, FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_THRESHOLD), onLimitEdge, FALLING);

  temperatureC = readTemperature();
  buildMessage();

  Serial.println(F("HW4 ready: D2 display mode; D3 alarm limit 20..40 C"));
  Serial.print(F("Restored limit: ")); 
  Serial.println(limitC);
}

void loop() {
  uint32_t now = nowMs();
  bool modePending, limitPending;

  ATOMIC_BLOCK(ATOMIC_RESTORESTATE){
    modePending = modeEdge; modeEdge = false;
    limitPending = limitEdge; limitEdge = false;
  }

  // Confirm pin is still LOW, and debounce for 180 ms.
  if (modePending && digitalRead(PIN_MODE) == LOW && now - lastModeMs >= 180){
    lastModeMs = now;
    displayMode ^= 1;

    scrollColumn = 0;
    Serial.println(displayMode ? F("Display: bar") : F("Display: scrolling temperature"));
  }

  if (limitPending && digitalRead(PIN_THRESHOLD) == LOW && now - lastLimitMs >= 180){
    lastLimitMs = now;
    limitC = (limitC >= MAX_LIMIT) ? MIN_LIMIT : limitC + STEP_LIMIT;

    saveLimit(); // Never write EEPROM from an ISR.
    Serial.print(F("Saved alarm limit: ")); 
    Serial.println(limitC);
  }

  if (now - lastSampleMs >= 500){
    lastSampleMs = now;
    temperatureC = readTemperature();

    buildMessage();
    alarm = isnan(temperatureC) || temperatureC >= limitC;

    digitalWrite(PIN_GREEN, alarm ? LOW : HIGH);
    digitalWrite(PIN_RED, alarm ? HIGH : LOW);
  }
  if (now - lastScrollMs >= 120){
    lastScrollMs = now;
    updateMatrix();
  }

  if (now - lastStatusMs >= 1000){
    lastStatusMs = now;

    Serial.print(F("T=")); Serial.print(temperatureC, 1);
    Serial.print(F(" C; limit=")); Serial.print(limitC);
    Serial.print(F(" C; alarm=")); Serial.println(alarm ? F("ON") : F("OFF"));
  }

  // Audible alarm: brief chirp each second; tone() uses Timer2 on Uno.
  bool shouldSound = alarm && ((now % 1000UL) < 160UL);

  if (shouldSound != buzzerOn){
    buzzerOn = shouldSound;

    if (buzzerOn){
      tone(PIN_BUZZER, 1200);
    } else {
      noTone(PIN_BUZZER);
    }
  }
}
