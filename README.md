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
- `smartthings-ufo/` — UFO ısıtıcı anahtarı: otomatik kapanma ve döngü modu; Tuya kısayollarına kuralla bağlanır.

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
| Elektrik kesildi | Basamak açık/kapalı, seviyeler, tam parlaklık seviyesi ve ters sıra flash'a kayıtlıdır; aynı durumda açılır. |
| Kartın IP'si değişti | Sürücü SSDP ile kartı yeniden bulur. |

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
| `GET /api/anims` | Animasyon listesi |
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
- **Basamak 1–6**: her basamak ayrı aç/kapat + seviye

Ayarlar: animasyon süresi (0 = varsayılan), IP adresi (keşif çalışmazsa), durum sorgulama aralığı.

Sürücü kayıtları: `smartthings edge:drivers:logcat`
