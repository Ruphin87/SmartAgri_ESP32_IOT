#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <DHT.h>
#include <ArduinoJson.h>
#include <Preferences.h>


#define DEFAULT_WIFI_SSID     "Redmi Note 9"
#define DEFAULT_WIFI_PASSWORD "henry94@ENI"

#define MQTT_BROKER    "263875316a534246a44a4cc19f68dea3.s1.eu.hivemq.cloud"
#define MQTT_PORT      8883
#define MQTT_USER      "smartAgri"
#define MQTT_PASS      "smartAgri@2026"
#define MQTT_CLIENT_ID "ESP32_SmartAgri_001"

#define SOIL_RAW_DRY  3200   
#define SOIL_RAW_WET   800   
#define TANK_CM_VIDE  30.0f  
#define TANK_CM_PLEIN  2.0f  

#define SEND_INTERVAL_MS  5000   
#define BUZZER_STOP_MS   10000   


#define LED_TRUE   5
#define LED_FALSE  4
#define PIN_DHT    12
#define DHT_TYPE   DHT22
#define PIN_SOIL   34
#define PIN_TRIG   14
#define PIN_ECHO   18
#define PIN_PUMP_A 26    
#define PIN_PUMP_B 27    
#define PIN_PIR    32
#define PIN_WIRE   33
#define PIN_BUZZER 25


#define TOPIC_SENSORS  "smartagri/sensors"
#define TOPIC_COMMANDS "smartagri/commands"
#define TOPIC_SECURITY "smartagri/security"
#define TOPIC_ACK      "smartagri/ack"
#define TOPIC_STATUS   "smartagri/status"

 
float SOIL_MIN = 35.0f;
float SOIL_MAX = 80.0f;
float TANK_MIN = 20.0f;
float TANK_MAX = 90.0f;

 
DHT              dht(PIN_DHT, DHT_TYPE);
WiFiClientSecure wifiSecure;
PubSubClient     mqtt(wifiSecure);
Preferences      prefs;


bool autoActif  = true;

bool statePumpA = false;
bool statePumpB = false;

bool pompeA = false;
bool pompeB = false;


bool manualOverrideA = false;
bool manualOverrideB = false;


bool securityActive = false;
bool alarmActive    = false;
bool stateBuzzer    = false;
bool emailAlertOn   = false;
bool pirPrev        = LOW;
bool wirePrevOK     = true;
bool verify = false;
unsigned long buzzerStartMs = 0;


float lastSoilPct = 0.0f;
float lastTankPct = 0.0f;


void  loadAndConnectWifi();
bool  tryConnect(const String& ssid, const String& pass, const char* src);
void  saveWifi(const String& ssid, const String& pass);
void  connectMQTT();
void  mqttCallback(char* topic, byte* payload, unsigned int len);
void  handleCommand(JsonDocument& doc);
void  lireCapteurs(float &temp, float &hum, float &soilPct, float &tankPct);
void  publierSensors(float temp, float hum, float soilPct, float tankPct);
void  afficherEtat(float temp, float hum, float soilPct, float tankPct);
void  runAutomation(float soilPct, float tankPct);
void  checkSecurity();
void  sendSecurityAlert(const char* type, const char* desc);
void  sendAck();
void  setPumpA(bool on);
void  setPumpB(bool on);
void  setBuzzer(bool on);
float readSoilPct();
float readTankPct();
float ultrasonCm();
void  LedStatus();
void  initialisation();
void  beep(int n, int ms);
void  printSep(const char* t);
void  controleAutoPompe(float soilPct, float tankPct);


void setup() {
    Serial.begin(115200);
    delay(500);
    printSep("SMART AGRI - Demarrage");
    initialisation();
    Serial.println("[GPIO]  OK");

    dht.begin();
    Serial.println("[DHT22] Init 2s...");
    delay(2000);

    loadAndConnectWifi();
    wifiSecure.setInsecure();
    mqtt.setServer(MQTT_BROKER, MQTT_PORT);
    mqtt.setCallback(mqttCallback);
    mqtt.setBufferSize(1024);
    connectMQTT();
    LedStatus();

    beep(3, 150);
    printSep("Pret - Auto ACTIVE | Commandes manuelles toujours actives");
}


void loop() {

    if (WiFi.status() != WL_CONNECTED) {
        loadAndConnectWifi();
        delay(1000);
      return;
    }

    if (!mqtt.connected()) { connectMQTT(); delay(1000); }
    if (mqtt.connected()){ mqtt.loop();}    

  
    float temp = 0, hum = 0, soilPct = 0, tankPct = 0;
    lireCapteurs(temp, hum, soilPct, tankPct);

 
    afficherEtat(temp, hum, soilPct, tankPct);

   
    publierSensors(temp, hum, soilPct, tankPct);

   
    if (securityActive) checkSecurity();

   
    if (autoActif) {
        lastSoilPct     = readSoilPct();
        lastTankPct     = readTankPct();
        controleAutoPompe(lastSoilPct, lastTankPct);
    }
    
    if (stateBuzzer && (millis() - buzzerStartMs >= BUZZER_STOP_MS)) {
      setBuzzer(false);
      alarmActive = false;
    }

    
    unsigned long t0 = millis();
    while (millis() - t0 < SEND_INTERVAL_MS) {
      if (mqtt.connected()) mqtt.loop();
      if (securityActive)   checkSecurity();
      if (stateBuzzer && (millis() - buzzerStartMs >= BUZZER_STOP_MS)) {
        setBuzzer(false);
        alarmActive = false;
      }
      delay(100);
    }
}


void handleCommand(JsonDocument& doc) {

   
  if (doc.containsKey("ssid") && doc.containsKey("password")) {
      String s = doc["ssid"].as<String>();
      String p = doc["password"].as<String>();
    if (s.length() > 0) {
        Serial.printf("[CMD] WiFi %s → restart\n", s.c_str());
        saveWifi(s, p); beep(3, 150); delay(2000); ESP.restart();
    }
    return;
  }

  
  if (doc.containsKey("mode")) {
      String m = doc["mode"].as<String>();
    if (m == "restart" || m == "reset") {
        beep(3, 200); delay(1000); ESP.restart(); return;
    }
    if (m == "thresholds") {
      if (doc.containsKey("soil_min")) SOIL_MIN = doc["soil_min"].as<float>();
      if (doc.containsKey("soil_max")) SOIL_MAX = doc["soil_max"].as<float>();
      if (doc.containsKey("tank_min")) TANK_MIN = doc["tank_min"].as<float>();
      if (doc.containsKey("tank_max")) TANK_MAX = doc["tank_max"].as<float>();
      Serial.printf("[CMD] Seuils: Sol %.0f-%.0f%%  Tank %.0f-%.0f%%\n",
                    SOIL_MIN, SOIL_MAX, TANK_MIN, TANK_MAX);
      sendAck(); return;
    }
  }


  
  if (doc.containsKey("auto")) {
      bool val = doc["auto"].as<bool>();
    if (val) {
      Serial.println("[CMD] Automatisation ACTIVEE");
      autoActif = true;
      manualOverrideA = false;
      manualOverrideB = false;
    } else {
      Serial.println("[CMD] Automatisation DESACTIVEE");
      autoActif = false;
    }
  }


  if (doc.containsKey("pump_a")) {
    bool val = doc["pump_a"].as<bool>();
    Serial.printf("[CMD] pump_a → %s (manuel direct)\n", val ? "ON" : "OFF");
    pompeA = val;
    manualOverrideA = true;
    commandePompeA(pompeA);
  }


  if (doc.containsKey("pump_b")) {
    bool val = doc["pump_b"].as<bool>();
    Serial.printf("[CMD] pump_b → %s (manuel direct)\n", val ? "ON" : "OFF");
    pompeB = val;
    manualOverrideB = true;
    commandePompeB(pompeB);
  }

  
  if (doc.containsKey("soil_min")) SOIL_MIN = doc["soil_min"].as<float>();
  if (doc.containsKey("soil_max")) SOIL_MAX = doc["soil_max"].as<float>();
  if (doc.containsKey("tank_min")) TANK_MIN = doc["tank_min"].as<float>();
  if (doc.containsKey("tank_max")) TANK_MAX = doc["tank_max"].as<float>();

  
  if (doc.containsKey("security")) {
      securityActive = doc["security"].as<bool>();
      if (!securityActive) { alarmActive = false; setBuzzer(false); }
  }
  if (doc.containsKey("buzzer")) {
      bool v = doc["buzzer"].as<bool>();
      setBuzzer(v);
    if (!v) alarmActive = false;
  }
  if (doc.containsKey("alarm")) {
      alarmActive = doc["alarm"].as<bool>();
    if (!alarmActive) setBuzzer(false);
  }
  if (doc.containsKey("email_alert")) emailAlertOn = doc["email_alert"].as<bool>();

      sendAck();
}



void setBuzzer(bool on) {
    stateBuzzer = on;
    digitalWrite(PIN_BUZZER, on ? HIGH : LOW);
    if (on) { buzzerStartMs = millis(); Serial.println("[BUZZER] ON (10s)"); }
    else    { Serial.println("[BUZZER] OFF"); }
}

void beep(int n, int ms) {
    for (int i = 0; i < n; i++) {
        digitalWrite(PIN_BUZZER, HIGH); delay(ms);
        digitalWrite(PIN_BUZZER, LOW);  delay(ms);
    }
}


void lireCapteurs(float &temp, float &hum, float &soilPct, float &tankPct) {
      temp = dht.readTemperature();
      hum  = dht.readHumidity();
      if (isnan(temp) || isnan(hum)) { temp = 0; hum = 0; }
      soilPct     = readSoilPct();
      tankPct     = readTankPct();
      lastSoilPct = soilPct;
      lastTankPct = tankPct;
}

float readSoilPct() {
      long sum = 0;
      for (int i = 0; i < 5; i++) { sum += analogRead(PIN_SOIL); delay(10); }
      int   raw = sum / 5;
      float pct = (float)(SOIL_RAW_DRY - raw) / (float)(SOIL_RAW_DRY - SOIL_RAW_WET) * 100.0f;
      return constrain(pct, 0.0f, 100.0f);
}

float ultrasonCm() {
      digitalWrite(PIN_TRIG, LOW);  delayMicroseconds(2);
      digitalWrite(PIN_TRIG, HIGH); delayMicroseconds(10);
      digitalWrite(PIN_TRIG, LOW);
      long d = pulseIn(PIN_ECHO, HIGH, 30000UL);
      if (d == 0) return TANK_CM_VIDE;
      return constrain(d * 0.0343f / 2.0f, TANK_CM_PLEIN, TANK_CM_VIDE);
}

float readTankPct() {
      float cm  = ultrasonCm();
      float pct = (TANK_CM_VIDE - cm) / (TANK_CM_VIDE - TANK_CM_PLEIN) * 100.0f;
      return constrain(pct, 0.0f, 100.0f);
}


void publierSensors(float temp, float hum, float soilPct, float tankPct) {
    StaticJsonDocument<128> doc;
    doc["temp"] = roundf(temp    * 10) / 10;
    doc["hum"]  = roundf(hum     * 10) / 10;
    doc["soil"] = roundf(soilPct * 10) / 10;
    doc["tank"] = roundf(tankPct * 10) / 10;
    char buf[128]; size_t n = serializeJson(doc, buf);
    if (mqtt.connected()) {
        bool ok = mqtt.publish(TOPIC_SENSORS, (const uint8_t*)buf, n, false);
        Serial.printf("[MQTT] %s → %s\n", ok ? "OK" : "ECHEC", buf);
    }
}


void sendAck() {
      StaticJsonDocument<256> doc;
      doc["device"]   = MQTT_CLIENT_ID;
      doc["ack"]      = true;
      doc["auto"]     = autoActif;      
      doc["pump_a"]   = pompeA;     
      doc["pump_b"]   = pompeB;     
      doc["security"] = securityActive;
      doc["buzzer"]   = stateBuzzer;
      doc["alarm"]    = alarmActive;
      doc["soil_min"] = SOIL_MIN;
      doc["soil_max"] = SOIL_MAX;
      doc["tank_min"] = TANK_MIN;
      doc["tank_max"] = TANK_MAX;
      doc["soil_now"] = lastSoilPct;
      doc["tank_now"] = lastTankPct;
      doc["ip"]       = WiFi.localIP().toString();
      doc["uptime"]   = millis() / 1000;
      char buf[256]; size_t n = serializeJson(doc, buf);
      if (mqtt.connected())
          mqtt.publish(TOPIC_ACK, (const uint8_t*)buf, n, false);
}


void afficherEtat(float temp, float hum, float soilPct, float tankPct) {
      printSep("CAPTEURS");
      Serial.printf("  Temp    : %.1f C\n",  temp);
      Serial.printf("  Hum air : %.1f %%\n", hum);
      Serial.printf("  Sol     : %.1f %%  (seuil ON < %.0f%%)\n", soilPct, SOIL_MIN);
      Serial.printf("  Tank    : %.1f %%  (seuil ON < %.0f%%)\n", tankPct, TANK_MIN);

      printSep("POMPES");
      Serial.printf("  Auto    : %s\n", autoActif ? "ACTIVE" : "INACTIVE");
      Serial.printf("  Pompe A : %-3s  (auto: %s)\n",
                    statePumpA ? "ON" : "OFF",
                    autoActif ? (soilPct < SOIL_MIN ? "→ ON" : "→ OFF") : "DESACTIVE");
      Serial.printf("  Pompe B : %-3s  (auto: %s)\n",
                    statePumpB ? "ON" : "OFF",
                    autoActif ? (tankPct < TANK_MIN ? "→ ON" : "→ OFF") : "DESACTIVE");

      Serial.printf("  WiFi : %s | MQTT : %s | Uptime : %lu s\n",
                    WiFi.localIP().toString().c_str(),
                    mqtt.connected() ? "OK" : "NON",
                    millis() / 1000);
}


void checkSecurity() {
      bool pirNow = digitalRead(PIN_PIR);
      if (pirNow == HIGH && pirPrev == LOW) {
        Serial.println("=== ALERTE PIR ===");
        alarmActive = true; setBuzzer(true);
        sendSecurityAlert("PIR", "Mouvement detecte par capteur PIR");
      }
      pirPrev = pirNow;

      bool wireOK = (digitalRead(PIN_WIRE) == HIGH);
      if (!wireOK && wirePrevOK) {
        Serial.println("=== ALERTE FIL COUPE ===");
        alarmActive = true; setBuzzer(true);
        sendSecurityAlert("wire", "Coupure du fil de securite detectee");
        
      }
      wirePrevOK = wireOK;
}

void sendSecurityAlert(const char* type, const char* desc) {
      StaticJsonDocument<192> doc;
      doc["type"] = type; doc["description"] = desc;
      char buf[192]; size_t n = serializeJson(doc, buf);
      if (mqtt.connected()) mqtt.publish(TOPIC_SECURITY, (const uint8_t*)buf, n, false);
}


void mqttCallback(char* topic, byte* payload, unsigned int len) {
      char buf[512];
      unsigned int n = min(len, (unsigned int)(sizeof(buf) - 1));
      memcpy(buf, payload, n); buf[n] = '\0';
      printSep("CMD"); Serial.printf("  %s\n", buf);
      StaticJsonDocument<512> doc;
      if (!deserializeJson(doc, buf) && strcmp(topic, TOPIC_COMMANDS) == 0)
        handleCommand(doc);
}


bool tryConnect(const String& ssid, const String& pass, const char* src) {
      Serial.printf("[WiFi] (%s): %s\n", src, ssid.c_str());

      
      WiFi.mode(WIFI_STA); WiFi.begin(ssid.c_str(), pass.c_str());
      for (int i = 0; i < 20 && WiFi.status() != WL_CONNECTED; i++) {
          delay(500); Serial.print(".");
      }
      Serial.println();
      if (WiFi.status() == WL_CONNECTED) {
          Serial.printf("[WiFi] OK IP:%s\n", WiFi.localIP().toString().c_str());
          return true;
      }
      Serial.println("[WiFi] Echec"); return false;
    }

void saveWifi(const String& ssid, const String& pass) {
      prefs.begin("sa-wifi", false);
      prefs.putString("ssid", ssid); prefs.putString("password", pass);
      prefs.end();
}

void loadAndConnectWifi() {
      prefs.begin("sa-wifi", true);
      String fs = prefs.getString("ssid", ""), fp = prefs.getString("password", "");
      prefs.end();
      bool ok = (fs.length() > 0) && tryConnect(fs, fp, "flash");
      if (!ok) {
        ok = tryConnect(DEFAULT_WIFI_SSID, DEFAULT_WIFI_PASSWORD, "defaut");
        if (ok) saveWifi(DEFAULT_WIFI_SSID, DEFAULT_WIFI_PASSWORD);
      }
      if (!ok) Serial.println("[WiFi] Aucun reseau disponible");
}

void connectMQTT() {
    if (WiFi.status() != WL_CONNECTED) return;
        Serial.print("[MQTT] Connexion...");
        const char* lwt = "{\"device\":\"ESP32_SmartAgri\",\"status\":\"offline\"}";
        bool ok = mqtt.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASS,
                              TOPIC_STATUS, 1, true, lwt);
    if (ok) {
        verify = true;
        Serial.println(" OK");
        mqtt.subscribe(TOPIC_COMMANDS);
        StaticJsonDocument<160> s;
        s["device"] = MQTT_CLIENT_ID; s["status"] = "online";
        s["version"] = "5.6"; s["ip"] = WiFi.localIP().toString();
        s["auto"] = autoActif;
        char buf[160]; serializeJson(s, buf);
        mqtt.publish(TOPIC_STATUS, buf, true);
    } else {
          Serial.printf(" ECHEC rc=%d\n", mqtt.state());
          verify = false;
    }
}

void printSep(const char* t) {
    Serial.println();
    Serial.print("══ "); Serial.print(t); Serial.println(" ══");
}

void LedStatus(){

     if(verify){
        digitalWrite(LED_TRUE, HIGH);
     }else{
        digitalWrite(LED_FALSE, LOW);
     }
}


void initialisation(){
     pinMode(PIN_PUMP_A, OUTPUT); 
     digitalWrite(PIN_PUMP_A, HIGH);
     pinMode(PIN_PUMP_B, OUTPUT); 
     digitalWrite(PIN_PUMP_B, HIGH);
     pinMode(PIN_BUZZER, OUTPUT); 
     digitalWrite(PIN_BUZZER, LOW);
     pinMode(PIN_TRIG,   OUTPUT); 
     digitalWrite(PIN_TRIG,   LOW);
     pinMode(PIN_ECHO,   INPUT);
     pinMode(PIN_PIR,    INPUT);
     pinMode(PIN_WIRE,   INPUT_PULLUP);
     pinMode(LED_TRUE, OUTPUT);
     pinMode(LED_FALSE, OUTPUT);

}

void controleAutoPompe(float soilPct, float tankPct){
    if (!manualOverrideA) {
      if (soilPct < SOIL_MIN) {
        digitalWrite(PIN_PUMP_A, LOW);
        pompeA = true;
        statePumpA = true;
      } else {
        digitalWrite(PIN_PUMP_A, HIGH);
        pompeA = false;
        statePumpA = false;
      }
    }

    if (!manualOverrideB) {
      if (tankPct < TANK_MIN) {
            digitalWrite(PIN_PUMP_B, LOW);
            pompeB = true;
            statePumpB = true;
      } else {
              digitalWrite(PIN_PUMP_B, HIGH);
              pompeB = false;
              statePumpB = false;
      }
    }
}

void commandePompeA(bool pompe_A){
    statePumpA = pompe_A;
    if (pompe_A) {
      digitalWrite(PIN_PUMP_A, LOW);
    } else {
      digitalWrite(PIN_PUMP_A, HIGH);
    }
}

void commandePompeB(bool pompe_B){
    statePumpB = pompe_B;
    if (pompe_B) {
      digitalWrite(PIN_PUMP_B, LOW);
    } else {
      digitalWrite(PIN_PUMP_B, HIGH);
    }
}



