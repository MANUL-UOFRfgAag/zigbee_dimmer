#ifndef ZIGBEE_MODE_ZCZR
#error "Выберите в настройках платы: Zigbee Mode -> Zigbee ZCZR (coordinator/router)"
#endif

#include "Zigbee.h"
#include "esp_mac.h"

// --- Пины для Seeed Studio XIAO ESP32-C6 ---
#define RF_SWITCH_POWER_PIN 3   // Питание антенного переключателя (LOW = вкл)
#define ANTENNA_SELECT_PIN  14  // Выбор антенны (LOW = встроенная, HIGH = внешняя U.FL)
#define STATUS_LED_PIN      15  // Встроенный жёлтый светодиод (инвертированный: LOW = горит)
#define BOOT_BUTTON_PIN     9   // Встроенная кнопка BOOT на плате (сброс Zigbee при удержании 5 с)

// --- Пины энкодера ---
#define ENCODER_CLK_PIN     D0  // Фаза A (CLK / S1)
#define ENCODER_DT_PIN      D1  // Фаза B (DT / S2)
#define ENCODER_SW_PIN      D2  // Кнопка энкодера (KEY / SW)

#define ZIGBEE_DIMMER_ENDPOINT 1

// Одноканальный Zigbee 3.0 диммер (On/Off + Level)
ZigbeeDimmableLight zbDimmer = ZigbeeDimmableLight(ZIGBEE_DIMMER_ENDPOINT);

// Текущее состояние диммера
bool lightState = false;
uint8_t lightLevel = 128; // Яркость (1..255)

// Переменные энкодера
int lastClkState = HIGH;
bool btnPressed = false;
unsigned long lastDebounceTime = 0;

// Переменные кнопки BOOT
unsigned long bootPressStart = 0;
bool bootHeld = false;

void updateStatusLed() {
  digitalWrite(STATUS_LED_PIN, lightState ? LOW : HIGH);
}

// Подмена IEEE MAC-адреса (802.15.4) на префикс Tuya Smart (A4:C1:38)
void setTuyaSpoofedMac() {
  uint8_t base_mac[6];
  esp_read_mac(base_mac, ESP_MAC_EFUSE_FACTORY);

  // Префикс OUI Tuya Smart Inc.: A4:C1:38 + последние 3 байта от платы
  uint8_t tuya_ieee_mac[8] = {
    0xA4, 0xC1, 0x38,
    0xFF, 0xFE,
    base_mac[3], base_mac[4], base_mac[5]
  };

  uint8_t custom_base[6] = {0xA4, 0xC1, 0x38, base_mac[3], base_mac[4], base_mac[5]};
  esp_base_mac_addr_set(custom_base);
  esp_zb_set_long_address(tuya_ieee_mac);

  Serial.printf("IEEE MAC подменён на Tuya OUI: %02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X\n",
                tuya_ieee_mac[0], tuya_ieee_mac[1], tuya_ieee_mac[2], tuya_ieee_mac[3],
                tuya_ieee_mac[4], tuya_ieee_mac[5], tuya_ieee_mac[6], tuya_ieee_mac[7]);
}

void onLightChange(bool state, uint8_t level) {
  lightState = state;
  if (level > 0) {
    lightLevel = level;
  }
  updateStatusLed();
  Serial.printf("Хаб: состояние=%s, яркость=%d\n", state ? "ВКЛ" : "ВЫКЛ", lightLevel);
}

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
  delay(500);

  // 1. Активация встроенной керамической антенны на XIAO ESP32-C6
  pinMode(RF_SWITCH_POWER_PIN, OUTPUT);
  digitalWrite(RF_SWITCH_POWER_PIN, LOW);
  delay(100);
  pinMode(ANTENNA_SELECT_PIN, OUTPUT);
  digitalWrite(ANTENNA_SELECT_PIN, LOW);
  delay(100);

  // 2. Настройка светодиода и кнопок
  pinMode(STATUS_LED_PIN, OUTPUT);
  digitalWrite(STATUS_LED_PIN, HIGH);

  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  pinMode(ENCODER_CLK_PIN, INPUT_PULLUP);
  pinMode(ENCODER_DT_PIN, INPUT_PULLUP);
  pinMode(ENCODER_SW_PIN, INPUT_PULLUP);
  lastClkState = digitalRead(ENCODER_CLK_PIN);

  // 3. Подмена MAC-адреса на Tuya OUI (A4:C1:38) ДО запуска стека Zigbee
  setTuyaSpoofedMac();

  // 4. Роль Zigbee Router
  Zigbee.role(ZIGBEE_ROUTER);

  // 5. Идентификатор и питание от сети (Mains) через стандартный API Arduino ESP32 4.0
  zbDimmer.setManufacturerAndModel("_TZ3210_ngqk6jia", "TS0501B");
  zbDimmer.setPowerSource(ZB_POWER_SOURCE_MAINS);
  zbDimmer.onLightChange(onLightChange);
  zbDimmer.onIdentify(onIdentify);

  zbDimmer.setLightState(lightState);
  zbDimmer.setLightLevel(lightLevel);

  Zigbee.addEndpoint(&zbDimmer);

  Serial.println("Запуск Zigbee (Router / Tuya Spoofed MAC TS0501B)...");
  if (!Zigbee.begin()) {
    Serial.println("Ошибка запуска Zigbee! Перезагрузка...");
    delay(1000);
    ESP.restart();
  }

  Serial.println("Zigbee успешно запущен! Ожидание подключения к шлюзу...");

  while (!Zigbee.connected()) {
    digitalWrite(STATUS_LED_PIN, !digitalRead(STATUS_LED_PIN));
    delay(200);
  }

  Serial.println("Устройство подключено к Zigbee-сети!");
  updateStatusLed();
}

void loop() {
  // --- 1. Сброс Zigbee по удержанию кнопки BOOT (GPIO 9) > 5 секунд ---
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

  // --- 2. Обработка кнопки энкодера (D2) — Вкл / Выкл ---
  bool currentBtn = (digitalRead(ENCODER_SW_PIN) == LOW);
  if (currentBtn && !btnPressed && (millis() - lastDebounceTime > 50)) {
    btnPressed = true;
    lastDebounceTime = millis();
  } else if (!currentBtn && btnPressed && (millis() - lastDebounceTime > 50)) {
    btnPressed = false;
    lastDebounceTime = millis();

    lightState = !lightState;
    updateStatusLed();
    zbDimmer.setLightState(lightState);
    Serial.printf("Энкодер: свет %s\n", lightState ? "ВКЛЮЧЕН" : "ВЫКЛЮЧЕН");
  }

  // --- 3. Обработка вращения энкодера (D0 / D1) — Яркость ---
  int currentClkState = digitalRead(ENCODER_CLK_PIN);
  if (currentClkState != lastClkState && currentClkState == LOW) {
    int direction = (digitalRead(ENCODER_DT_PIN) != currentClkState) ? 1 : -1;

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
  lastClkState = currentClkState;

  delay(2);
}
