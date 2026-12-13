/*
  Merdiven LED kontrolü — ESP8266 (NodeMCU v2)  v3
  Kontrol: SmartThings (Edge sürücüsü) + yerleşik web sayfası (http://<kart-ip>/)
  Bulut bağımlılığı yok: hub veya internet olmadan da yerel ağdan çalışır.

  ============================  OTA GÜVENLİK KURALLARI  ============================
  Bu kart dolabın içinde gömülü; tek yükleme yolu OTA. Bu yüzden:
   1. setup() içinde HİÇBİR bloklayıcı çağrı yok. OTA, Wi-Fi bağlanır bağlanmaz başlar.
   2. loop() içinde uzun delay() yok; animasyonlar millis() ile çalışır.
   3. Açılıştan sonraki SAFE_WINDOW_MS boyunca yalnızca Wi-Fi + OTA çalışır
      (LED'ler kayıtlı son durumda sabit yanar).
   4. Art arda CRASH_LIMIT kez çökme (exception/WDT) olursa kart "kurtarma modu"na
      girer: sadece Wi-Fi + OTA çalışır, LED'ler tam yanar. Düzgün bir OTA yüklemesi
      ya da elektrik kesilip gelmesi bu modu sıfırlar.
   5. OTA sürerken diğer tüm işler (HTTP, animasyon, flash'a kayıt) duraklatılır.
  =================================================================================

  Basamak numarası: 1 = en alt basamak. Kablolama ters ise ayarlardan "ters sıra" açılır.

  Ezan modu: vakitler kartta, Diyanet yöntemiyle Ankara (Etimesgut dahil merkez) için
  hesaplanır (prayer_times.h); saat internetten (NTP) alınır. Ezan vaktinde 5 dakika boyunca
  vakit sırası kadar alt basamak nefes gibi yanar: Sabah 1, Öğle 2, İkindi 3, Akşam 4, Yatsı 5.
  Saat bilinmiyorsa (internet yok, açılıştan sonra henüz eşitlenmedi) desen gösterilmez.

  Yerel HTTP API (port 80):
    GET /                                   -> web kontrol sayfası
    GET /api/state                          -> JSON durum
    GET /api/set?power=0|1                  -> tüm basamaklar aç/kapat
    GET /api/set?level=0..100               -> tüm basamakların seviyesi (%)  (eski ad: dim)
    GET /api/set?full=0|1                   -> tam parlaklık zorlaması
    GET /api/set?fullLevel=0..100           -> tam parlaklık / animasyon seviyesi (%)
    GET /api/set?anim=<id|anahtar>&dur=sn   -> animasyon başlat (0/none = durdur)
    GET /api/set?reverse=0|1                -> basamak sırasını ters çevir
    GET /api/set?ezan=0|1                   -> ezan modu (vakitlerde basamak deseni)
    GET /api/set?sabahOfs=0..90             -> sabah ezanı imsaktan kaç dk sonra
    GET /api/set?ezanTest=1..5              -> deseni 20 sn önizle (0 = bitir)
    GET /api/set?ezanSkip=1                 -> şu anki ezan desenini bitir
    GET /api/led?n=1..6&on=0|1&level=0..100 -> tek basamak
    GET /api/anims                          -> animasyon listesi
    GET /api/ezan                           -> bugünün vakitleri
    GET /api/info                           -> sürüm, uptime, heap, reset nedeni
    GET /description.xml                    -> SSDP cihaz tanımı (SmartThings keşfi)

  | LED  | NodeMCU Pin  |
  | ---- | ------------ |
  | LED1 | D1 (GPIO5)   |
  | LED2 | D2 (GPIO4)   |
  | LED3 | D5 (GPIO14)  |
  | LED4 | D6 (GPIO12)  |
  | LED5 | D7 (GPIO13)  |
  | LED6 | D8 (GPIO15)  |

  secrets.h içinde gerekenler: WIFI_SSID, WIFI_PASSWORD, AP_SSID, AP_PASSWORD (8-63 karakter)
  İsteğe bağlı: #define OTA_PASSWORD "..."   // tanımlanırsa OTA şifreli olur
*/

#include "secrets.h"

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ESP8266SSDP.h>
#include <ArduinoOTA.h>
#include <EEPROM.h>
#include <math.h>
#include <time.h>
#include "prayer_times.h"
#include "web_ui.h"

static_assert(sizeof(AP_PASSWORD) - 1 >= 8 && sizeof(AP_PASSWORD) - 1 <= 63,
              "secrets.h: AP_PASSWORD 8-63 karakter olmali (WPA2)");

// ---------------------------------------------------------------- ayarlar
#define FW_VERSION "3.1.0"
static const char *HOSTNAME = "esp-led-system";

static const uint32_t SAFE_WINDOW_MS      = 30000;   // açılışta sadece Wi-Fi + OTA
static const uint32_t WIFI_AP_FALLBACK_MS = 60000;   // açılışta bu sürede bağlanamazsa AP aç
static const uint32_t STABLE_MS           = 300000;  // bu kadar çalışınca çökme sayacı sıfırlanır
static const uint8_t  CRASH_LIMIT         = 3;
static const uint32_t SAVE_DELAY_MS       = 5000;    // son değişiklikten bu kadar sonra flash'a yaz
static const uint32_t ANIM_MAX_SEC        = 3600;
static const uint32_t EZAN_SHOW_SEC       = 300;     // ezan deseni süresi
static const uint32_t EZAN_TEST_MS        = 20000;   // önizleme süresi
static const char    *TZ_TURKEY           = "<+03>-3";

static const int PWM_MAX = 1023;
static const int LED_COUNT = 6;
const int ledPins[LED_COUNT] = {D1, D2, D5, D6, D7, D8};

// ---------------------------------------------------------------- durum
// Diziler BASAMAK sırasında tutulur (0 = en alt). Pin eşlemesi posToLed() ile.
bool ledOn[LED_COUNT]    = {true, true, true, true, true, true};
int  ledLevel[LED_COUNT] = {400, 400, 400, 400, 400, 400};   // 0..PWM_MAX
bool fullOverride = false;
int  fullLevel    = PWM_MAX;
bool reverseOrder = false;

// animasyon
struct AnimDef {
  const char *key;
  const char *name;
  uint16_t defaultSec;
};
static const AnimDef ANIMS[] = {
  {"none",        "Kapalı",           0},
  {"cascade",     "Sırayla Yan",      11},
  {"waveUp",      "Dalga Yukarı",     10},
  {"waveDown",    "Dalga Aşağı",      10},
  {"breathe",     "Nefes",            12},
  {"blink",       "Yanıp Sönme",      8},
  {"scanner",     "Kayan Işık",       10},
  {"twinkle",     "Yıldız",           15},
  {"zebra",       "Zebra",            8},
  {"welcomeUp",   "Karşılama Yukarı", 30},
  {"welcomeDown", "Karşılama Aşağı",  30},
};
static const int ANIM_COUNT = sizeof(ANIMS) / sizeof(ANIMS[0]);

int      animId      = 0;      // 0 = yok
uint32_t animStartMs = 0;
uint32_t animDurMs   = 0;
int      twinkleBuf[LED_COUNT] = {0};
uint32_t twinkleLastDecay = 0, twinkleLastSpark = 0;

// ezan modu
static const char *const VAKIT_NAMES[5] = {"Sabah", "Öğle", "İkindi", "Akşam", "Yatsı"};
static const int VAKIT_IDX[5] = {prayer::IMSAK, prayer::OGLE, prayer::IKINDI, prayer::AKSAM, prayer::YATSI};
bool     ezanEnabled   = true;
uint8_t  sabahOfs      = 0;      // sabah ezanı imsaktan kaç dk sonra
bool     timeStarted   = false;
int      vakitDay      = -1;     // vakitMin'in hesaplandığı gün (tm_yday), -1 = yeniden hesapla
int      vakitMin[5]   = {0};    // günün başından dakika
int      ezanActive    = 0;      // 1..5 = şu an gösterilen vakit
uint32_t ezanLeftSec   = 0;
int      ezanSkipped   = 0;      // atlanan vaktin numarası (aynı gün)
int      ezanTest      = 0;      // önizleme
uint32_t ezanTestStart = 0;
uint32_t lastEzanTick  = 0;

// sistem
bool otaStarted    = false;
bool otaInProgress = false;
bool httpStarted   = false;
bool ssdpStarted   = false;
bool apMode        = false;
bool recoveryMode  = false;
bool stableMarked  = false;
bool saveDirty     = false;
uint32_t lastChangeMs = 0;
int lastPwm[LED_COUNT] = {-1, -1, -1, -1, -1, -1};

ESP8266WebServer server(80);

// ---------------------------------------------------------------- çökme sayacı (RTC bellek)
// RTC user memory, yazılımsal reset/çökmede korunur, elektrik kesilince kaybolur.
struct RtcCrash {
  uint32_t magic;
  uint32_t count;
};
static const uint32_t RTC_MAGIC = 0x5354524C; // "STRL"
static const uint32_t RTC_OFFSET = 32;        // eboot komut alanından (0..31) uzak dur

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

// ---------------------------------------------------------------- kalıcı ayarlar (EEPROM)
struct SettingsV1 {          // v3.0 düzeni; yükseltmede okunup v2'ye aktarılır
  uint32_t magic;
  uint8_t  version;
  uint8_t  reverse;
  uint8_t  ledOn[LED_COUNT];
  uint16_t ledLevel[LED_COUNT];
  uint16_t fullLevel;
  uint32_t crc;
};
struct Settings {
  uint32_t magic;
  uint8_t  version;
  uint8_t  reverse;
  uint8_t  ledOn[LED_COUNT];
  uint16_t ledLevel[LED_COUNT];
  uint16_t fullLevel;
  uint8_t  ezan;
  uint8_t  sabahOfs;
  uint32_t crc;
};
static const uint32_t SETTINGS_MAGIC = 0x4C454453; // "LEDS"
static const uint8_t  SETTINGS_VERSION = 2;

static void markChanged();

static uint32_t crc32(const uint8_t *d, size_t n) {
  uint32_t c = 0xFFFFFFFF;
  while (n--) {
    c ^= *d++;
    for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320 & (0 - (c & 1)));
  }
  return ~c;
}

static inline int clampPwm(int v) {
  return v < 0 ? 0 : (v > PWM_MAX ? PWM_MAX : v);
}

static void loadSettings() {
  Settings s;
  EEPROM.get(0, s);
  if (s.magic == SETTINGS_MAGIC && s.version == SETTINGS_VERSION &&
      s.crc == crc32((const uint8_t *)&s, offsetof(Settings, crc))) {
    ezanEnabled = s.ezan != 0;
    sabahOfs = s.sabahOfs > 90 ? 90 : s.sabahOfs;
  } else {
    SettingsV1 v1;                   // eski sürümden yükseltme: ışık ayarlarını koru
    EEPROM.get(0, v1);
    if (v1.magic != SETTINGS_MAGIC || v1.version != 1 ||
        v1.crc != crc32((const uint8_t *)&v1, offsetof(SettingsV1, crc))) {
      Serial.println("Kayıtlı ayar yok, varsayılanlar kullanılıyor.");
      return;
    }
    memcpy(&s, &v1, offsetof(SettingsV1, crc));
    Serial.println("v1 ayarları aktarıldı.");
    markChanged();                   // yeni düzende kaydet
  }
  reverseOrder = s.reverse != 0;
  for (int i = 0; i < LED_COUNT; i++) {
    ledOn[i] = s.ledOn[i] != 0;
    ledLevel[i] = clampPwm(s.ledLevel[i]);
  }
  fullLevel = clampPwm(s.fullLevel);
  Serial.println("Kayıtlı ayarlar yüklendi.");
}

static void saveSettings() {
  Settings s;
  memset(&s, 0, sizeof(s));
  s.magic = SETTINGS_MAGIC;
  s.version = SETTINGS_VERSION;
  s.reverse = reverseOrder ? 1 : 0;
  for (int i = 0; i < LED_COUNT; i++) {
    s.ledOn[i] = ledOn[i] ? 1 : 0;
    s.ledLevel[i] = (uint16_t)ledLevel[i];
  }
  s.fullLevel = (uint16_t)fullLevel;
  s.ezan = ezanEnabled ? 1 : 0;
  s.sabahOfs = sabahOfs;
  s.crc = crc32((const uint8_t *)&s, offsetof(Settings, crc));

  Settings old;
  EEPROM.get(0, old);
  if (memcmp(&old, &s, sizeof(s)) == 0) return;  // değişmediyse flash'ı yıpratma
  // not: v1'den geçişte eski yapı daha kısa; memcmp farkı görür ve yazar
  EEPROM.put(0, s);
  EEPROM.commit();
  Serial.println("Ayarlar kaydedildi.");
}

static void markChanged() {
  saveDirty = true;
  lastChangeMs = millis();
}

// ---------------------------------------------------------------- LED çıkışı
static inline int posToLed(int pos) {
  return reverseOrder ? (LED_COUNT - 1 - pos) : pos;
}

static void writePos(int pos, int value) {
  int i = posToLed(pos);
  value = clampPwm(value);
  if (lastPwm[i] != value) {      // gereksiz analogWrite çağrısı yapma
    analogWrite(ledPins[i], value);
    lastPwm[i] = value;
  }
}

static int normalLevel(int pos) {
  if (fullOverride) return fullLevel;
  return ledOn[pos] ? ledLevel[pos] : 0;
}

static void writeNormal() {
  for (int p = 0; p < LED_COUNT; p++) writePos(p, normalLevel(p));
}

// ---------------------------------------------------------------- animasyonlar
static int findAnim(const String &v) {
  if (v.length() == 0) return -1;
  bool numeric = true;
  for (size_t k = 0; k < v.length(); k++) if (!isDigit(v[k])) numeric = false;
  if (numeric) {
    int id = v.toInt();
    return (id >= 0 && id < ANIM_COUNT) ? id : -1;
  }
  for (int id = 0; id < ANIM_COUNT; id++)
    if (v.equalsIgnoreCase(ANIMS[id].key)) return id;
  return -1;
}

static void startAnimation(int id, uint32_t sec) {
  if (id <= 0 || id >= ANIM_COUNT) {
    animId = 0;
    return;
  }
  if (sec == 0) sec = ANIMS[id].defaultSec;
  if (sec > ANIM_MAX_SEC) sec = ANIM_MAX_SEC;
  animId = id;
  animStartMs = millis();
  animDurMs = sec * 1000UL;
  for (int p = 0; p < LED_COUNT; p++) twinkleBuf[p] = 0;
  twinkleLastDecay = twinkleLastSpark = animStartMs;
  Serial.printf("Animasyon: %s (%u sn)\n", ANIMS[id].key, sec);
}

// 0..1000 arası "yakınlık" -> parlaklık (tepe noktası etrafında üçgen)
static int bandLevel(int posMilli, int headMilli, int widthMilli, int peak) {
  int d = abs(posMilli - headMilli);
  if (d >= widthMilli) return 0;
  return (int)((long)peak * (widthMilli - d) / widthMilli);
}

// Bir animasyon karesi hesaplar; out[] basamak sırasındadır.
static void animFrame(uint32_t t, int out[LED_COUNT]) {
  const int F = fullLevel;
  switch (animId) {
    case 1: { // Sırayla Yan (orijinal animasyon): sırayla yanar, sonra yanıp söner
      uint32_t tt = t % 11100;
      if (tt < 1800) {
        int upto = tt / 300;
        for (int p = 0; p < LED_COUNT; p++) out[p] = (p <= upto) ? F : normalLevel(p);
      } else {
        int j = (tt - 1800) / 300;
        for (int p = 0; p < LED_COUNT; p++) out[p] = (p % ((j % 2) ? 2 : 1) == 0) ? F : 0;
      }
      break;
    }
    case 2:   // Dalga Yukarı
    case 3: { // Dalga Aşağı
      int head = (int)((t % 1500) * 8000UL / 1500) - 1000;   // -1000..7000 (milli-basamak)
      for (int p = 0; p < LED_COUNT; p++) {
        int pp = (animId == 2) ? p : (LED_COUNT - 1 - p);
        out[p] = bandLevel(pp * 1000, head, 1500, F);
      }
      break;
    }
    case 4: { // Nefes
      float ph = (t % 4000) / 4000.0f;
      float v = (1.0f - cosf(ph * 2.0f * (float)PI)) * 0.5f;
      int lvl = (int)(F * v * v);
      for (int p = 0; p < LED_COUNT; p++) out[p] = lvl;
      break;
    }
    case 5: { // Yanıp Sönme
      int lvl = ((t / 500) % 2) ? 0 : F;
      for (int p = 0; p < LED_COUNT; p++) out[p] = lvl;
      break;
    }
    case 6: { // Kayan Işık (aşağı-yukarı gidip gelir)
      uint32_t x = t % 2400;
      int head = (x < 1200) ? (int)(x * 5000UL / 1200) : (int)((2400 - x) * 5000UL / 1200);
      for (int p = 0; p < LED_COUNT; p++) out[p] = bandLevel(p * 1000, head, 1200, F);
      break;
    }
    case 7: { // Yıldız (rastgele parıltı)
      uint32_t now = millis();
      if (now - twinkleLastDecay >= 30) {
        twinkleLastDecay = now;
        for (int p = 0; p < LED_COUNT; p++) twinkleBuf[p] = twinkleBuf[p] * 88 / 100;
      }
      if (now - twinkleLastSpark >= 180) {
        twinkleLastSpark = now;
        twinkleBuf[random(LED_COUNT)] = F;
      }
      for (int p = 0; p < LED_COUNT; p++) out[p] = twinkleBuf[p];
      break;
    }
    case 8: { // Zebra (tek/çift basamaklar sırayla)
      int phase = (t / 600) % 2;
      for (int p = 0; p < LED_COUNT; p++) out[p] = ((p + phase) % 2 == 0) ? F : 0;
      break;
    }
    case 9:    // Karşılama Yukarı
    case 10: { // Karşılama Aşağı: basamak basamak yanar, bekler, normale söner
      const uint32_t stepMs = 250, fadeMs = 1500;
      uint32_t fadeStart = (animDurMs > fadeMs) ? animDurMs - fadeMs : 0;
      for (int p = 0; p < LED_COUNT; p++) {
        int pp = (animId == 9) ? p : (LED_COUNT - 1 - p);
        int base = normalLevel(p);
        int lvl;
        uint32_t on = pp * stepMs;
        if (t < on) lvl = base;
        else if (t < on + stepMs) lvl = base + (long)(F - base) * (long)(t - on) / (long)stepMs;
        else lvl = F;
        if (t >= fadeStart) {
          uint32_t k = t - fadeStart;
          if (k > fadeMs) k = fadeMs;
          lvl = F + (long)(base - F) * (long)k / (long)fadeMs;
        }
        out[p] = lvl;
      }
      break;
    }
    default:
      for (int p = 0; p < LED_COUNT; p++) out[p] = normalLevel(p);
  }
}

// ---------------------------------------------------------------- ezan modu
static bool timeValid() {
  return time(nullptr) > 1700000000;   // NTP ile eşitlendi mi
}

static void startTimeSync() {
  if (timeStarted) return;
  configTime(TZ_TURKEY, "pool.ntp.org", "time.google.com", "tr.pool.ntp.org");  // bloklamaz
  timeStarted = true;
  Serial.println("Saat eşitleme (NTP) başladı.");
}

// Saniyede bir: bugünün vakitlerini (gerekirse) hesapla, gösterilecek vakti bul.
static void ezanTick() {
  ezanActive = 0;
  ezanLeftSec = 0;
  if (!timeValid()) return;
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);
  if (lt.tm_yday != vakitDay) {
    int out[prayer::COUNT];
    prayer::compute(lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, out);
    for (int k = 0; k < 5; k++) vakitMin[k] = out[VAKIT_IDX[k]];
    vakitMin[0] += sabahOfs;
    ezanSkipped = 0;                 // yeni gün / yeni ayar: atlamayı unut
    vakitDay = lt.tm_yday;
    Serial.printf("Vakitler: %02d:%02d %02d:%02d %02d:%02d %02d:%02d %02d:%02d\n",
                  vakitMin[0] / 60, vakitMin[0] % 60, vakitMin[1] / 60, vakitMin[1] % 60,
                  vakitMin[2] / 60, vakitMin[2] % 60, vakitMin[3] / 60, vakitMin[3] % 60,
                  vakitMin[4] / 60, vakitMin[4] % 60);
  }
  if (!ezanEnabled) return;
  int32_t sec = lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec;
  for (int k = 0; k < 5; k++) {
    int32_t start = (int32_t)vakitMin[k] * 60;
    if (sec >= start && sec < start + (int32_t)EZAN_SHOW_SEC) {
      if (ezanSkipped == k + 1) return;
      ezanActive = k + 1;
      ezanLeftSec = start + EZAN_SHOW_SEC - sec;
      return;
    }
  }
  if (ezanSkipped) ezanSkipped = 0;   // vakit penceresi bitti
}

// Sıradaki vakit (0..4), bugün kalmadıysa -1
static int nextVakit() {
  if (!timeValid() || vakitDay < 0) return -1;
  time_t now = time(nullptr);
  struct tm lt;
  localtime_r(&now, &lt);
  int m = lt.tm_hour * 60 + lt.tm_min;
  for (int k = 0; k < 5; k++) if (vakitMin[k] > m) return k;
  return -1;
}

// Vakit sırası kadar alt basamak nefes gibi yanar, diğerleri söner.
static void ezanFrame(int n, uint32_t t, int out[LED_COUNT]) {
  float ph = (t % 3000) / 3000.0f;
  float v = (1.0f - cosf(ph * 2.0f * (float)PI)) * 0.5f;
  int lvl = (int)(fullLevel * (0.15f + 0.85f * v));
  for (int p = 0; p < LED_COUNT; p++) out[p] = (p < n) ? lvl : 0;
}

static int ezanShowing() {
  if (ezanTest > 0) {
    if (millis() - ezanTestStart < EZAN_TEST_MS) return ezanTest;
    ezanTest = 0;
  }
  return ezanActive;
}

static void updateLeds() {
  if (recoveryMode) {               // kurtarma: sabit tam yan
    for (int p = 0; p < LED_COUNT; p++) writePos(p, PWM_MAX);
    return;
  }
  int ez = ezanShowing();
  if (ez > 0 && (ezanTest > 0 || animId == 0)) {   // önizleme her şeyin önünde; ezan animasyondan sonra
    int out[LED_COUNT];
    ezanFrame(ez, millis(), out);
    for (int p = 0; p < LED_COUNT; p++) writePos(p, out[p]);
    return;
  }
  if (animId > 0) {
    uint32_t t = millis() - animStartMs;
    if (t >= animDurMs) {
      animId = 0;
    } else {
      int out[LED_COUNT];
      animFrame(t, out);
      for (int p = 0; p < LED_COUNT; p++) writePos(p, out[p]);
      return;
    }
  }
  if (ez > 0) {                      // animasyon az önce bitti, ezan vakti sürüyor
    int out[LED_COUNT];
    ezanFrame(ez, millis(), out);
    for (int p = 0; p < LED_COUNT; p++) writePos(p, out[p]);
    return;
  }
  writeNormal();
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

static bool anyOn() {
  for (int p = 0; p < LED_COUNT; p++) if (ledOn[p]) return true;
  return false;
}

// Ana seviye: açık basamakların en yükseği (hepsi kapalıysa tümünün en yükseği)
static int masterLevel() {
  int m = 0;
  bool any = anyOn();
  for (int p = 0; p < LED_COUNT; p++)
    if ((!any || ledOn[p]) && ledLevel[p] > m) m = ledLevel[p];
  return m;
}

static String stateJson() {
  String s;
  s.reserve(640);
  s += F("{\"power\":");      s += anyOn() ? F("true") : F("false");
  s += F(",\"dim\":");        s += pwmToPct(masterLevel());
  s += F(",\"full\":");       s += fullOverride ? F("true") : F("false");
  s += F(",\"fullLevel\":");  s += pwmToPct(fullLevel);
  s += F(",\"anim\":");       s += animId > 0 ? F("true") : F("false");
  s += F(",\"animId\":");     s += animId;
  s += F(",\"animName\":\""); s += ANIMS[animId].name; s += '"';
  uint32_t left = 0;
  if (animId > 0) {
    uint32_t el = millis() - animStartMs;
    left = el < animDurMs ? (animDurMs - el + 999) / 1000 : 0;
  }
  s += F(",\"animLeft\":");   s += left;
  s += F(",\"leds\":[");
  for (int p = 0; p < LED_COUNT; p++) {
    if (p) s += ',';
    s += '['; s += ledOn[p] ? 1 : 0; s += ','; s += pwmToPct(ledLevel[p]); s += ']';
  }
  s += F("],\"reverse\":");   s += reverseOrder ? F("true") : F("false");
  s += F(",\"recovery\":");   s += recoveryMode ? F("true") : F("false");
  int ez = ezanShowing();
  s += F(",\"ezan\":");       s += ezanEnabled ? F("true") : F("false");
  s += F(",\"timeOk\":");     s += timeValid() ? F("true") : F("false");
  s += F(",\"ezanActive\":"); s += ez;
  s += F(",\"ezanName\":\""); if (ez > 0) s += VAKIT_NAMES[ez - 1]; s += '"';
  s += F(",\"ezanLeft\":");   s += (ezanTest > 0) ? 0 : ezanLeftSec;
  int nv = nextVakit();
  s += F(",\"next\":\"");
  if (nv >= 0) {
    char b[24];
    snprintf(b, sizeof(b), "%s %02d:%02d", VAKIT_NAMES[nv], vakitMin[nv] / 60, vakitMin[nv] % 60);
    s += b;
  }
  s += '"';
  s += F(",\"sabahOfs\":");   s += sabahOfs;
  s += F(",\"version\":\"" FW_VERSION "\"}");
  return s;
}

// ---------------------------------------------------------------- HTTP API
static void sendJson(int code, const String &body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", body);
}

static void handleRoot() {
  server.sendHeader("Cache-Control", "no-store");
  server.send_P(200, "text/html; charset=utf-8", WEB_UI_HTML);
}

static void handleState() {
  sendJson(200, stateJson());
}

static void handleSet() {
  bool changed = false, persist = false;

  if (server.hasArg("power")) {
    bool on = server.arg("power").toInt() != 0;
    for (int p = 0; p < LED_COUNT; p++) ledOn[p] = on;
    if (!on) { animId = 0; fullOverride = false; }
    changed = persist = true;
  }
  String lv = server.hasArg("level") ? server.arg("level") : server.arg("dim");
  if (lv.length()) {
    int pwm = pctToPwm(lv.toInt());
    for (int p = 0; p < LED_COUNT; p++) ledLevel[p] = pwm;
    changed = persist = true;
  }
  if (server.hasArg("full")) { fullOverride = server.arg("full").toInt() != 0; changed = true; }
  if (server.hasArg("fullLevel")) {
    fullLevel = pctToPwm(server.arg("fullLevel").toInt());
    changed = persist = true;
  }
  if (server.hasArg("reverse")) {
    reverseOrder = server.arg("reverse").toInt() != 0;
    for (int i = 0; i < LED_COUNT; i++) lastPwm[i] = -1;   // tüm pinleri yeniden yaz
    changed = persist = true;
  }
  if (server.hasArg("ezan")) {
    ezanEnabled = server.arg("ezan").toInt() != 0;
    ezanTick();
    changed = persist = true;
  }
  if (server.hasArg("sabahOfs")) {
    long v = server.arg("sabahOfs").toInt();
    sabahOfs = v < 0 ? 0 : (v > 90 ? 90 : (uint8_t)v);
    vakitDay = -1;                   // yeniden hesapla
    ezanTick();
    changed = persist = true;
  }
  if (server.hasArg("ezanTest")) {
    long v = server.arg("ezanTest").toInt();
    ezanTest = (v >= 1 && v <= 5) ? (int)v : 0;
    ezanTestStart = millis();
    changed = true;
  }
  if (server.hasArg("ezanSkip")) {
    ezanTest = 0;
    if (ezanActive > 0) ezanSkipped = ezanActive;
    ezanTick();
    changed = true;
  }
  if (server.hasArg("anim")) {
    String a = server.arg("anim");
    int id = findAnim(a);
    if (id < 0) {
      sendJson(400, F("{\"error\":\"bilinmeyen animasyon\"}"));
      return;
    }
    long d = server.hasArg("dur") ? server.arg("dur").toInt() : 0;
    uint32_t dur = d > 0 ? (uint32_t)d : 0;
    startAnimation(id, dur);
    changed = true;
  }

  if (!changed) {
    sendJson(400, F("{\"error\":\"parametre yok\"}"));
    return;
  }
  if (persist) markChanged();
  updateLeds();
  sendJson(200, stateJson());
}

static void handleLed() {
  int n = server.arg("n").toInt();
  if (n < 1 || n > LED_COUNT) {
    sendJson(400, F("{\"error\":\"n 1..6 olmalı\"}"));
    return;
  }
  int p = n - 1;
  bool changed = false;
  if (server.hasArg("on"))    { ledOn[p] = server.arg("on").toInt() != 0; changed = true; }
  if (server.hasArg("level")) { ledLevel[p] = pctToPwm(server.arg("level").toInt()); changed = true; }
  if (!changed) {
    sendJson(400, F("{\"error\":\"on veya level gerekli\"}"));
    return;
  }
  markChanged();
  updateLeds();
  sendJson(200, stateJson());
}

static void handleAnims() {
  String s;
  s.reserve(700);
  s += '[';
  for (int id = 0; id < ANIM_COUNT; id++) {
    if (id) s += ',';
    s += F("{\"id\":");    s += id;
    s += F(",\"key\":\""); s += ANIMS[id].key;
    s += F("\",\"name\":\""); s += ANIMS[id].name;
    s += F("\",\"sec\":"); s += ANIMS[id].defaultSec;
    s += '}';
  }
  s += ']';
  sendJson(200, s);
}

static void handleEzan() {
  String s;
  s.reserve(300);
  s += F("{\"timeOk\":"); s += timeValid() ? F("true") : F("false");
  s += F(",\"enabled\":"); s += ezanEnabled ? F("true") : F("false");
  s += F(",\"sabahOfs\":"); s += sabahOfs;
  s += F(",\"vakitler\":[");
  if (vakitDay >= 0) {
    for (int k = 0; k < 5; k++) {
      char b[40];
      snprintf(b, sizeof(b), "%s{\"name\":\"%s\",\"time\":\"%02d:%02d\"}", k ? "," : "",
               VAKIT_NAMES[k], vakitMin[k] / 60, vakitMin[k] % 60);
      s += b;
    }
  }
  s += ']';
  if (timeValid()) {
    time_t now = time(nullptr);
    struct tm lt;
    localtime_r(&now, &lt);
    char b[40];
    snprintf(b, sizeof(b), ",\"now\":\"%04d-%02d-%02d %02d:%02d:%02d\"", lt.tm_year + 1900,
             lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec);
    s += b;
  }
  s += '}';
  sendJson(200, s);
}

static void handleInfo() {
  char buf[360];
  snprintf(buf, sizeof(buf),
           "{\"version\":\"%s\",\"uptime\":%lu,\"heap\":%u,\"rssi\":%d,"
           "\"ip\":\"%s\",\"mac\":\"%s\",\"reset\":\"%s\",\"crashCount\":%u,"
           "\"sketchSize\":%u,\"freeSketchSpace\":%u,\"apMode\":%s}",
           FW_VERSION, (unsigned long)(millis() / 1000), ESP.getFreeHeap(), WiFi.RSSI(),
           WiFi.localIP().toString().c_str(), WiFi.macAddress().c_str(),
           ESP.getResetReason().c_str(), readCrashCount(),
           ESP.getSketchSize(), ESP.getFreeSketchSpace(), apMode ? "true" : "false");
  sendJson(200, String(buf));
}

static void startHttp() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/state", HTTP_GET, handleState);
  server.on("/api/set", HTTP_GET, handleSet);
  server.on("/api/led", HTTP_GET, handleLed);
  server.on("/api/anims", HTTP_GET, handleAnims);
  server.on("/api/info", HTTP_GET, handleInfo);
  server.on("/api/ezan", HTTP_GET, handleEzan);
  server.on("/description.xml", HTTP_GET, []() { SSDP.schema(server.client()); });
  server.onNotFound([]() { sendJson(404, F("{\"error\":\"not found\"}")); });
  server.begin();
  httpStarted = true;
  Serial.println("HTTP sunucusu başladı.");
}

static void startSsdp() {
  char serial[16];
  snprintf(serial, sizeof(serial), "%08X", ESP.getChipId());
  SSDP.setSchemaURL("description.xml");
  SSDP.setHTTPPort(80);
  SSDP.setName("Merdiven LED");
  SSDP.setSerialNumber(serial);
  SSDP.setURL("/");
  SSDP.setModelName("StairLED");
  SSDP.setModelNumber(FW_VERSION);
  SSDP.setManufacturer("DIY");
  SSDP.setDeviceType("urn:schemas-upnp-org:device:StairLed:1");
  SSDP.begin();
  ssdpStarted = true;
  Serial.println("SSDP başladı.");
}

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

  // Açılışta ağ yoksa: süre dolunca AP aç (STA denemeye devam eder, AP_STA modu).
  // Çalışırken ağ koparsa AP açılmaz; kart son durumda kalır ve yeniden bağlanmayı dener.
  if (!apMode && !httpStarted && millis() > WIFI_AP_FALLBACK_MS) {
    apMode = true;
    IPAddress apIP(192, 168, 10, 1);
    IPAddress subnet(255, 255, 255, 0);
    WiFi.mode(WIFI_AP_STA);
    WiFi.softAPConfig(apIP, apIP, subnet);
    WiFi.softAP(AP_SSID, AP_PASSWORD);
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

  evaluateResetReason();

  EEPROM.begin(sizeof(Settings));
  if (!recoveryMode) loadSettings();

  analogWriteRange(PWM_MAX);
  for (int i = 0; i < LED_COUNT; i++) pinMode(ledPins[i], OUTPUT);
  if (recoveryMode) {
    for (int p = 0; p < LED_COUNT; p++) writePos(p, PWM_MAX);
  } else {
    writeNormal();              // kayıtlı son durumla sabit yan
  }

  randomSeed(ESP.getChipId() ^ micros());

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

  if (!recoveryMode && nowMs > SAFE_WINDOW_MS) {
    bool sta = WiFi.status() == WL_CONNECTED;
    if (!httpStarted && (sta || apMode)) startHttp();
    if (httpStarted && !ssdpStarted && sta) startSsdp();
    if (sta && !timeStarted) startTimeSync();
    if (nowMs - lastEzanTick >= 1000) {
      lastEzanTick = nowMs;
      ezanTick();
    }
  }

  if (httpStarted) server.handleClient();

  if (nowMs > SAFE_WINDOW_MS || recoveryMode) updateLeds();

  if (saveDirty && nowMs - lastChangeMs >= SAVE_DELAY_MS) {
    saveDirty = false;
    saveSettings();
  }

  delay(10);   // Wi-Fi yığınına zaman tanı; OTA'yı geciktirmeyecek kadar kısa
}
