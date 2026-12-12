/*
  Merdiven LED kontrolü — ESP8266 (NodeMCU v2)
  Kontrol: SmartThings (Edge sürücüsü, yerel HTTP API) + Blynk (isteğe bağlı)

  ============================  OTA GÜVENLİK KURALLARI  ============================
  Bu kart dolabın içinde gömülü; tek yükleme yolu OTA. Bu yüzden:
   1. setup() içinde HİÇBİR bloklayıcı çağrı yok. OTA, Wi-Fi bağlanır bağlanmaz başlar.
   2. loop() içinde uzun delay() yok; animasyonlar millis() ile çalışır.
   3. Açılıştan sonraki SAFE_WINDOW_MS boyunca yalnızca Wi-Fi + OTA çalışır.
      Yeni kod (HTTP/Blynk/SSDP kısmında) çökse bile bu pencerede yeni kod yüklenebilir.
   4. Art arda CRASH_LIMIT kez çökme (exception/WDT) olursa kart "kurtarma modu"na
      girer: sadece Wi-Fi + OTA çalışır, LED'ler sabit yanar. Düzgün bir yükleme
      ya da elektrik kesilip gelmesi bu modu sıfırlar.
   5. OTA sürerken diğer tüm servisler duraklatılır.
  =================================================================================

  Yerel HTTP API (port 80):
    GET /api/state                      -> JSON durum
    GET /api/set?power=0|1              -> LED'ler açık (kısık seviye) / tamamen kapalı
    GET /api/set?dim=0..100             -> kısık seviye (%)
    GET /api/set?full=0|1               -> tam parlaklık zorlaması
    GET /api/set?fullLevel=0..100       -> tam parlaklık seviyesi (%)
    GET /api/set?anim=1                 -> animasyonu bir kez oynat
    (parametreler birlikte kullanılabilir; yanıt güncel JSON durumdur)
    GET /api/info                       -> sürüm, uptime, heap, reset nedeni
    GET /description.xml                -> SSDP cihaz tanımı (SmartThings keşfi)

  Blynk V pinleri (eski uygulama ile uyumlu):
    V5 + V6 : V6=1 ise V5=1 -> tam parlak, V5=0 -> kapalı; V6=0 -> normal (kısık)
    V7      : animasyonu oynat (bitince 0'a döner)
    V8      : kısık PWM seviyesi (0–1023)
    V9      : tam PWM seviyesi   (0–1023)

  | LED  | NodeMCU Pin  |
  | ---- | ------------ |
  | LED1 | D1 (GPIO5)   |
  | LED2 | D2 (GPIO4)   |
  | LED3 | D5 (GPIO14)  |
  | LED4 | D6 (GPIO12)  |
  | LED5 | D7 (GPIO13)  |
  | LED6 | D8 (GPIO15)  |

  secrets.h içinde gerekenler:
    BLYNK_TEMPLATE_ID, BLYNK_TEMPLATE_NAME, BLYNK_AUTH_TOKEN, WIFI_SSID, WIFI_PASSWORD
  İsteğe bağlı:
    #define OTA_PASSWORD "..."   // tanımlanırsa OTA şifreli olur
*/

#include "secrets.h"

// Blynk'i tamamen kapatmak için 0 yapın.
#define USE_BLYNK 1

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266SSDP.h>
#include <ArduinoOTA.h>
#if USE_BLYNK
#include <BlynkSimpleEsp8266.h>
#endif

// ---------------------------------------------------------------- ayarlar
#define FW_VERSION "2.0.0"
static const char *HOSTNAME = "esp-led-system";

static const uint32_t SAFE_WINDOW_MS      = 30000;   // açılışta sadece Wi-Fi + OTA
static const uint32_t WIFI_AP_FALLBACK_MS = 60000;   // bu sürede bağlanamazsa AP aç
static const uint32_t STABLE_MS           = 300000;  // bu kadar çalışınca çökme sayacı sıfırlanır
static const uint8_t  CRASH_LIMIT         = 3;
static const uint32_t BLYNK_RETRY_MS      = 30000;
static const uint16_t BLYNK_CONNECT_TIMEOUT_MS = 2000;

static const int PWM_MAX = 1023;
const int ledPins[6] = {D1, D2, D5, D6, D7, D8};
const int LED_COUNT = 6;

// ---------------------------------------------------------------- durum
bool powerOn      = true;   // false -> tüm LED'ler kapalı
bool fullOverride = false;  // true  -> tüm LED'ler tam parlak
int  dimLevel     = 400;    // 0..PWM_MAX
int  fullLevel    = PWM_MAX;

// animasyon (bloklamayan)
bool     animActive = false;
uint8_t  animStep   = 0;          // 0..5: sırayla yanma, 6..36: yanıp sönme
uint32_t animLastMs = 0;
static const uint32_t ANIM_STEP_MS = 300;
static const uint8_t  ANIM_TOTAL_STEPS = 6 + 31;

// sistem
bool otaStarted      = false;
bool otaInProgress   = false;
bool servicesStarted = false;
bool apMode          = false;
bool recoveryMode    = false;
bool stableMarked    = false;
uint32_t lastBlynkTry = 0;
int lastPwm[6] = {-1, -1, -1, -1, -1, -1};

ESP8266WebServer server(80);

// ---------------------------------------------------------------- çökme sayacı (RTC bellek)
// RTC user memory, yazılımsal reset/çökmede korunur, elektrik kesilince kaybolur.
struct RtcCrash {
  uint32_t magic;
  uint32_t count;
};
static const uint32_t RTC_MAGIC = 0x5354524C; // "STRL"
static const uint32_t RTC_OFFSET = 32;        // OTA/eboot alanından uzak dur

static uint32_t readCrashCount() {
  RtcCrash c;
  if (!ESP.rtcUserMemoryRead(RTC_OFFSET, (uint32_t *)&c, sizeof(c))) return 0;
  return (c.magic == RTC_MAGIC) ? c.count : 0;
}

static void writeCrashCount(uint32_t n) {
  RtcCrash c = {RTC_MAGIC, n};
  ESP.rtcUserMemoryWrite(RTC_OFFSET, (uint32_t *)&c, sizeof(c));
}

static void evaluateResetReason() {
  rst_info *ri = ESP.getResetInfoPtr();
  uint32_t reason = ri ? ri->reason : REASON_DEFAULT_RST;
  uint32_t count = readCrashCount();

  if (reason == REASON_EXCEPTION_RST || reason == REASON_SOFT_WDT_RST ||
      reason == REASON_WDT_RST) {
    count++;
  } else if (reason == REASON_DEFAULT_RST || reason == REASON_EXT_SYS_RST) {
    count = 0; // elektrik kesilip geldi / reset butonu
  }
  // REASON_SOFT_RESTART (OTA sonrası, ESP.restart) sayacı değiştirmez.

  writeCrashCount(count);
  recoveryMode = (count >= CRASH_LIMIT);
  Serial.printf("Reset nedeni: %s, çökme sayacı: %u%s\n",
                ESP.getResetReason().c_str(), count,
                recoveryMode ? " -> KURTARMA MODU" : "");
}

// ---------------------------------------------------------------- LED çıkışı
static inline int clampPwm(int v) {
  return v < 0 ? 0 : (v > PWM_MAX ? PWM_MAX : v);
}

static void writeLED(int i, int value) {
  value = clampPwm(value);
  if (lastPwm[i] != value) {      // gereksiz analogWrite çağrısı yapma
    analogWrite(ledPins[i], value);
    lastPwm[i] = value;
  }
}

static void writeAll(int value) {
  for (int i = 0; i < LED_COUNT; i++) writeLED(i, value);
}

static int normalLevel() {
  return powerOn ? dimLevel : 0;
}

static void syncBlynk(); // ileri bildirim

static void startAnimation() {
  animActive = true;
  animStep = 0;
  animLastMs = millis();
}

static void updateLeds() {
  if (recoveryMode || apMode) {           // kurtarma / Wi-Fi yok: sabit yan
    writeAll(fullLevel);
    return;
  }

  if (animActive) {
    uint32_t nowMs = millis();
    if (nowMs - animLastMs >= ANIM_STEP_MS) {
      animLastMs = nowMs;
      animStep++;
      if (animStep >= ANIM_TOTAL_STEPS) {
        animActive = false;
        syncBlynk();
      }
    }
    if (animActive) {
      if (animStep < LED_COUNT) {
        // basamaklar sırayla yanar
        for (int i = 0; i < LED_COUNT; i++)
          writeLED(i, i <= animStep ? fullLevel : normalLevel());
      } else {
        // yanıp sönme: tek adımda hepsi, çift adımda yarısı
        int j = animStep - LED_COUNT;
        for (int k = 0; k < LED_COUNT; k++)
          writeLED(k, (k % ((j % 2) ? 2 : 1) == 0) ? fullLevel : 0);
      }
      return;
    }
  }

  writeAll(fullOverride ? fullLevel : normalLevel());
}

// ---------------------------------------------------------------- yardımcılar
static int pctToPwm(int pct) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return (pct * PWM_MAX + 50) / 100;
}

static int pwmToPct(int pwm) {
  return (clampPwm(pwm) * 100 + PWM_MAX / 2) / PWM_MAX;
}

static String stateJson() {
  char buf[256];
  snprintf(buf, sizeof(buf),
           "{\"power\":%s,\"full\":%s,\"anim\":%s,\"dim\":%d,\"fullLevel\":%d,"
           "\"dimPwm\":%d,\"fullPwm\":%d,\"recovery\":%s,\"version\":\"%s\"}",
           powerOn ? "true" : "false", fullOverride ? "true" : "false",
           animActive ? "true" : "false", pwmToPct(dimLevel), pwmToPct(fullLevel),
           dimLevel, fullLevel, recoveryMode ? "true" : "false", FW_VERSION);
  return String(buf);
}

// ---------------------------------------------------------------- HTTP API
static void sendJson(int code, const String &body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", body);
}

static void handleState() {
  sendJson(200, stateJson());
}

static void handleSet() {
  bool changed = false;
  if (server.hasArg("power")) { powerOn = server.arg("power").toInt() != 0; changed = true; }
  if (server.hasArg("full"))  { fullOverride = server.arg("full").toInt() != 0; changed = true; }
  if (server.hasArg("dim"))   { dimLevel = pctToPwm(server.arg("dim").toInt()); changed = true; }
  if (server.hasArg("fullLevel")) { fullLevel = pctToPwm(server.arg("fullLevel").toInt()); changed = true; }
  if (server.hasArg("anim")) {
    if (server.arg("anim").toInt() != 0) startAnimation();
    else animActive = false;
    changed = true;
  }
  if (changed) {
    updateLeds();
    syncBlynk();
  }
  sendJson(changed ? 200 : 400, stateJson());
}

static void handleInfo() {
  char buf[320];
  snprintf(buf, sizeof(buf),
           "{\"version\":\"%s\",\"uptime\":%lu,\"heap\":%u,\"rssi\":%d,"
           "\"ip\":\"%s\",\"mac\":\"%s\",\"reset\":\"%s\",\"crashCount\":%u,"
           "\"sketchSize\":%u,\"freeSketchSpace\":%u}",
           FW_VERSION, (unsigned long)(millis() / 1000), ESP.getFreeHeap(), WiFi.RSSI(),
           WiFi.localIP().toString().c_str(), WiFi.macAddress().c_str(),
           ESP.getResetReason().c_str(), readCrashCount(),
           ESP.getSketchSize(), ESP.getFreeSketchSpace());
  sendJson(200, String(buf));
}

static String deviceSerial() {
  char s[16];
  snprintf(s, sizeof(s), "%08X", ESP.getChipId());
  return String(s);
}

static void startServices() {
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/set", HTTP_GET, handleSet);
  server.on("/api/info", HTTP_GET, handleInfo);
  server.on("/description.xml", HTTP_GET, []() { SSDP.schema(server.client()); });
  server.onNotFound([]() { sendJson(404, "{\"error\":\"not found\"}"); });
  server.begin();

  SSDP.setSchemaURL("description.xml");
  SSDP.setHTTPPort(80);
  SSDP.setName("Merdiven LED");
  SSDP.setSerialNumber(deviceSerial());
  SSDP.setURL("/");
  SSDP.setModelName("StairLED");
  SSDP.setModelNumber(FW_VERSION);
  SSDP.setManufacturer("DIY");
  SSDP.setDeviceType("urn:schemas-upnp-org:device:StairLed:1");
  SSDP.begin();

#if USE_BLYNK
  Blynk.config(BLYNK_AUTH_TOKEN);   // bağlanmaz; bağlantı loop'ta, zaman aşımıyla
  lastBlynkTry = millis() - BLYNK_RETRY_MS; // ilk denemeyi hemen yap
#endif

  servicesStarted = true;
  Serial.println("Servisler başladı (HTTP, SSDP, Blynk).");
}

// ---------------------------------------------------------------- Blynk
#if USE_BLYNK
static void syncBlynk() {
  if (!Blynk.connected()) return;
  Blynk.virtualWrite(V5, fullOverride ? 1 : 0);
  Blynk.virtualWrite(V6, (fullOverride || !powerOn) ? 1 : 0);
  Blynk.virtualWrite(V7, animActive ? 1 : 0);
  Blynk.virtualWrite(V8, dimLevel);
  Blynk.virtualWrite(V9, fullLevel);
}

// Eski uygulamadaki V5/V6 mantığı: V6 açıkken V5 tam/kapalı seçer.
static int blynkV5 = 0, blynkV6 = 0;
static void applyBlynkOverride() {
  if (blynkV6) {
    fullOverride = blynkV5 != 0;
    powerOn = blynkV5 != 0;
  } else {
    fullOverride = false;
    powerOn = true;
  }
}

BLYNK_WRITE(V5) { blynkV5 = param.asInt(); applyBlynkOverride(); }
BLYNK_WRITE(V6) { blynkV6 = param.asInt(); applyBlynkOverride(); }
BLYNK_WRITE(V7) { if (param.asInt()) startAnimation(); else animActive = false; }
BLYNK_WRITE(V8) { dimLevel = clampPwm(param.asInt()); }
BLYNK_WRITE(V9) { fullLevel = clampPwm(param.asInt()); }

BLYNK_CONNECTED() {
  // Uygulamadaki değerleri yükleme: kartın durumu esas; uygulamayı güncelle.
  syncBlynk();
}

static void handleBlynk() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (Blynk.connected()) {
    Blynk.run();
    return;
  }
  // Bağlı değilken Blynk.run() çağırmıyoruz: kendi kendine uzun süre bloklayabilir.
  if (millis() - lastBlynkTry >= BLYNK_RETRY_MS) {
    lastBlynkTry = millis();
    Blynk.connect(BLYNK_CONNECT_TIMEOUT_MS);
  }
}
#else
static void syncBlynk() {}
static void handleBlynk() {}
#endif

// ---------------------------------------------------------------- OTA
static void startOTA() {
  if (otaStarted) return;
  ArduinoOTA.setHostname(HOSTNAME);
#ifdef OTA_PASSWORD
  ArduinoOTA.setPassword(OTA_PASSWORD);
#endif
  ArduinoOTA.onStart([]() {
    otaInProgress = true;
    Serial.println("OTA başladı...");
  });
  ArduinoOTA.onEnd([]() {
    Serial.println("\nOTA tamamlandı.");
    writeCrashCount(0);   // yeni kod temiz başlasın
  });
  ArduinoOTA.onProgress([](unsigned int p, unsigned int t) {
    if (t) Serial.printf("Yükleniyor: %u%%\r", (unsigned)((uint64_t)p * 100 / t));
  });
  ArduinoOTA.onError([](ota_error_t error) {
    otaInProgress = false;
    Serial.printf("OTA HATA [%u]\n", error);
  });
  ArduinoOTA.begin();
  otaStarted = true;
  Serial.println("OTA hazır.");
}

// ---------------------------------------------------------------- Wi-Fi
static void handleWifi() {
  bool connected = WiFi.status() == WL_CONNECTED;

  if (connected) {
    if (!otaStarted) {
      Serial.print("Wi-Fi bağlı: ");
      Serial.println(WiFi.localIP());
      startOTA();
    }
    if (apMode) {               // ev ağı geri geldi: AP'yi kapat
      apMode = false;
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      Serial.println("Ev ağına bağlandı, AP kapatıldı.");
    }
    return;
  }

  // Bağlı değil: süre dolunca AP aç (STA denemeye devam eder, AP_STA modu)
  if (!apMode && millis() > WIFI_AP_FALLBACK_MS && !servicesStarted) {
    apMode = true;
    IPAddress apIP(192, 168, 10, 1);
    IPAddress subnet(255, 255, 255, 0);
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAPConfig(apIP, apIP, subnet);
    WiFi.softAP("ESP_AP", "esp123456");
    Serial.print("Wi-Fi yok, AP açıldı: ");
    Serial.println(WiFi.softAPIP());
    startOTA();
  }
}

// ---------------------------------------------------------------- setup / loop
void setup() {
  Serial.begin(115200);
  Serial.println();
  Serial.printf("Merdiven LED v%s\n", FW_VERSION);

  analogWriteRange(PWM_MAX);
  for (int i = 0; i < LED_COUNT; i++) {
    pinMode(ledPins[i], OUTPUT);
    writeLED(i, fullLevel);     // açılışta tam yan (eski davranış)
  }

  evaluateResetReason();

  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.hostname(HOSTNAME);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.println("Wi-Fi bağlanıyor (bloklamadan)...");
}

void loop() {
  handleWifi();
  if (otaStarted) ArduinoOTA.handle();

  if (otaInProgress) {          // OTA sırasında başka hiçbir şey yapma
    yield();
    return;
  }

  uint32_t nowMs = millis();

  if (!stableMarked && nowMs > STABLE_MS) {   // uzun süre çökmeden çalıştı
    writeCrashCount(0);
    stableMarked = true;
  }

  if (!recoveryMode && !servicesStarted && nowMs > SAFE_WINDOW_MS &&
      WiFi.status() == WL_CONNECTED) {
    startServices();
  }

  if (servicesStarted) {
    server.handleClient();
    handleBlynk();
  }

  if (nowMs > SAFE_WINDOW_MS || recoveryMode || apMode) {
    updateLeds();
  }

  delay(10);   // Wi-Fi yığınına zaman tanı; OTA'yı geciktirmeyecek kadar kısa
}
