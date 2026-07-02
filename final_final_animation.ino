#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include "esp_system.h"

/* =========================================================
   OLED CONFIG
========================================================= */
#define SCREEN_WIDTH   128
#define SCREEN_HEIGHT  64
#define OLED_ADDR      0x3C

Adafruit_SSD1306 display(
  SCREEN_WIDTH,
  SCREEN_HEIGHT,
  &Wire,
  -1
);

/* =========================================================
   SENSOR PINS
========================================================= */
const uint8_t upperPins[3] = {18, 19, 23};

#define LOWER_PIN 5

/* =========================================================
   RESET BUTTON
========================================================= */
#define RESET_BUTTON 4

/* =========================================================
   BATTERY
========================================================= */
#define BATTERY_PIN 34

float batteryVoltage = 0;

/* =========================================================
   GSM
========================================================= */
#define GSM_RX 16
#define GSM_TX 17

HardwareSerial gsm(2);

/* =========================================================
   STORAGE
========================================================= */
Preferences prefs;

/* =========================================================
   THINGSPEAK
========================================================= */
#define THINGSPEAK_API_KEY "K20X4GRBZ2VXUT9O"
#define THINGSPEAK_URL     "http://api.thingspeak.com/update"

const unsigned long tsInterval = 16000;

unsigned long lastUploadTime = 0;

/* =========================================================
   COUNT
========================================================= */
volatile long count = 0;

long prevCount = -1;

/* =========================================================
   DISPLAY / SIGNAL
========================================================= */
int signalBars = 0;

unsigned long lastDisplayUpdate = 0;
unsigned long lastSignalUpdate  = 0;

/* =========================================================
   GSM FLAGS
========================================================= */
volatile bool gsmBusy = false;

/* =========================================================
   LATEST DATA SYSTEM
========================================================= */
volatile long latestDataToUpload = 0;

volatile bool uploadPending = false;

SemaphoreHandle_t uploadMutex;

/* =========================================================
   SENSOR STATE
========================================================= */
bool upperFlag = false;
bool lowerFlag = false;

bool prevUpper = false;
bool prevLower = false;

unsigned long upperTime = 0;
unsigned long lowerTime = 0;

const unsigned long triggerWindow = 500;

/* =========================================================
   FREERTOS
========================================================= */
TaskHandle_t sensorTaskHandle;
TaskHandle_t uploadTaskHandle;

/* =========================================================
   FUNCTION DECLARATIONS
========================================================= */
void checkSensors();

void updateDisplay();

void updateSignal();

bool sendToThingSpeak(long value);

/* =========================================================
   INSECT ANIMATION
========================================================= */

void drawInsect(int x, int y) {

  // body
  display.fillCircle(x, y, 2, WHITE);

  // wings
  display.drawCircle(x - 3, y - 2, 2, WHITE);
  display.drawCircle(x + 3, y - 2, 2, WHITE);

  // antenna
  display.drawLine(x, y - 3, x - 2, y - 5, WHITE);
  display.drawLine(x, y - 3, x + 2, y - 5, WHITE);

  // legs
  display.drawLine(x - 2, y + 1, x - 4, y + 3, WHITE);
  display.drawLine(x + 2, y + 1, x + 4, y + 3, WHITE);
}

void bootAnimation() {

  for (int i = -10; i < 138; i++) {

    display.clearDisplay();

    int flyY =
      28 + sin(i * 0.15) * 10;

    drawInsect(i, flyY);

    display.setTextSize(1);

    display.setCursor(18, 54);

    display.print("SYSTEM BOOTING");

    display.display();

    vTaskDelay(
      30 / portTICK_PERIOD_MS
    );
  }

  // loading animation
  for (int j = 0; j < 3; j++) {

    display.clearDisplay();

    display.setTextSize(2);

    display.setCursor(10, 22);

    display.print("LOADING");

    for (int d = 0; d <= j; d++) {

      display.fillCircle(
        102 + d * 6,
        38,
        2,
        WHITE
      );
    }

    display.display();

    vTaskDelay(
      400 / portTICK_PERIOD_MS
    );
  }
}

/* =========================================================
   RESET FLAGS
========================================================= */
void resetFlags() {

  upperFlag = false;

  lowerFlag = false;
}

/* =========================================================
   BATTERY
========================================================= */
void readBattery() {

  int raw =
    analogRead(BATTERY_PIN);

  float adc =
    raw * (3.3 / 4095.0);

  batteryVoltage =
    (adc * 2.0) * 1.05;
}

/* =========================================================
   NETWORK CHECK
========================================================= */
bool isNetworkAvailable() {

  while (gsm.available()) {
    gsm.read();
  }

  gsm.println("AT+CREG?");

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  String response = "";

  while (gsm.available()) {

    response +=
      (char)gsm.read();
  }

  Serial.println(
    "CREG: " + response
  );

  return (
    response.indexOf(",1") != -1 ||
    response.indexOf(",5") != -1
  );
}

/* =========================================================
   SIGNAL UPDATE
========================================================= */
void updateSignal() {

  if (gsmBusy) return;

  if (
    millis()
    - lastSignalUpdate
    < 5000
  ) return;

  lastSignalUpdate =
    millis();

  if (!isNetworkAvailable()) {

    signalBars = 0;

    return;
  }

  while (gsm.available()) {
    gsm.read();
  }

  gsm.println("AT+CSQ");

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  String response = "";

  while (gsm.available()) {

    response +=
      (char)gsm.read();
  }

  int idx =
    response.indexOf("+CSQ:");

  if (idx == -1) {

    signalBars = 0;

    return;
  }

  int comma =
    response.indexOf(",", idx);

  int rssi =
    response.substring(
      idx + 6,
      comma
    ).toInt();

  if (rssi == 99 || rssi <= 0)
    signalBars = 0;
  else if (rssi <= 10)
    signalBars = 1;
  else if (rssi <= 15)
    signalBars = 2;
  else if (rssi <= 20)
    signalBars = 3;
  else
    signalBars = 4;
}

/* =========================================================
   DISPLAY
========================================================= */
void updateDisplay() {

  readBattery();

  display.clearDisplay();

  display.setTextSize(2);

  display.setCursor(0, 0);

  display.print("Count");

  display.setTextSize(3);

  display.setCursor(0, 22);

  display.print(count);

  /* SIGNAL ICON */
  int x = 100;

  int base = 18;

  if (signalBars == 0) {

    display.drawLine(
      x,
      base - 10,
      x + 12,
      base,
      WHITE
    );

    display.drawLine(
      x + 12,
      base - 10,
      x,
      base,
      WHITE
    );

  } else {

    for (
      int i = 0;
      i < signalBars;
      i++
    ) {

      int h =
        (i + 1) * 3;

      display.fillRect(
        x + (i * 4),
        base - h,
        3,
        h,
        WHITE
      );
    }
  }

  /* BATTERY */
  display.setTextSize(1);

  display.setCursor(0, 54);

  display.print(
    batteryVoltage,
    2
  );

  display.print("V");

  display.display();
}

/* =========================================================
   SENSOR LOGIC
========================================================= */
void checkSensors() {

  int upperCount = 0;

  for (int i = 0; i < 3; i++) {

    if (
      digitalRead(
        upperPins[i]
      ) == LOW
    ) {

      upperCount++;
    }
  }

  bool upperBlocked =
    (upperCount > 0);

  bool lowerBlocked =
    (
      digitalRead(
        LOWER_PIN
      ) == LOW
    );

  /* UPPER */
  if (
    upperBlocked &&
    !prevUpper
  ) {

    upperFlag = true;

    upperTime = millis();
  }

  /* LOWER */
  if (
    lowerBlocked &&
    !prevLower
  ) {

    lowerFlag = true;

    lowerTime = millis();
  }

  /* ENTRY */
  if (
    upperFlag &&
    lowerFlag
  ) {

    if (
      lowerTime > upperTime &&
      (
        lowerTime
        - upperTime
        <= triggerWindow
      )
    ) {

      count++;

      Serial.println("ENTRY");

      resetFlags();
    }
  }

  /* EXIT */
  if (
    upperFlag &&
    lowerFlag
  ) {

    if (
      upperTime > lowerTime &&
      (
        upperTime
        - lowerTime
        <= triggerWindow
      )
    ) {

      if (count > 0) {
        count--;
      }

      Serial.println("EXIT");

      resetFlags();
    }
  }

  prevUpper = upperBlocked;

  prevLower = lowerBlocked;

  /* COUNT CHANGED */
  if (count != prevCount) {

    prevCount = count;

    prefs.putLong(
      "count",
      count
    );

    Serial.print("COUNT = ");

    Serial.println(count);

    xSemaphoreTake(
      uploadMutex,
      portMAX_DELAY
    );

    latestDataToUpload = count;

    uploadPending = true;

    xSemaphoreGive(uploadMutex);
  }
}

/* =========================================================
   THINGSPEAK UPLOAD
========================================================= */
bool sendToThingSpeak(long value) {

  if (gsmBusy)
    return false;

  if (!isNetworkAvailable()) {

    Serial.println(
      "NO NETWORK"
    );

    return false;
  }

  gsmBusy = true;

  Serial.print(
    "UPLOADING: "
  );

  Serial.println(value);

  while (gsm.available()) {
    gsm.read();
  }

  /* GPRS */
  gsm.println(
    "AT+SAPBR=3,1,\"CONTYPE\",\"GPRS\""
  );

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  gsm.println(
    "AT+SAPBR=3,1,\"APN\",\"airtelgprs.com\""
  );

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  gsm.println("AT+SAPBR=1,1");

  vTaskDelay(
    1500 / portTICK_PERIOD_MS
  );

  /* HTTP */
  gsm.println("AT+HTTPINIT");

  vTaskDelay(
    300 / portTICK_PERIOD_MS
  );

  gsm.println(
    "AT+HTTPPARA=\"CID\",1"
  );

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  /* URL */
  String url =
    String(THINGSPEAK_URL) +
    "?api_key=" +
    THINGSPEAK_API_KEY +
    "&field1=" +
    String(value);

  gsm.print(
    "AT+HTTPPARA=\"URL\",\""
  );

  gsm.print(url);

  gsm.println("\"");

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  /* SEND */
  gsm.println("AT+HTTPACTION=0");

  unsigned long start =
    millis();

  bool success = false;

  while (
    millis() - start < 8000
  ) {

    if (gsm.available()) {

      String r =
        gsm.readStringUntil('\n');

      r.trim();

      Serial.println(r);

      if (
        r.indexOf(
          "+HTTPACTION:"
        ) >= 0
      ) {

        success = true;

        break;
      }
    }

    vTaskDelay(
      10 / portTICK_PERIOD_MS
    );
  }

  /* CLOSE */
  gsm.println("AT+HTTPTERM");

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  gsm.println("AT+SAPBR=0,1");

  vTaskDelay(
    200 / portTICK_PERIOD_MS
  );

  gsmBusy = false;

  return success;
}

/* =========================================================
   SENSOR TASK
========================================================= */
void sensorTask(
  void *pvParameters
) {

  while (true) {

    checkSensors();

    updateSignal();

    /* RESET BUTTON */
    if (
      digitalRead(
        RESET_BUTTON
      ) == LOW
    ) {

      count = 0;

      prevCount = -1;

      prefs.putLong(
        "count",
        count
      );

      xSemaphoreTake(
        uploadMutex,
        portMAX_DELAY
      );

      latestDataToUpload = count;

      uploadPending = true;

      xSemaphoreGive(uploadMutex);

      updateDisplay();

      vTaskDelay(
        500 /
        portTICK_PERIOD_MS
      );
    }

    /* OLED REFRESH */
    if (
      millis()
      - lastDisplayUpdate
      >= 1000
    ) {

      updateDisplay();

      lastDisplayUpdate =
        millis();
    }

    vTaskDelay(
      5 /
      portTICK_PERIOD_MS
    );
  }
}

/* =========================================================
   UPLOAD TASK
========================================================= */
void uploadTask(
  void *pvParameters
) {

  while (true) {

    if (
      !gsmBusy &&
      uploadPending &&
      millis()
      - lastUploadTime
      >= tsInterval
    ) {

      long value;

      xSemaphoreTake(
        uploadMutex,
        portMAX_DELAY
      );

      value =
        latestDataToUpload;

      xSemaphoreGive(
        uploadMutex
      );

      bool ok =
        sendToThingSpeak(value);

      if (ok) {

        Serial.print(
          "UPLOAD OK: "
        );

        Serial.println(value);

        xSemaphoreTake(
          uploadMutex,
          portMAX_DELAY
        );

        if (
          latestDataToUpload
          == value
        ) {

          uploadPending = false;
        }

        xSemaphoreGive(
          uploadMutex
        );

      } else {

        Serial.print(
          "UPLOAD FAILED: "
        );

        Serial.println(value);
      }

      lastUploadTime =
        millis();
    }

    vTaskDelay(
      100 /
      portTICK_PERIOD_MS
    );
  }
}

/* =========================================================
   SETUP
========================================================= */
void setup() {

  Serial.begin(115200);

  Serial.println(
    "\nSYSTEM START"
  );

  /* SENSOR PINS */
  for (int i = 0; i < 3; i++) {

    pinMode(
      upperPins[i],
      INPUT_PULLUP
    );
  }

  pinMode(
    LOWER_PIN,
    INPUT_PULLUP
  );

  /* RESET BUTTON */
  pinMode(
    RESET_BUTTON,
    INPUT_PULLUP
  );

  /* BATTERY */
  analogSetPinAttenuation(
    BATTERY_PIN,
    ADC_11db
  );

  /* OLED */
  Wire.begin();

  display.begin(
    SSD1306_SWITCHCAPVCC,
    OLED_ADDR
  );

  display.setTextColor(
    SSD1306_WHITE
  );

  /* BOOT ANIMATION */
  bootAnimation();

  /* STORAGE */
  prefs.begin(
    "counter",
    false
  );

  /* RESET DETECTION */
  esp_reset_reason_t reason =
    esp_reset_reason();

  if (
    reason == ESP_RST_POWERON ||
    reason == ESP_RST_EXT
  ) {

    count = 0;

    prefs.putLong(
      "count",
      count
    );

  } else {

    count =
      prefs.getLong(
        "count",
        0
      );
  }

  prevCount = count;

  /* GSM */
  gsm.begin(
    9600,
    SERIAL_8N1,
    GSM_RX,
    GSM_TX
  );

  vTaskDelay(
    3000 /
    portTICK_PERIOD_MS
  );

  gsm.println("AT");

  vTaskDelay(
    1000 /
    portTICK_PERIOD_MS
  );

  /* MUTEX */
  uploadMutex =
    xSemaphoreCreateMutex();

  updateSignal();

  updateDisplay();

  /* INITIAL VALUE */
  latestDataToUpload =
    count;

  uploadPending = true;

  /* SENSOR TASK */
  xTaskCreatePinnedToCore(
    sensorTask,
    "SensorTask",
    16000,
    NULL,
    2,
    &sensorTaskHandle,
    1
  );

  /* UPLOAD TASK */
  xTaskCreatePinnedToCore(
    uploadTask,
    "UploadTask",
    16000,
    NULL,
    1,
    &uploadTaskHandle,
    0
  );
}

/* =========================================================
   LOOP
========================================================= */
void loop() {

  vTaskDelay(
    portMAX_DELAY
  );
}