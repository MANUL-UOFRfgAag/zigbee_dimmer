#include <Arduino.h>

// Принудительно задаем режим Zigbee Coordinator/Router
#define ZIGBEE_MODE_ZCZR

#include "Zigbee.h"

// Пины подключения энкодера для Seeed Studio XIAO ESP32-C6
#define ENC_CLK D0
#define ENC_DT  D1
#define ENC_SW  D2

#define SWITCH_ENDPOINT_NUMBER 5

ZigbeeColorDimmerSwitch zbSwitch = ZigbeeColorDimmerSwitch(SWITCH_ENDPOINT_NUMBER);

// Переменные состояния
int lastClkState;
bool buttonPressed = false;
bool rotatedWhilePressed = false;
unsigned long lastDebounceTime = 0;
unsigned long buttonPressTime = 0;

// Текущая температура свечения: 0 (самый теплый) ... 100 (самый холодный)
int colorTempPercent = 50; 

// Преобразование процента температуры (0..100) в RGB и отправка в Zigbee
void updateColorTemperature(int temp) {
  temp = constrain(temp, 0, 100);
  // 0%   -> Теплый свет: R=255, G=160, B=60
  // 100% -> Холодный свет: R=210, G=230, B=255
  uint8_t r = map(temp, 0, 100, 255, 210);
  uint8_t g = map(temp, 0, 100, 160, 230);
  uint8_t b = map(temp, 0, 100, 60,  255);

  zbSwitch.setLightColor(r, g, b);
  Serial.printf("Температура свечения: %d%% (RGB: %d, %d, %d)\n", temp, r, g, b);
}

void setup() {
  Serial.begin(115200);

  pinMode(ENC_CLK, INPUT_PULLUP);
  pinMode(ENC_DT,  INPUT_PULLUP);
  pinMode(ENC_SW,  INPUT_PULLUP);

  lastClkState = digitalRead(ENC_CLK);

  // Настройка Zigbee устройства
  zbSwitch.setManufacturerAndModel("DIY_SmartHome", "XIAO_C6_RotarySwitch");
  zbSwitch.allowMultipleBinding(true); // Можно привязать несколько ламп
  Zigbee.addEndpoint(&zbSwitch);

  // Запуск в режиме РОУТЕРА для подключения к существующему хабу (Zigbee2MQTT / ZHA)
  if (!Zigbee.begin(ZIGBEE_ROUTER)) {
    Serial.println("Не удалось запустить Zigbee Router! Перезагрузка...");
    ESP.restart();
  }

  Serial.println("Zigbee Router запущен. Включите поиск устройств на хабе...");
}

void loop() {
  // 1. Обработка кнопки энкодера
  bool currentSw = (digitalRead(ENC_SW) == LOW);

  if (currentSw && !buttonPressed && (millis() - lastDebounceTime > 50)) {
    // Кнопка только что нажата
    buttonPressed = true;
    rotatedWhilePressed = false;
    buttonPressTime = millis();
    lastDebounceTime = millis();
  } 
  else if (!currentSw && buttonPressed && (millis() - lastDebounceTime > 50)) {
    // Кнопка отпущена
    buttonPressed = false;
    lastDebounceTime = millis();

    // Удержание более 5 секунд — сброс настроек Zigbee (для повторного сопряжения с хабом)
    if (millis() - buttonPressTime > 5000) {
      Serial.println("Сброс настроек Zigbee...");
      delay(500);
      Zigbee.factoryReset();
    } 
    // Если во время удержания ручку НЕ крутили — это обычный клик (Вкл/Выкл)
    else if (!rotatedWhilePressed) {
      Serial.println("Переключение света (Toggle)");
      zbSwitch.lightToggle();
    }
  }

  // 2. Обработка вращения энкодера
  int currentClkState = digitalRead(ENC_CLK);
  if (currentClkState != lastClkState && currentClkState == LOW) {
    // Определяем направление вращения
    bool clockwise = (digitalRead(ENC_DT) != currentClkState);

    if (buttonPressed) {
      // Режим 1: Кнопка зажата -> регулируем температуру свечения
      rotatedWhilePressed = true;
      colorTempPercent += (clockwise ? 5 : -5);
      colorTempPercent = constrain(colorTempPercent, 0, 100);
      updateColorTemperature(colorTempPercent);
    } else {
      // Режим 2: Кнопка не нажата -> регулируем яркость шагами
      if (clockwise) {
        Serial.println("Яркость +");
        zbSwitch.setLightLevelStep(ZIGBEE_LEVEL_STEP_UP, 15, 2);
      } else {
        Serial.println("Яркость -");
        zbSwitch.setLightLevelStep(ZIGBEE_LEVEL_STEP_DOWN, 15, 2);
      }
    }
  }
  lastClkState = currentClkState;
}
