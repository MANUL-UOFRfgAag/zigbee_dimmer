#ifndef ZIGBEE_MODE_ZCZR
#error "Выберите в настройках платы: Zigbee Mode -> Zigbee ZCZR (coordinator/router)"
#endif

#include "Zigbee.h"

// --- Пины для Seeed Studio XIAO ESP32-C6 ---
#define RF_SWITCH_POWER_PIN 3   // Питание антенного переключателя (LOW = вкл)
#define ANTENNA_SELECT_PIN  14  // Выбор антенны (LOW = встроенная, HIGH = внешняя U.FL)
#define STATUS_LED_PIN      15  // Встроенный жёлтый светодиод (инвертированный: LOW = горит)
#define BOOT_BUTTON_PIN     9   // Встроенная кнопка BOOT на плате (сброс Zigbee при удержании 5 с)

// --- Пины энкодера ---
#define ENCODER_CLK_PIN     D0  // Фаза A (CLK / S1)
#define ENCODER_DT_PIN      D1  // Фаза B (DT / S2)
#define ENCODER_SW_PIN      D2  // Кнопка энкодера (KEY / SW)

#define ZIGBEE_DIMMER_ENDPOINT 10

ZigbeeColorDimmableLight zbDimmer = ZigbeeColorDimmableLight(ZIGBEE_DIMMER_ENDPOINT);

// Текущее состояние диммера
bool lightState = false;
uint8_t lightLevel = 128;       // Яркость (0..255)
uint16_t colorTempMireds = 320; // Цветовая температура в миредах (153 = 6500K холодный .. 500 = 2000K тёплый)

// Переменные энкодера
int lastClkState = HIGH;
bool btnPressed = false;
bool rotatedWhilePressed = false;
unsigned long lastDebounceTime = 0;

// Переменные кнопки BOOT
unsigned long bootPressStart = 0;
bool bootHeld = false;

void updateStatusLed() {
  // На XIAO ESP32-C6 встроенный светодиод включается уровнем LOW
  digitalWrite(STATUS_LED_PIN, lightState ? LOW : HIGH);
}

// Коллбэк при управлении RGB / яркостью со стороны Zigbee-хаба
void onRgbChange(bool state, uint8_t red, uint8_t green, uint8_t blue, uint8_t level) {
  lightState = state;
  if (level > 0) {
    lightLevel = level;
  }
  updateStatusLed();
  Serial.printf("Хаб (RGB/Level): состояние=%s, яркость=%d\n", state ? "ВКЛ" : "ВЫКЛ", lightLevel);
}

// Коллбэк при управлении цветовой температурой со стороны Zigbee-хаба
void onTempChange(bool state, uint8_t level, uint16_t mireds) {
  lightState = state;
  if (level > 0) {
    lightLevel = level;
  }
  if (mireds >= 153 && mireds <= 500) {
    colorTempMireds = mireds;
  }
  updateStatusLed();
  Serial.printf("Хаб (Temp): состояние=%s, яркость=%d, температура=%d mireds\n", state ? "ВКЛ" : "ВЫКЛ", lightLevel, colorTempMireds);
}

// Функция идентификации (мигание при поиске устройства из хаба)
void onIdentify(uint16_t time) {
  if (time == 0) {
    updateStatusLed();
    return;
  }
  for (int i = 0; i < 4; i++) {
    digitalWrite(STATUS_LED_PIN, LOW);
    delay(150);
    digitalWrite(STATUS_LED_PIN, HIGH);
    delay(150);
  }
  updateStatusLed();
}

void setup() {
  Serial.begin(115200);
  delay(200);

  // 1. Обязательная активация встроенной керамической антенны на XIAO ESP32-C6
  pinMode(RF_SWITCH_POWER_PIN, OUTPUT);
  digitalWrite(RF_SWITCH_POWER_PIN, LOW); // Включить питание RF-переключателя
  delay(100);
  pinMode(ANTENNA_SELECT_PIN, OUTPUT);
  digitalWrite(ANTENNA_SELECT_PIN, LOW);  // Выбрать встроенную антенну

  // 2. Настройка светодиода и кнопок
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, HIGH); // Выключен при старте

  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  pinMode(ENCODER_CLK_PIN, INPUT_PULLUP);
  pinMode(ENCODER_DT_PIN, INPUT_PULLUP);
  pinMode(ENCODER_SW_PIN, INPUT_PULLUP);
  lastClkState = digitalRead(ENCODER_CLK_PIN);

  // 3. Обязательное указание роли ROUTER для ядра ESP32 4.0.0 ПЕРЕД добавлением эндпоинтов
  Zigbee.role(ZIGBEE_ROUTER);

  // 4. Настройка профиля диммера с поддержкой яркости и цветовой температуры
  zbDimmer.setManufacturerAndModel("SeeedStudio", "XIAO-C6-Dimmer");
  uint16_t capabilities = ZIGBEE_COLOR_CAPABILITY_X_Y | ZIGBEE_COLOR_CAPABILITY_COLOR_TEMP;
  zbDimmer.setLightColorCapabilities(capabilities);
  zbDimmer.setLightColorTemperatureRange(153, 500); // 6500K .. 2000K
  zbDimmer.onLightChangeRgb(onRgbChange);
  zbDimmer.onLightChangeTemp(onTempChange);
  zbDimmer.onIdentify(onIdentify);

  Zigbee.addEndpoint(&zbDimmer);

  Serial.println("Запуск Zigbee (Router)...");
  if (!Zigbee.begin()) {
    Serial.println("Ошибка запуска Zigbee! Перезагрузка...");
    delay(1000);
    ESP.restart();
  }

  Serial.println("Zigbee успешно запущен! Ожидание подключения к хабу...");

  // Быстрое мигание светодиода во время поиска сети Zigbee
  while (!Zigbee.connected()) {
    digitalWrite(STATUS_LED_PIN, !digitalRead(STATUS_LED_PIN));
    delay(200);
  }

  Serial.println("Устройство подключено к Zigbee-сети!");
  updateStatusLed();

  // Отправка начального состояния в хаб
  zbDimmer.setLightState(lightState);
  zbDimmer.setLightLevel(lightLevel);
  zbDimmer.setLightColorTemperature(colorTempMireds);
}

void loop() {
  // --- 1. Проверка удержания кнопки BOOT (GPIO 9) на 5 секунд для сброса Zigbee ---
  if (digitalRead(BOOT_BUTTON_PIN) == LOW) {
    if (!bootHeld) {
      bootHeld = true;
      bootPressStart = millis();
    } else if (millis() - bootPressStart >= 5000) {
      Serial.println("Сброс настроек Zigbee (Factory Reset)...");
      for (int i = 0; i < 6; i++) {
        digitalWrite(STATUS_LED_PIN, LOW);
        delay(100);
        digitalWrite(STATUS_LED_PIN, HIGH);
        delay(100);
      }
      Zigbee.factoryReset(true);
    }
  } else {
    bootHeld = false;
  }

  // --- 2. Обработка кнопки энкодера (D2) ---
  bool currentBtn = (digitalRead(ENCODER_SW_PIN) == LOW);
  if (currentBtn && !btnPressed && (millis() - lastDebounceTime > 50)) {
    btnPressed = true;
    rotatedWhilePressed = false;
    lastDebounceTime = millis();
  } else if (!currentBtn && btnPressed && (millis() - lastDebounceTime > 50)) {
    btnPressed = false;
    lastDebounceTime = millis();

    // Короткое нажатие без поворота -> Вкл / Выкл
    if (!rotatedWhilePressed) {
      lightState = !lightState;
      updateStatusLed();
      zbDimmer.setLightState(lightState);
      Serial.printf("Энкодер: свет %s\n", lightState ? "ВКЛЮЧЕН" : "ВЫКЛЮЧЕН");
    }
  }

  // --- 3. Обработка вращения энкодера (D0 / D1) ---
  int currentClkState = digitalRead(ENCODER_CLK_PIN);
  if (currentClkState != lastClkState && currentClkState == LOW) {
    int direction = (digitalRead(ENCODER_DT_PIN) != currentClkState) ? 1 : -1;

    if (btnPressed) {
      // Поворот с зажатой кнопкой -> регулировка цветовой температуры
      rotatedWhilePressed = true;
      int newTemp = (int)colorTempMireds - (direction * 15); // Вправо = холоднее (меньше mireds), влево = теплее
      colorTempMireds = constrain(newTemp, 153, 500);
      zbDimmer.setLightColorTemperature(colorTempMireds);
      Serial.printf("Энкодер (зажата кнопка): температура = %d mireds (~%d K)\n",
                    colorTempMireds, 1000000 / colorTempMireds);
    } else {
      // Обычный поворот -> регулировка яркости
      int newLevel = (int)lightLevel + (direction * 12);
      lightLevel = constrain(newLevel, 1, 255);
      if (!lightState) {
        lightState = true;
        updateStatusLed();
        zbDimmer.setLightState(true);
      }
      zbDimmer.setLightLevel(lightLevel);
      Serial.printf("Энкодер: яркость = %d / 255\n", lightLevel);
    }
  }
  lastClkState = currentClkState;

  delay(2);
}
