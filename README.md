# stairs-nodemcu

ESP8266 (NodeMCU v2) merdiven LED kontrolü: 6 basamak ayrı ayrı, 10 animasyon.
SmartThings (yerel Edge sürücüsü) ve kartın kendi web sayfasıyla kontrol edilir; kod OTA ile yüklenir.
Hiçbir buluta bağımlı değildir.

## Klasörler

- `stair_led/` — ESP8266 firmware (Arduino). `secrets.h` repoda yok (bkz. `.gitignore`).

`stair_led/secrets.h` örneği:

```cpp
#pragma once
constexpr char WIFI_SSID[] = "ev-agi";
constexpr char WIFI_PASSWORD[] = "...";
constexpr char AP_SSID[] = "ESP_AP";          // açılışta Wi-Fi yoksa açılan yedek ağ
constexpr char AP_PASSWORD[] = "...";         // 8-63 karakter
// #define OTA_PASSWORD "..."                 // isteğe bağlı
```
- `smartthings-edge/` — SmartThings Edge sürücüsü (hub üzerinde çalışır, bulut gerekmez).
- `smartthings-kombi-termostat/` — sanal kombi termostatı (program, eko, histerezis, kombi koruması,
  sensör güvenliği, donma koruması, günlük yanma özeti). Sıcaklık ve kombi bağlantısı Rules API kurallarıyla yapılır.
- `smartthings-ufo/` — UFO ısıtıcı anahtarı: açıldıktan sonra ayarlanan sürede (varsayılan 30 dk) kendiliğinden kapanır.
  Bulut kuralı anahtarı Tuya rölesine (outlet1) aktarır; komut öncesi durum yenilenir ve 15 sn sonra tekrarlanır.
  Ayrı bir kural 2 dk'da bir, anahtar kapalıyken röle açık görünüyorsa röleyi kapatır. Rölede Tuya "inching" 35 dk yedek kapatmadır.

Termostat ve UFO testleri (Lua 5.3): ilgili klasörde `lua tests/test_logic.lua`.

## OTA güvenliği

Kart gömülü olduğu için firmware şu kurallara uyar:

- `setup()` bloklamaz; OTA, Wi-Fi bağlanır bağlanmaz başlar.
- Açılıştan sonraki ilk **30 sn** yalnızca Wi-Fi + OTA çalışır (LED'ler kayıtlı son durumda sabit yanar).
- Art arda **3 çökmeden** sonra kart **kurtarma moduna** girer: sadece Wi-Fi + OTA, LED'ler tam yanar.
  Yeni bir OTA yüklemesi veya elektriğin kesilip gelmesi bu modu sıfırlar.
- OTA sürerken HTTP, animasyon ve flash'a kayıt durur.
- OTA şifresi isteğe bağlı: `secrets.h` içine `#define OTA_PASSWORD "..."` eklenirse etkin olur.

Yüklemeden sonra kontrol: `http://<kart-ip>/api/info` (sürüm, reset nedeni, çökme sayacı, boş OTA alanı).

## Arıza senaryoları

| Durum | Davranış |
| --- | --- |
| İnternet yok, hub açık | Hub'daki rutinler yerel çalışır; web sayfası çalışır. SmartThings uygulaması bulut gerektirdiği için çalışmaz. |
| Hub (TV) kapalı | Kart son durumda kalır, animasyonlar kendi süresini bitirir; web sayfası çalışır. Hub dönünce sürücü durumu eşitler. |
| Wi-Fi çalışırken koptu | Kart son durumda kalır, yeniden bağlanmayı dener. |
| Açılışta Wi-Fi yok | 60 sn sonra yedek erişim noktası açılır (ad ve şifre `secrets.h` içinde: `AP_SSID`, `AP_PASSWORD`); web sayfası ve OTA `192.168.10.1` adresinde. Ev ağı gelince AP kapanır. |
| Elektrik kesildi | Basamak açık/kapalı, seviyeler, tam parlaklık seviyesi, ters sıra ve ezan ayarları flash'a kayıtlıdır; aynı durumda açılır. |
| Kartın IP'si değişti | Sürücü SSDP ile kartı yeniden bulur. |
| İnternet yok (ezan modu) | Vakitler kartta hesaplanır; saat bir kez eşitlendiyse desenler sürer. Açılışta internet yoksa saat bilinmediği için desen gösterilmez. |

Animasyonlar her zaman sınırlı sürelidir (varsayılan 8–30 sn, en fazla 1 saat).

## Web sayfası

Tarayıcıda `http://<kart-ip>/` açın: tüm basamaklar, tam parlaklık, animasyonlar, tek tek basamaklar, ters sıra ayarı.
Sayfa harici kaynak kullanmaz; sadece yerel ağda çalışır ve şifresizdir.

## Animasyonlar

| id | anahtar | ad | varsayılan süre |
| --- | --- | --- | --- |
| 1 | `cascade` | Sırayla Yan (eski animasyon) | 11 sn |
| 2 | `waveUp` | Dalga Yukarı | 10 sn |
| 3 | `waveDown` | Dalga Aşağı | 10 sn |
| 4 | `breathe` | Nefes | 12 sn |
| 5 | `blink` | Yanıp Sönme | 8 sn |
| 6 | `scanner` | Kayan Işık | 10 sn |
| 7 | `twinkle` | Yıldız | 15 sn |
| 8 | `zebra` | Zebra | 8 sn |
| 9 | `welcomeUp` | Karşılama Yukarı (yanar, bekler, söner) | 30 sn |
| 10 | `welcomeDown` | Karşılama Aşağı | 30 sn |

Animasyonlar "Tam Parlaklık" seviyesini kullanır. Basamak 1 = en alt; ters ise ayarlardan "Ters sıra" açılır.

## Ezan modu

Ezan vaktinde 5 dakika boyunca vakit sırası kadar alt basamak nefes gibi yanar, diğerleri söner:
Sabah 1, Öğle 2, İkindi 3, Akşam 4, Yatsı 5 basamak. Işıklar kapalıyken de gösterilir; çalan animasyon
bitene kadar beklenir. Süre dolunca ışıklar önceki haline döner.

- Vakitler kartta hesaplanır (`stair_led/prayer_times.h`): Diyanet yöntemi (İmsak 18°, Yatsı 17°,
  İkindi gölge boyu 1) ve Diyanet'in 2026 Ankara takvimine oturtulmuş temkin/mevsim düzeltmesi.
  Diyanet'in 377 günlük takvimiyle en büyük fark 1 dk; 2026 ile 2031 karşılaştırmasında sapma yok.
  Etimesgut, Diyanet'te Ankara merkez takvimini kullanır.
- Saat NTP'den alınır (saatte bir yenilenir), saat dilimi UTC+3.
- Sabah deseni imsakta başlar; ezan daha geç okunuyorsa web sayfasından "Sabah" dakikası girilir.
- Aç/kapat SmartThings'teki **Ezan Vakitleri** bileşeninden veya web sayfasından; ayar flash'a kaydedilir.
- Doğrulama: `g++ -O2 -I stair_led tests/prayer/check.cpp -o /tmp/pc && /tmp/pc tests/prayer/diyanet_ankara.txt`
  (takvim: Diyanet "ANKARA", ilçe 9206; yeni yılın takvimi eklenerek tekrar çalıştırılabilir).

## HTTP API

| İstek | Açıklama |
| --- | --- |
| `GET /api/state` | Durum (JSON) |
| `GET /api/set?power=0\|1` | Tüm basamaklar aç/kapat |
| `GET /api/set?level=0..100` | Tüm basamakların seviyesi (%) |
| `GET /api/set?full=0\|1` | Tam parlaklık zorlaması |
| `GET /api/set?fullLevel=0..100` | Tam parlaklık / animasyon seviyesi (%) |
| `GET /api/set?anim=<id\|anahtar>&dur=<sn>` | Animasyon başlat (`0` = durdur) |
| `GET /api/set?reverse=0\|1` | Basamak sırasını ters çevir |
| `GET /api/led?n=1..6&on=0\|1&level=0..100` | Tek basamak |
| `GET /api/set?ezan=0\|1` | Ezan modu |
| `GET /api/set?sabahOfs=0..90` | Sabah ezanı imsaktan kaç dk sonra |
| `GET /api/set?ezanTest=1..5` | Deseni 20 sn önizle (`0` = bitir) |
| `GET /api/set?ezanSkip=1` | Şu anki ezan desenini bitir |
| `GET /api/anims` | Animasyon listesi |
| `GET /api/ezan` | Bugünün vakitleri |
| `GET /api/info` | Sistem bilgisi |

## SmartThings kurulumu

Gerekenler: SmartThings hub (hub özellikli Samsung TV de olur), [SmartThings CLI](https://github.com/SmartThingsCommunity/smartthings-cli).

```bash
smartthings edge:channels:create                 # bir kez
smartthings edge:channels:enroll                 # bir kez: hub'ı kanala kaydet
smartthings edge:drivers:package smartthings-edge --channel <kanal-id> --hub <hub-id>
```

Sonra SmartThings uygulaması → **Cihaz ekle → Yakındakileri tara**.

Cihaz bileşenleri:

- **Merdiven Işığı** (ana): tüm basamaklar aç/kapat + seviye
- **Animasyon**: listeden animasyon seçimi (rutinlerde de kullanılabilir), aç = son animasyon, kapat = durdur
- **Tam Parlaklık**: geçici tam parlaklık + seviyesi
- **Ezan Vakitleri**: ezan modu aç/kapat; durum satırında sıradaki vakit
- **Basamak 1–6**: her basamak ayrı aç/kapat + seviye

Ayarlar: animasyon süresi (0 = varsayılan), IP adresi (keşif çalışmazsa), durum sorgulama aralığı.

Sürücü kayıtları: `smartthings edge:drivers:logcat`
