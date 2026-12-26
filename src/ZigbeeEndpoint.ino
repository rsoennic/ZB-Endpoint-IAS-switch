#include <Arduino.h>
#include "esp_sleep.h"

#ifndef ZIGBEE_MODE_ED
#error "Build with Zigbee ED (end device) mode enabled."
#endif

#include "Zigbee.h"

namespace {
constexpr uint8_t kZoneEndpoint = 10;
constexpr uint8_t kSensorPin = 4;
constexpr uint8_t kButtonPin = BOOT_PIN;
constexpr uint32_t kSensorDebounceMs = 50;
constexpr uint32_t kEnrollmentRetryMs = 30000;
constexpr uint32_t kStatusRetryMs = 1000;
constexpr uint32_t kReportGraceMs = 3500;
constexpr uint32_t kNetworkJoinTimeoutMs = 30000;
constexpr uint64_t kNetworkRetrySleepUs = 300ULL * 1000000ULL;

ZigbeeContactSwitch zone(kZoneEndpoint);

bool sensorInitialized = false;
bool rawDetected = false;
bool stableDetected = false;
uint32_t rawChangedAt = 0;
bool enrollmentAttempted = false;
uint32_t lastEnrollmentAttemptAt = 0;
bool hasReportedState = false;
bool lastReportedDetected = false;
bool statusReportAttempted = false;
uint32_t lastStatusReportAt = 0;

void enterDeepSleep(bool retryNetwork = false) {
  const bool sensorLevel = digitalRead(kSensorPin) == HIGH;
  if (sensorLevel != stableDetected) {
    return;
  }

  const esp_deepsleep_gpio_wake_up_mode_t wakeMode =
    stableDetected ? ESP_GPIO_WAKEUP_GPIO_LOW : ESP_GPIO_WAKEUP_GPIO_HIGH;
  const esp_err_t gpioWakeResult =
    esp_deep_sleep_enable_gpio_wakeup(1ULL << kSensorPin, wakeMode);
  const bool gpioWakeEnabled = gpioWakeResult == ESP_OK;
  if (gpioWakeResult != ESP_OK) {
    Serial.printf("Failed to configure GPIO%u deep-sleep wake: %s\n", kSensorPin, esp_err_to_name(gpioWakeResult));
  }

  bool timerWakeEnabled = false;
  if (retryNetwork || !gpioWakeEnabled) {
    const esp_err_t timerWakeResult = esp_sleep_enable_timer_wakeup(kNetworkRetrySleepUs);
    timerWakeEnabled = timerWakeResult == ESP_OK;
    if (!timerWakeEnabled) {
      Serial.printf("Failed to configure network retry timer: %s\n", esp_err_to_name(timerWakeResult));
    }
  }

  if (!gpioWakeEnabled && !timerWakeEnabled) {
    Serial.println("No deep-sleep wake source is available; remaining awake.");
    while (true) {
      delay(1000);
    }
  }

  if (retryNetwork && gpioWakeEnabled && timerWakeEnabled) {
    Serial.println("Network unavailable; sleeping until sensor change or retry timer.");
  } else if (retryNetwork && gpioWakeEnabled) {
    Serial.println("Network unavailable; retry timer unavailable, sleeping until sensor change.");
  } else if (retryNetwork) {
    Serial.println("GPIO wake unavailable; sleeping until the retry timer.");
  } else if (gpioWakeEnabled) {
    Serial.println("IAS status sent; sleeping until sensor state changes.");
  } else {
    Serial.println("GPIO wake unavailable; sleeping until the retry timer.");
  }
  Serial.flush();
  esp_deep_sleep_start();
}

void sleepAndRetryAfterFailure(const char *message) {
  Serial.println(message);
  while (true) {
    stableDetected = digitalRead(kSensorPin) == HIGH;
    delay(kSensorDebounceMs);
    enterDeepSleep(true);
  }
}

void requestIASZoneEnrollment() {
  enrollmentAttempted = true;
  lastEnrollmentAttemptAt = millis();
  if (zone.requestIASZoneEnroll()) {
    Serial.println("IAS Zone enrollment request sent.");
  } else {
    Serial.println("IAS Zone enrollment request failed; will retry.");
  }
}

void maintainIASZoneEnrollment() {
  if (zone.enrolled()) {
    return;
  }

  const uint32_t now = millis();
  if (!enrollmentAttempted || now - lastEnrollmentAttemptAt >= kEnrollmentRetryMs) {
    requestIASZoneEnrollment();
  }
}

void pollProximitySensor() {
  const uint32_t now = millis();
  const bool reading = digitalRead(kSensorPin) == HIGH;

  if (!sensorInitialized) {
    sensorInitialized = true;
    rawDetected = reading;
    stableDetected = reading;
    rawChangedAt = now;
  } else if (reading != rawDetected) {
    rawDetected = reading;
    rawChangedAt = now;
  } else if (rawDetected != stableDetected && now - rawChangedAt >= kSensorDebounceMs) {
    stableDetected = rawDetected;
    Serial.println(stableDetected ? "Proximity detected." : "Proximity clear.");
  }

  if (!zone.enrolled() || (hasReportedState && stableDetected == lastReportedDetected)) {
    return;
  }
  if (statusReportAttempted && now - lastStatusReportAt < kStatusRetryMs) {
    return;
  }

  statusReportAttempted = true;
  lastStatusReportAt = now;
  const bool reported = stableDetected ? zone.setOpen() : zone.setClosed();
  if (reported) {
    hasReportedState = true;
    lastReportedDetected = stableDetected;
  } else {
    Serial.println("Failed to update IAS Zone status; will retry.");
  }
}

void checkFactoryResetButton() {
  static bool buttonPressed = false;
  static bool resetRequested = false;
  static uint32_t pressedAt = 0;

  if (digitalRead(kButtonPin) != LOW) {
    buttonPressed = false;
    resetRequested = false;
    return;
  }

  if (!buttonPressed) {
    buttonPressed = true;
    pressedAt = millis();
  } else if (!resetRequested && millis() - pressedAt >= 3000) {
    resetRequested = true;
    Serial.println("Factory-resetting Zigbee and restarting...");
    delay(500);
    Zigbee.factoryReset();
  }
}
}  // namespace

void setup() {
  Serial.begin(115200);

  pinMode(kSensorPin, INPUT_PULLDOWN);
  pinMode(kButtonPin, INPUT_PULLUP);

  if (!zone.setManufacturerAndModel("ZigbeeEndpoint", "ESP32-C6-IAS-Proximity")) {
    sleepAndRetryAfterFailure("Failed to configure IAS Zone endpoint identity.");
  }
  if (!Zigbee.addEndpoint(&zone)) {
    sleepAndRetryAfterFailure("Failed to add IAS Zone endpoint.");
  }

  Serial.println("Starting IAS Zone proximity endpoint...");
  if (!Zigbee.begin(ZIGBEE_END_DEVICE)) {
    sleepAndRetryAfterFailure("Failed to start Zigbee.");
  }

  Serial.println("Waiting to join a Zigbee network...");
  const uint32_t joinStartedAt = millis();
  while (!Zigbee.connected()) {
    pollProximitySensor();
    checkFactoryResetButton();
    if (millis() - joinStartedAt >= kNetworkJoinTimeoutMs) {
      enterDeepSleep(true);
    }
    delay(20);
  }
  Serial.println("\nJoined Zigbee network.");

  if (zone.restoreIASZoneEnroll()) {
    Serial.println("Restored IAS Zone enrollment.");
  } else {
    Serial.println("Requesting IAS Zone enrollment.");
    requestIASZoneEnrollment();
  }
}

void loop() {
  maintainIASZoneEnrollment();
  pollProximitySensor();
  checkFactoryResetButton();
  if (zone.enrolled() && hasReportedState && millis() - lastStatusReportAt >= kReportGraceMs) {
    enterDeepSleep();
  }
  delay(20);
}
