/*
 * Zigbee Диммер с энкодером для Seeed Studio XIAO ESP32-C6
 *
 * Алгоритм работы:
 * - Устройство определяется в Zigbee-сети (ZHA / Zigbee2MQTT / Яндекс) как диммируемый светильник с температурой (ZigbeeColorDimmableLight).
 * - Короткое нажатие на энкодер: включение / выключение.
 * - Поворот энкодера: изменение яркости (0..255).
 * - Поворот с зажатой кнопкой энкодера: изменение цветовой температуры (теплый <-> холодный).
 * - Удержание встроенной кнопки BOOT (GPIO 9) на плате > 5 секунд: сброс настроек Zigbee (Factory Reset).
 *
 * Настройки компиляции в Arduino IDE / GitHub Actions:
 * - Board: XIAO_ESP32C6
 * - Zigbee mode: Zigbee ZCZR (coordinator/router)
 * - Partition Scheme: Zigbee 4MB with spiffs
 */

#include <Arduino.h>

#ifndef ZIGBEE_MODE_ZCZR
#error "Выберите режим Zigbee ZCZR (coordinator/router) в настройках платы!"
#endif

#include "Zigbee.h"

// Пины подключения энкодера на XIAO ESP32-C6
#define ENC_CLK D0
#define ENC_DT  D1
#define ENC_SW  D2

// Встроенная кнопка BOOT на плате XIAO ESP32-C6
#define BOOT_BTN 9

// Встроенный светодиод индикации на XIAO ESP32-C6 (активный LOW)
#define STATUS_LED 15

// Пины управления RF-переключателем антенны XIAO ESP32-C6
#define RF_SWITCH_POWER 3
#define RF_ANT_SELECT   14

// Настройки Zigbee Endpoint
#define ZIGBEE_DIMMER_ENDPOINT 10

ZigbeeColorDimmableLight zbDimmer = ZigbeeColorDimmableLight(ZIGBEE_DIMMER_ENDPOINT);

// Переменные состояния света
bool lightState = false;
uint8_t lightLevel = 128;        // Яркость (1..255)
uint16_t colorTempMireds = 320;  // Цветовая температура в майредах (153 = 6500K холодный, 500 = 2000K теплый)

const uint16_t MIN_MIREDS = 153; // ~6500K (холодный белый)
const uint16_t MAX_MIREDS = 500; // ~2000K (теплый белый)

// Шаг изменения при одном щелчке энкодера
const uint8_t BRIGHTNESS_STEP = 15;
const uint16_t TEMP_STEP = 25;

// Переменные для обработки энкодера и кнопки
int lastClkState = HIGH;
bool lastButtonState = HIGH;
unsigned long lastDebounceTime = 0;
bool rotatedWhilePressed = false;

// Переменные для обработки кнопки BOOT (сброс Zigbee)
bool lastBootState = HIGH;
unsigned long bootPressTime = 0;
unsigned long lastBootDebounceTime = 0;
bool resetTriggered = false;

const unsigned long DEBOUNCE_DELAY = 40;
const unsigned long RESET_HOLD_TIME = 5000;

// Синхронизация состояния с Zigbee-хабом
void updateZigbeeState() {
  zbDimmer.setLightState(lightState);
  zbDimmer.setLightLevel(lightLevel);
  zbDimmer.setLightColorTemperature(colorTempMireds);
  
  // Индикация встроенным светодиодом (светится, когда диммер включен)
  digitalWrite(STATUS_LED, lightState ? LOW : HIGH);
  
  Serial.printf("[Zigbee Update] Состояние: %s | Яркость: %d | Температура: %d mireds (~%d K)\n",
                lightState ? "ВКЛ" : "ВЫКЛ",
                lightLevel,
                colorTempMireds,
                1000000 / colorTempMireds);
}

// Обратный вызов (Callback) при изменении цвета/температуры со стороны хаба
void onZigbeeColorChange(bool state, uint8_t red, uint8_t green, uint8_t blue, uint8_t level, uint16_t mireds, esp_zb_zcl_color_color_mode_t color_mode) {
  lightState = state;
  if (level > 0) {
    lightLevel = level;
  }
  if (mireds >= MIN_MIREDS && mireds <= MAX_MIREDS) {
    colorTempMireds = mireds;
  }
  digitalWrite(STATUS_LED, lightState ? LOW : HIGH);
  
  Serial.printf("[Hub Command] Состояние: %s | Яркость: %d | Температура: %d mireds\n",
                lightState ? "ВКЛ" : "ВЫКЛ", lightLevel, colorTempMireds);
}

// Обратный вызов для функции поиска устройства (Identify) из хаба
void onIdentify(uint16_t time) {
  if (time == 0) {
    digitalWrite(STATUS_LED, lightState ? LOW : HIGH);
    return;
  }
  digitalWrite(STATUS_LED, !digitalRead(STATUS_LED));
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n--- Запуск Zigbee Диммера XIAO ESP32-C6 ---");

  // 1. Обязательная активация встроенной керамической антенны XIAO ESP32-C6
  pinMode(RF_SWITCH_POWER, OUTPUT);
  digitalWrite(RF_SWITCH_POWER, LOW);   // Включаем питание RF-переключателя
  delay(50);
  pinMode(RF_ANT_SELECT, OUTPUT);
  digitalWrite(RF_ANT_SELECT, LOW);     // LOW = встроенная керамическая антенна (HIGH = внешняя U.FL)

  // 2. Инициализация пинов энкодера, кнопки BOOT и светодиода
  pinMode(ENC_CLK, INPUT_PULLUP);
  pinMode(ENC_DT, INPUT_PULLUP);
  pinMode(ENC_SW, INPUT_PULLUP);
  pinMode(BOOT_BTN, INPUT_PULLUP);
  pinMode(STATUS_LED, OUTPUT);
  digitalWrite(STATUS_LED, HIGH); // Выключен по умолчанию

  lastClkState = digitalRead(ENC_CLK);

  // 3. Настройка параметров Zigbee-устройства
  zbDimmer.setManufacturerAndModel("SeeedStudio", "XIAO_C6_RotaryDimmer");
  zbDimmer.setPowerSource(ZB_POWER_SOURCE_MAINS);
  
  // Ограничиваем диапазон цветовой температуры для корректного отображения шкалы в хабе
  zbDimmer.setLightColorTemperatureRange(MIN_MIREDS, MAX_MIREDS);
  
  // Регистрация обработчиков команд от хаба
  zbDimmer.onLightChange(onZigbeeColorChange);
  zbDimmer.onIdentify(onIdentify);

  // Добавляем Endpoint в стек Zigbee
  Zigbee.addEndpoint(&zbDimmer);

  // Запускаем Zigbee в режиме Роутера (ZIGBEE_ROUTER) — лучше всего определяется хабами
  Serial.println("Инициализация стека Zigbee (Router)...");
  if (!Zigbee.begin(ZIGBEE_ROUTER)) {
    Serial.println("Ошибка запуска Zigbee! Перезагрузка...");
    delay(1000);
    ESP.restart();
  }

  Serial.println("Поиск сети Zigbee (включите Permit Join на хабе)...");
  while (!Zigbee.connected()) {
    digitalWrite(STATUS_LED, LOW);
    delay(150);
    digitalWrite(STATUS_LED, HIGH);
    delay(150);
    Serial.print(".");
  }

  Serial.println("\nУспешно подключено к сети Zigbee!");
  
  // Отправляем начальное состояние на хаб после подключения
  delay(500);
  updateZigbeeState();
}

void loop() {
  unsigned long currentMillis = millis();

  // --- Обработка встроенной кнопки BOOT (GPIO 9) для сброса Zigbee ---
  bool bootReading = digitalRead(BOOT_BTN);

  if (bootReading != lastBootState) {
    lastBootDebounceTime = currentMillis;
  }

  if ((currentMillis - lastBootDebounceTime) > DEBOUNCE_DELAY) {
    static bool stableBootState = HIGH;

    if (bootReading != stableBootState) {
      stableBootState = bootReading;

      if (stableBootState == LOW) {
        bootPressTime = currentMillis;
        resetTriggered = false;
      }
    }

    if (stableBootState == LOW && !resetTriggered) {
      if ((currentMillis - bootPressTime) >= RESET_HOLD_TIME) {
        resetTriggered = true;
        Serial.println("Сброс настроек Zigbee (Factory Reset) по кнопке BOOT...");
        for (int i = 0; i < 6; i++) {
          digitalWrite(STATUS_LED, i % 2);
          delay(100);
        }
        Zigbee.factoryReset();
      }
    }
  }
  lastBootState = bootReading;

  // --- Обработка кнопки энкодера (ENC_SW) ---
  bool reading = digitalRead(ENC_SW);

  if (reading != lastButtonState) {
    lastDebounceTime = currentMillis;
  }

  if ((currentMillis - lastDebounceTime) > DEBOUNCE_DELAY) {
    static bool stableButtonState = HIGH;

    if (reading != stableButtonState) {
      stableButtonState = reading;

      if (stableButtonState == LOW) {
        // Кнопка нажата
        rotatedWhilePressed = false;
      } else {
        // Кнопка отпущена
        // Переключаем свет только если во время удержания не крутили энкодер
        if (!rotatedWhilePressed) {
          lightState = !lightState;
          if (lightState && lightLevel == 0) {
            lightLevel = 128;
          }
          updateZigbeeState();
        }
      }
    }
  }
  lastButtonState = reading;

  // --- Обработка вращения энкодера (ENC_CLK / ENC_DT) ---
  int currentClkState = digitalRead(ENC_CLK);
  if (currentClkState != lastClkState && currentClkState == LOW) {
    // Определяем направление вращения
    int direction = (digitalRead(ENC_DT) != currentClkState) ? 1 : -1;
    bool isButtonPressed = (digitalRead(ENC_SW) == LOW);

    if (isButtonPressed) {
      // Режим 1: Зажатый поворот -> Цветовая температура
      rotatedWhilePressed = true;
      if (!lightState) {
        lightState = true; // Автоматически включаем при настройке
      }

      int newTemp = (int)colorTempMireds + (direction * TEMP_STEP);
      colorTempMireds = constrain(newTemp, MIN_MIREDS, MAX_MIREDS);
      updateZigbeeState();
    } else {
      // Режим 2: Обычный поворот -> Яркость
      int newLevel = (int)lightLevel + (direction * BRIGHTNESS_STEP);
      newLevel = constrain(newLevel, 0, 255);
      lightLevel = (uint8_t)newLevel;

      if (lightLevel > 0 && !lightState) {
        lightState = true;
      } else if (lightLevel == 0 && lightState) {
        lightState = false;
      }
      updateZigbeeState();
    }
  }
  lastClkState = currentClkState;

  delay(1);
}
