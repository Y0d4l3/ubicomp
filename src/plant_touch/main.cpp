#include <Arduino.h>
#include <CapacitiveSensor.h>

/*
  Plant touch detection via capacitive sensing (Teensy 4.1).

  The plant (stem/leaf + moist soil) acts as an electrode. Touching it adds the
  much larger capacitance of the human body, which increases the time needed to
  charge the electrode through a high-value resistor.

  Wiring:
    PIN_SEND ──[ 1 MΩ ]──┬── PIN_RECEIVE
                         │
                       wire → soil or wrapped around the stem

  Serial output (115200 baud) is in a format the PlatformIO / Arduino serial
  plotter understands:  raw:<value> baseline:<value> threshold:<value> touched:<0|1>

  Serial commands:
    c = recalibrate (do not touch the plant while calibrating)
    + = raise threshold factor    - = lower threshold factor
    h = help
*/

// ======================= Pins =======================
const uint8_t PIN_SEND    = 4;
const uint8_t PIN_RECEIVE = 5;

// ======================= Tuning =======================
const uint8_t  SAMPLES_PER_READING = 30;    // averaging inside the library per reading
const uint32_t CALIBRATION_MS      = 3000;  // duration of the start-up calibration
const uint32_t PRINT_INTERVAL_MS   = 50;    // serial output rate (20 Hz)
const float    SMOOTHING           = 0.3f;  // exponential smoothing of the raw value (0..1)
const float    BASELINE_DRIFT      = 0.002f;// how fast the baseline follows slow drift while untouched
const float    MIN_MARGIN_RATIO    = 0.10f; // threshold is at least 10 % above the baseline
const float    HYSTERESIS          = 0.6f;  // release when below baseline + 60 % of the margin

CapacitiveSensor sensor(PIN_SEND, PIN_RECEIVE);

float thresholdFactor = 6.0f;  // threshold = baseline + factor * noise (adjustable via +/-)
float smoothed  = 0;
float baseline  = 0;
float noise     = 1;
bool  touched   = false;

long readRaw() {
  long value = sensor.capacitiveSensorRaw(SAMPLES_PER_READING);
  // Negative values mean the library hit its timeout (wiring problem).
  return value;
}

float currentMargin() {
  float margin = thresholdFactor * noise;
  float minMargin = baseline * MIN_MARGIN_RATIO;
  return margin > minMargin ? margin : minMargin;
}

void calibrate() {
  Serial.println("# Calibrating - do not touch the plant...");
  digitalWrite(LED_BUILTIN, HIGH);

  // Welford's online algorithm for mean and standard deviation.
  uint32_t start = millis();
  uint32_t count = 0;
  double mean = 0, m2 = 0;
  while (millis() - start < CALIBRATION_MS) {
    long value = readRaw();
    if (value < 0) continue;
    count++;
    double delta = value - mean;
    mean += delta / count;
    m2 += delta * (value - mean);
  }

  digitalWrite(LED_BUILTIN, LOW);

  if (count < 2) {
    Serial.println("# Calibration failed: no valid readings. Check the wiring (resistor between send and receive pin).");
    baseline = 0;
    noise = 1;
    return;
  }

  baseline = mean;
  smoothed = mean;
  float stddev = sqrt(m2 / (count - 1));
  noise = stddev > 1.0f ? stddev : 1.0f;
  touched = false;

  Serial.printf("# Calibration done: %lu readings, baseline %.1f, noise %.1f, threshold %.1f\n",
                (unsigned long)count, baseline, noise, baseline + currentMargin());
}

void printHelp() {
  Serial.println("# Commands: c = recalibrate, + / - = threshold factor up / down, h = help");
  Serial.printf("# Threshold factor: %.1f\n", thresholdFactor);
}

void handleSerial() {
  while (Serial.available()) {
    char c = Serial.read();
    switch (c) {
      case 'c': calibrate(); break;
      case '+': thresholdFactor += 1.0f; Serial.printf("# Threshold factor: %.1f\n", thresholdFactor); break;
      case '-':
        if (thresholdFactor > 1.0f) thresholdFactor -= 1.0f;
        Serial.printf("# Threshold factor: %.1f\n", thresholdFactor);
        break;
      case 'h': printHelp(); break;
      default: break;
    }
  }
}

void setup() {
  pinMode(LED_BUILTIN, OUTPUT);
  Serial.begin(115200);

  // Wait briefly for the serial monitor, but do not block without one.
  uint32_t start = millis();
  while (!Serial && millis() - start < 2000) {}

  // Disable the library's own auto-calibration; we track the baseline ourselves.
  sensor.set_CS_AutocaL_Millis(0xFFFFFFFF);
  sensor.set_CS_Timeout_Millis(200);

  Serial.println("# Plant touch sensor");
  printHelp();
  calibrate();
}

void loop() {
  handleSerial();

  long value = readRaw();
  if (value < 0) {
    static uint32_t lastWarning = 0;
    if (millis() - lastWarning > 1000) {
      Serial.println("# Timeout while reading - check the wiring.");
      lastWarning = millis();
    }
    return;
  }

  smoothed += SMOOTHING * (value - smoothed);

  float margin = currentMargin();
  float threshold = baseline + margin;
  float release = baseline + margin * HYSTERESIS;

  if (!touched && smoothed > threshold) {
    touched = true;
    Serial.println("# Touch");
  } else if (touched && smoothed < release) {
    touched = false;
    Serial.println("# Release");
  }

  // Follow slow drift (humidity, temperature) only while nobody touches the plant.
  if (!touched) {
    baseline += BASELINE_DRIFT * (smoothed - baseline);
  }

  digitalWrite(LED_BUILTIN, touched ? HIGH : LOW);

  static uint32_t lastPrint = 0;
  if (millis() - lastPrint >= PRINT_INTERVAL_MS) {
    lastPrint = millis();
    Serial.printf("raw:%ld baseline:%.1f threshold:%.1f touched:%d\n",
                  value, baseline, threshold, touched ? 1 : 0);
  }
}
