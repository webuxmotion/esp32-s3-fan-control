#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>

// --- Wi-Fi Configuration (Access Point Mode) ---
const char* AP_SSID = "ESP32-Fan-Control";
const char* AP_PASS = "12345678"; // Minimum 8 characters

// --- Fan Pin & PWM Configuration ---
constexpr uint8_t PWM_PIN      = 4;     // Fan Pin 4 (PWM)
constexpr uint8_t TACH_PIN     = 5;     // Fan Pin 3 (Tachometer)
constexpr uint32_t PWM_FREQ    = 25000; // 25 kHz standard PC fan PWM frequency
constexpr uint8_t PWM_RES_BITS = 8;     // 8-bit resolution (0 - 255)

WebServer server(80);

uint8_t currentDutyPercent = 30; // Start at 30% speed
volatile uint32_t tachPulses = 0;
uint32_t currentRpm = 0;
unsigned long lastRpmCalcMs = 0;

void IRAM_ATTR onTachPulse() {
  tachPulses++;
}

void setFanSpeedPercent(uint8_t percent) {
  if (percent > 100) percent = 100;
  currentDutyPercent = percent;
  uint32_t dutyCycle = map(percent, 0, 100, 0, 255);
  ledcWrite(PWM_PIN, dutyCycle);
}

// --- Embedded Web UI ---
const char HTML_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8">
  <meta name="viewport" content="width=device-width, initial-scale=1.0">
  <title>ARCTIC S12038-8K Controller</title>
  <style>
    body {
      font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
      background: #121212;
      color: #f0f0f0;
      display: flex;
      justify-content: center;
      align-items: center;
      min-height: 100vh;
      margin: 0;
    }
    .card {
      background: #1e1e1e;
      padding: 2rem;
      border-radius: 16px;
      box-shadow: 0 8px 24px rgba(0,0,0,0.4);
      width: 90%;
      max-width: 380px;
      text-align: center;
    }
    h1 { font-size: 1.25rem; margin-top: 0; color: #4fc3f7; }
    .stats {
      display: flex;
      justify-content: space-around;
      margin: 1.5rem 0;
      background: #2a2a2a;
      padding: 1rem;
      border-radius: 12px;
    }
    .stat-val { font-size: 1.8rem; font-weight: bold; }
    .stat-label { font-size: 0.8rem; color: #aaa; text-transform: uppercase; }
    input[type="range"] {
      width: 100%;
      margin: 1rem 0;
      accent-color: #4fc3f7;
      cursor: pointer;
    }
    .presets {
      display: grid;
      grid-template-columns: repeat(4, 1fr);
      gap: 8px;
      margin-top: 1rem;
    }
    button {
      background: #333;
      color: #fff;
      border: none;
      padding: 10px 0;
      border-radius: 8px;
      font-weight: 600;
      cursor: pointer;
    }
    button:hover { background: #4fc3f7; color: #000; }
  </style>
</head>
<body>
  <div class="card">
    <h1>ARCTIC S12038-8K PWM</h1>
    <div class="stats">
      <div>
        <div class="stat-val"><span id="pwmVal">--</span>%</div>
        <div class="stat-label">PWM Duty</div>
      </div>
      <div>
        <div class="stat-val" id="rpmVal">----</div>
        <div class="stat-label">RPM</div>
      </div>
    </div>

    <input type="range" id="slider" min="0" max="100" value="30"
           oninput="updateLabel(this.value)" onchange="sendPwm(this.value)">

    <div class="presets">
      <button onclick="setPreset(0)">0%</button>
      <button onclick="setPreset(25)">25%</button>
      <button onclick="setPreset(50)">50%</button>
      <button onclick="setPreset(100)">100%</button>
    </div>
  </div>

  <script>
    const slider = document.getElementById('slider');
    const pwmVal = document.getElementById('pwmVal');
    const rpmVal = document.getElementById('rpmVal');

    function updateLabel(val) {
      pwmVal.textContent = val;
    }

    function setPreset(val) {
      slider.value = val;
      updateLabel(val);
      sendPwm(val);
    }

    function sendPwm(val) {
      fetch('/set?pwm=' + val);
    }

    async function fetchStatus() {
      try {
        const res = await fetch('/status');
        const data = await res.json();
        rpmVal.textContent = data.rpm;
        if (document.activeElement !== slider) {
          slider.value = data.pwm;
          pwmVal.textContent = data.pwm;
        }
      } catch (e) {}
    }

    setInterval(fetchStatus, 1000);
    fetchStatus();
  </script>
</body>
</html>
)rawliteral";

void handleRoot() {
  server.send_P(200, "text/html", HTML_PAGE);
}

void handleSet() {
  if (server.hasArg("pwm")) {
    int val = server.arg("pwm").toInt();
    setFanSpeedPercent(constrain(val, 0, 100));
  }
  server.send(200, "text/plain", "OK");
}

void handleStatus() {
  String json = "{\"pwm\":" + String(currentDutyPercent) + ",\"rpm\":" + String(currentRpm) + "}";
  server.send(200, "application/json", json);
}

void setup() {
  Serial.begin(115200);

  // Configure 25 kHz PWM on GPIO 4 (Arduino-ESP32 3.x API)
  ledcAttach(PWM_PIN, PWM_FREQ, PWM_RES_BITS);
  setFanSpeedPercent(currentDutyPercent);

  // Configure Tachometer input with internal pull-up
  pinMode(TACH_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(TACH_PIN), onTachPulse, FALLING);

  // Start Wi-Fi Access Point
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.print("AP Started. Connect to Wi-Fi: ");
  Serial.println(AP_SSID);
  Serial.print("Open browser at: http://");
  Serial.println(WiFi.softAPIP());

  server.on("/", handleRoot);
  server.on("/set", handleSet);
  server.on("/status", handleStatus);
  server.begin();
}

void loop() {
  server.handleClient();

  // Calculate RPM every 1000 ms (2 pulses per revolution for standard PC fans)
  unsigned long now = millis();
  if (now - lastRpmCalcMs >= 1000) {
    noInterrupts();
    uint32_t pulses = tachPulses;
    tachPulses = 0;
    interrupts();

    float elapsedSec = (now - lastRpmCalcMs) / 1000.0f;
    currentRpm = (uint32_t)((pulses / 2.0f) * (60.0f / elapsedSec));
    lastRpmCalcMs = now;
  }
}
