#include <Arduino.h>

#ifndef ZIGBEE_MODE_ZCZR
#error "Выберите режим Zigbee ZCZR (coordinator/router) в настройках платы!"
#endif

#include "Zigbee.h"

// Настройка пинов Seeed Studio XIAO ESP32-C6
#define RF_SWITCH_POWER_PIN 3   // Питание RF-переключателя антенны
#define RF_ANTENNA_SELECT_PIN 14 // Выбор антенны: LOW = встроенная, HIGH = внешняя U.FL
#define STATUS_LED_PIN 15       // Встроенный желтый светодиод XIAO ESP32-C6
#define BOOT_BUTTON_PIN 9       // Встроенная кнопка BOOT для сброса привязки Zigbee

// Пины подключения энкодера
#define ENC_CLK_PIN D0
#define ENC_DT_PIN  D1
#define ENC_SW_PIN  D2

#define ZIGBEE_LIGHT_ENDPOINT 10

ZigbeeColorDimmableLight zbDimmer = ZigbeeColorDimmableLight(ZIGBEE_LIGHT_ENDPOINT);

// Текущее состояние диммера
bool lightState = false;
uint8_t lightLevel = 128;       // Яркость: 1..255
uint16_t colorTempMireds = 326; // Цветовая температура: 153 (6500K холодный) .. 500 (2000K теплый)

// Переменные энкодера
int lastClkState = HIGH;
unsigned long lastStepTime = 0;

// Переменные кнопки энкодера
bool swPressed = false;
bool rotatedWhilePressed = false;
unsigned long lastButtonDebounce = 0;

// Переменные кнопки BOOT (сброс Zigbee при удержании > 5 сек)
unsigned long bootPressStart = 0;
bool bootHolding = false;

// Перевод цветовой температуры (mireds) в RGB для синхронизации с хабом
void miredsToRGB(uint16_t mireds, uint8_t &r, uint8_t &g, uint8_t &b) {
  uint16_t kelvin = 1000000UL / constrain(mireds, 153, 500);
  // Теплый свет (2000K) -> больше красного/зеленого; холодный (6500K) -> больше синего
  r = 255;
  g = constrain(map(kelvin, 2000, 6500, 145, 245), 145, 255);
  b = constrain(map(kelvin, 2000, 6500, 40, 255), 40, 255);
}

void updateStatusLed() {
  // На XIAO ESP32-C6 светодиод GPIO 15 активен при LOW
  digitalWrite(STATUS_LED_PIN, lightState ? LOW : HIGH);
}

// Обработчик команд от Zigbee-хаба (включение, яркость, цвет)
void onZigbeeLightChange(bool state, uint8_t red, uint8_t green, uint8_t blue, uint8_t level) {
  lightState = state;
  if (level > 0) {
    lightLevel = level;
  }
  updateStatusLed();
  Serial.printf("[Zigbee] Состояние: %s | Яркость: %u | RGB: (%u, %u, %u)\n",
                lightState ? "ВКЛ" : "ВЫКЛ", lightLevel, red, green, blue);
}

void onIdentify(uint16_t time) {
  for (uint16_t i = 0; i < time * 2; i++) {
    digitalWrite(STATUS_LED_PIN, !digitalRead(STATUS_LED_PIN));
    delay(250);
  }
  updateStatusLed();
}

void setup() {
  Serial.begin(115200);

  // 1. Включаем встроенную керамическую антенну на XIAO ESP32-C6
  pinMode(RF_SWITCH_POWER_PIN, OUTPUT);
  digitalWrite(RF_SWITCH_POWER_PIN, LOW);
  delay(50);
  pinMode(RF_ANTENNA_SELECT_PIN, OUTPUT);
  digitalWrite(RF_ANTENNA_SELECT_PIN, LOW);

  // 2. Инициализация светодиода и кнопок
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, HIGH); // Выключен при старте

  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  pinMode(ENC_CLK_PIN, INPUT_PULLUP);
  pinMode(ENC_DT_PIN, INPUT_PULLUP);
  pinMode(ENC_SW_PIN, INPUT_PULLUP);
  lastClkState = digitalRead(ENC_CLK_PIN);

  // 3. Настройка Zigbee-диммера
  zbDimmer.setManufacturerAndModel("DIY", "XIAO_C6_Zigbee_Dimmer");
  zbDimmer.onLightChange(onZigbeeLightChange);
  zbDimmer.onIdentify(onIdentify);

  Zigbee.addEndpoint(&zbDimmer);

  Serial.println("Запуск Zigbee (Router)...");
  if (!Zigbee.begin()) {
    Serial.println("Ошибка запуска Zigbee! Перезагрузка...");
    delay(1000);
    ESP.restart();
  }

  Serial.println("Ожидание подключения к Zigbee-сети...");
  while (!Zigbee.connected()) {
    digitalWrite(STATUS_LED_PIN, !digitalRead(STATUS_LED_PIN));
    delay(200);
  }

  Serial.println("Успешно подключено к Zigbee!");
  updateStatusLed();

  // Синхронизируем начальное состояние с хабом
  uint8_t r, g, b;
  miredsToRGB(colorTempMireds, r, g, b);
  zbDimmer.setLightColor(r, g, b);
  zbDimmer.setLightLevel(lightLevel);
  zbDimmer.setLightState(lightState);
}

void loop() {
  unsigned long now = millis();

  // --- 1. Проверка кнопки BOOT (сброс Zigbee при удержании > 5 сек) ---
  if (digitalRead(BOOT_BUTTON_PIN) == LOW) {
    if (!bootHolding) {
      bootHolding = true;
      bootPressStart = now;
    } else if (now - bootPressStart >= 5000) {
      Serial.println("Сброс настроек Zigbee (Factory Reset)...");
      for (int i = 0; i < 6; i++) {
        digitalWrite(STATUS_LED_PIN, LOW);
        delay(100);
        digitalWrite(STATUS_LED_PIN, HIGH);
        delay(100);
      }
      Zigbee.factoryReset();
    }
  } else {
    bootHolding = false;
  }

  // --- 2. Обработка нажатия кнопки энкодера (ВКЛ / ВЫКЛ) ---
  bool currentSwState = (digitalRead(ENC_SW_PIN) == LOW);
  if (currentSwState != swPressed && (now - lastButtonDebounce > 40)) {
    lastButtonDebounce = now;
    swPressed = currentSwState;

    if (swPressed) {
      // Начали нажимать кнопку
      rotatedWhilePressed = false;
    } else {
      // Отпустили кнопку: переключаем свет, только если во время удержания не крутили энкодер
      if (!rotatedWhilePressed) {
        lightState = !lightState;
        updateStatusLed();
        zbDimmer.setLightState(lightState);
        Serial.printf("[Энкодер] Свет: %s\n", lightState ? "ВКЛ" : "ВЫКЛ");
      }
    }
  }

  // --- 3. Обработка вращения энкодера (Яркость или Цветовая температура) ---
  int currentClkState = digitalRead(ENC_CLK_PIN);
  if (currentClkState != lastClkState && currentClkState == LOW) {
    if (now - lastStepTime > 15) {
      lastStepTime = now;
      int direction = (digitalRead(ENC_DT_PIN) != currentClkState) ? 1 : -1;

      if (swPressed) {
        // Зажатый поворот -> Цветовая температура (153..500 mireds)
        rotatedWhilePressed = true;
        int newTemp = (int)colorTempMireds - (direction * 20);
        colorTempMireds = constrain(newTemp, 153, 500);

        uint8_t r, g, b;
        miredsToRGB(colorTempMireds, r, g, b);
        zbDimmer.setLightColor(r, g, b);

        uint16_t kelvin = 1000000UL / colorTempMireds;
        Serial.printf("[Энкодер] Цветовая температура: %u K (%u mireds)\n", kelvin, colorTempMireds);
      } else {
        // Обычный поворот -> Яркость (1..255)
        if (!lightState && direction > 0) {
          lightState = true;
          zbDimmer.setLightState(true);
          updateStatusLed();
        }
        int newLevel = (int)lightLevel + (direction * 15);
        lightLevel = constrain(newLevel, 1, 255);
        zbDimmer.setLightLevel(lightLevel);
        Serial.printf("[Энкодер] Яркость: %u / 255\n", lightLevel);
      }
    }
  }
  lastClkState = currentClkState;
}
