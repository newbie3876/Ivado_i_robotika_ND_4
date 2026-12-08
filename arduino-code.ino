#include <Arduino.h>
#include <SPI.h>
#include <EEPROM.h>
#include <math.h>
#include <string.h>

// PIN configuration:
const byte PIN_SENSOR = A0;
const byte PIN_GREEN = 4;
const byte PIN_RED = 5;
const byte PIN_BUTTON_MODE = 2;
const byte PIN_BUTTON_LIMIT = 3;
const byte PIN_BUZZER = 8;
const byte PIN_MATRIX_CS = 10;

// temperatūros nustatymai:

const float LOWER_LIMIT = 15.0;
int upperLimit = 35;

const byte limits[] = { 10, 15, 20, 25 };
const byte numberOfLimits = sizeof(limits) / sizeof(limits[0]);
const float ADC_REFERENCE = 5.00;

/* 
  BUZZER CONFIGURATION: 
  0 = Passive buzzer (tone), 
  1 = Active buzzer (HIGH / LOW)
*/
#define BUZZER_ACTIVE 0

// MAX7219 intensity: 0-15
// Recommended: 1-2
#define MATRIX_INTENSITY 1

// Matrix refresh interval:
const unsigned long MATRIX_INTERVAL = 250;

// Temperature measurement interval:
const unsigned long SENSOR_INTERVAL = 500;

// Serial output interval:
const unsigned long SERIAL_INTERVAL = 1000;

// Button debounce interval:
const unsigned long DEBOUNCE_INTERVAL = 35;

// bendrieji kintamieji:
float temperatureC = NAN;
int sensorADC = 0;
float sensorVoltage = 0;

bool alarmActive = false;
bool buzzerState = false;
bool outputsInitialized = false;

int displayMode = 0;

unsigned long lastSensorTime = 0;
unsigned long lastDisplayTime = 0;
unsigned long lastSerialTime = 0;

// mygtukų valdymas:
struct Button {
  byte pin;
  byte stableState;
  byte lastReading;

  unsigned long lastChange;
};

Button modeButton = {
  PIN_BUTTON_MODE, HIGH, HIGH, 0
};

Button limitButton = { 
  PIN_BUTTON_LIMIT, HIGH, HIGH, 0
};

bool buttonPressed(Button &button, unsigned long now){
  byte reading = digitalRead(button.pin);

  if (reading != button.lastReading){
    button.lastChange = now;
    button.lastReading = reading;
  }

  if (now - button.lastChange >= DEBOUNCE_INTERVAL){
    if (reading != button.stableState){
      button.stableState = reading;

      if (button.stableState == LOW){
        return true;
      }
    }
  }

  return false;
}

// 7. EEPROM atmintis:       
const int EEPROM_MAGIC_ADDRESS = 0;
const int EEPROM_LIMIT_ADDRESS = 1;
const byte EEPROM_MAGIC = 0xA7;

void saveLimit() {
  EEPROM.update(EEPROM_MAGIC_ADDRESS, EEPROM_MAGIC);
  EEPROM.update(EEPROM_LIMIT_ADDRESS, (byte)upperLimit);
}

void loadLimit() {
  if (EEPROM.read(EEPROM_MAGIC_ADDRESS) == EEPROM_MAGIC) {
    byte savedLimit = EEPROM.read(EEPROM_LIMIT_ADDRESS);

    for (byte i = 0; i < numberOfLimits; i++) {
      if (savedLimit == limits[i]) {
        upperLimit = savedLimit;
        return;
      }
    }
  }

  upperLimit = 35;
}

// LM35 temperatūros matavimas:
float readTemperature() {
  unsigned long total = 0;

  // Average 16 ADC measurements:
  for (byte i = 0; i < 16; i++){
    total += analogRead(PIN_SENSOR);
    delayMicroseconds(500);
  }

  sensorADC = total / 16;
  sensorVoltage = sensorADC * (ADC_REFERENCE / 1023.0);

  // Sensor error detection:
  if (sensorADC <= 1 || sensorADC >= 1022){
    return NAN;
  }

  // LM35: 10 mV = 1 degree Celsius
  return sensorVoltage * 100.0;
}

// MAX7219 valdymas:
// Cache of previously transmitted matrix rows:
byte previousRows[8] = {0};
bool matrixCacheValid = false;

// Single MAX7219 register write:
void matrixWrite(byte reg, byte data) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));

  digitalWrite(PIN_MATRIX_CS, LOW);
  SPI.transfer(reg);
  SPI.transfer(data);

  digitalWrite(PIN_MATRIX_CS, HIGH);
  SPI.endTransaction();
}

// Initialize MAX7219:
void matrixBegin() {
  matrixCacheValid = false;

  matrixWrite(0x0F, 0);  // Display test OFF
  matrixWrite(0x0C, 1);  // Normal operation
  matrixWrite(0x0B, 7);  // 8 rows
  matrixWrite(0x09, 0);  // No decode
  matrixWrite(0x0A, MATRIX_INTENSITY);

  // išvalo MAX7219 ekraną:
  for (byte i = 1; i <= 8; i++) {
    matrixWrite(i, 0);
    previousRows[i - 1] = 0;
  }

  matrixCacheValid = true;
}

/* 
  Optimized matrix update
  Only changed rows are transmitted.
  One SPI transaction is used for the entire update. 
*/
void matrixWriteRows(byte rows[8]) {
  bool changesDetected = false;

  for (byte i = 0; i < 8; i++) {
    if (!matrixCacheValid || rows[i] != previousRows[i]) {
      changesDetected = true;
      break;
    }
  }

  // No changes - no SPI communication needed:
  if (!changesDetected){
    return;
  }

  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));

  for (byte i = 0; i < 8; i++) {
    if (matrixCacheValid && rows[i] == previousRows[i]) {
      continue;
    }

    digitalWrite(PIN_MATRIX_CS, LOW);

    SPI.transfer(i + 1);
    SPI.transfer(rows[i]);

    digitalWrite(PIN_MATRIX_CS, HIGH);
    previousRows[i] = rows[i];
  }

  SPI.endTransaction();
  matrixCacheValid = true;
}

// skaičių atvaizdavimas:

const byte font[][3] PROGMEM = {
  {31,17,31}, // 0
  {0,31,0},   // 1
  {29,21,23}, // 2
  {21,21,31}, // 3
  {7,4,31},   // 4
  {23,21,29}, // 5
  {31,21,29}, // 6
  {1,1,31},   // 7
  {31,21,31}, // 8
  {23,21,31}, // 9
  {4,4,4},    // -
  {31,17,17}, // C
  {0,0,0}     // SPACE
};

byte getGlyph(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }

  if (c == '-') {
    return 10;
  }

  if (c == 'C') {
    return 11;
  }

  return 12;
}


// temperatūros išvedimas į ekraną:
char displayMessage[12] = " 23C ";

int messageLength = 5;
int scrollPosition = 0;


void buildMessage() {
  char newMessage[12];

  if (isnan(temperatureC)) {
    strcpy(newMessage, " --- ");
  } else {
    int value = constrain((int)round(temperatureC), 0, 99);
    snprintf(newMessage, sizeof(newMessage), " %02dC ", value);
  }

  // Reset scrolling only if the message changes:
  if (strcmp(displayMessage, newMessage) != 0){
    strcpy(displayMessage, newMessage);
    messageLength = strlen(displayMessage);
    scrollPosition = 0;
  }
}


byte getTextColumn(int position) {
  int character = position / 4;
  int column = position % 4;

  if (character >= messageLength || column == 3){
    return 0;
  }

  byte index = getGlyph(displayMessage[character]);
  return pgm_read_byte(&font[index][column]);
}

// MAX7219 vaizdo atnaujinimas:

void updateMatrix() {
  byte rows[8] = {0};

  if (displayMode == 0) {
    // SCROLLING TEMPERATURE TEXT:
    int cycle = messageLength * 4;

    for (int x = 0; x < 8; x++) {
      byte bits = getTextColumn((scrollPosition + x) % cycle);

      for (byte y = 0; y < 5; y++) {
        if (bits & (1 << (4 - y))) {
          rows[y + 1] |= (byte)(0x80 >> x);
        }
      }
    }

    scrollPosition++;

    if (scrollPosition >= cycle) {
      scrollPosition = 0;
    }
  } else {
    // GRAPHICAL TEMPERATURE BAR:
    if (!isnan(temperatureC)) {
      int height = constrain(
        (int)round(
          (temperatureC - LOWER_LIMIT) /
          (upperLimit - LOWER_LIMIT) * 8.0
        ), 
        0, 8
      );

      for (int y = 0; y < height; y++) {
        rows[7 - y] = 0xFF;
      }
    }
  }

  // Send only changed rows:
  matrixWriteRows(rows);
}

// LED AND BUZZER CONTROL:

void updateOutputs(unsigned long now) {
  bool newAlarm = isnan(temperatureC) || temperatureC < LOWER_LIMIT || temperatureC >= upperLimit;
  alarmActive = newAlarm;


  // Update LEDs only when their state changes:
  static bool previousAlarm = false;

  if (!outputsInitialized || alarmActive != previousAlarm) {
    if (alarmActive) {
      digitalWrite(PIN_GREEN, LOW);
      digitalWrite(PIN_RED, HIGH);
    } else {
      digitalWrite(PIN_GREEN, HIGH);
      digitalWrite(PIN_RED, LOW);
    }

    previousAlarm = alarmActive;
    outputsInitialized = true;
  }

  // Buzzer timing: 160 ms ON every 1000 ms
  bool soundNow = alarmActive && ((now % 1000UL) < 160UL);

  // Change buzzer state only when necessary:
  if (soundNow != buzzerState) {
    buzzerState = soundNow;

#if BUZZER_ACTIVE
    digitalWrite(PIN_BUZZER, buzzerState ? HIGH : LOW);

#else
    if (buzzerState) {
      tone(PIN_BUZZER, 1200);
    } else {
      noTone(PIN_BUZZER);
    }
#endif
  }
}

void printSerialStatus() {
  Serial.print("ADC = ");
  Serial.print(sensorADC);

  Serial.print(" | U = ");
  Serial.print(sensorVoltage, 3);

  Serial.print(" V | T = ");

  if (isnan(temperatureC)) {
    Serial.print("SENSOR ERROR");
  } else {
    Serial.print(temperatureC, 1);
    Serial.print(" C");
  }

  Serial.print(" | Lower = ");
  Serial.print(LOWER_LIMIT);

  Serial.print(" C | Upper = ");
  Serial.print(upperLimit);

  Serial.print(" C | Alarm = ");
  Serial.println(alarmActive ? "ON" : "OFF" );
}

void setup() {
  Serial.begin(9600);
  analogReference(DEFAULT);

  // Output pins:
  pinMode(PIN_GREEN, OUTPUT);
  pinMode(PIN_RED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);

  // Button pins:
  pinMode(PIN_BUTTON_MODE, INPUT_PULLUP);
  pinMode(PIN_BUTTON_LIMIT, INPUT_PULLUP);

  // MAX7219 SPI pins:
  pinMode(PIN_MATRIX_CS, OUTPUT);
  digitalWrite(PIN_MATRIX_CS, HIGH);
  SPI.begin();

  // Load saved temperature limit: 
  loadLimit();

  // Initialize matrix:
  matrixBegin();

  // Initial temperature measurement:
  temperatureC = readTemperature();

  buildMessage();
  updateOutputs(millis()); // initializes outputs

  // Serial startup information:
  Serial.println();

  Serial.print("Lower temperature limit: ");
  Serial.print(LOWER_LIMIT);

  Serial.println(" C");
  Serial.print("Upper temperature limit: ");

  Serial.print(upperLimit);
  Serial.println(" C");

  Serial.print("MAX7219 intensity: ");
  Serial.println(MATRIX_INTENSITY);

  Serial.println("Matrix normal operation: ON");
  Serial.println("System started.");
}


void loop() {
  unsigned long now = millis();

  // matricos atvaizdavimo režimo keitimas:
  if (buttonPressed(modeButton, now)) {
    displayMode = !displayMode;
    scrollPosition = 0;
    Serial.print("Display mode: ");

    if (displayMode == 0) {
      Serial.println("Temperature");
    } else {
      Serial.println("Temperature bar");
    }
  }


  // viršutinės temperatūros ribos nustatymas:
  if (buttonPressed(limitButton, now)) {
    int currentIndex = 0;

    for (byte i = 0; i < numberOfLimits; i++) {
      if (limits[i] == upperLimit) {
        currentIndex = i;
        break;
      }
    }

    currentIndex++;

    if (currentIndex >= numberOfLimits) {
      currentIndex = 0;
    }

    upperLimit = limits[currentIndex];
    saveLimit(); // saves new limit in EEPROM

    // iš karto atnaujina LED lemputes ir buzzer'į:
    updateOutputs(now);
    Serial.print("New upper limit: ");
    Serial.print(upperLimit);
    Serial.println(" C");
  }

  // temperatūros matavimas kas 500 ms:
  if (now - lastSensorTime >= SENSOR_INTERVAL) {
    lastSensorTime = now;
    temperatureC = readTemperature();
    buildMessage();
  }

  // MAX7219 atjaujinimas kas 250 ms:
  if (now - lastDisplayTime >= MATRIX_INTERVAL) {
    lastDisplayTime = now;
    updateMatrix();
  }

  updateOutputs(now);

  // 'serial monitor' atnaujinimas kas 1000 ms:
  if (now - lastSerialTime >= SERIAL_INTERVAL) {
    lastSerialTime = now;
    printSerialStatus();
  }
}
