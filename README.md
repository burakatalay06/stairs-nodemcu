# stairs-nodemcu

ESP8266 (NodeMCU v2) merdiven LED kontrolü. SmartThings (yerel Edge sürücüsü) ve Blynk ile kontrol edilir; kod OTA ile yüklenir.

## Klasörler

- `stair_led/` — ESP8266 firmware (Arduino). `secrets.h` repoda yok (bkz. `.gitignore`).
- `smartthings-edge/` — SmartThings Edge sürücüsü (hub üzerinde çalışır, bulut gerekmez).

## OTA güvenliği

Kart gömülü olduğu için firmware şu kurallara uyar:

- `setup()` bloklamaz; OTA, Wi-Fi bağlanır bağlanmaz başlar.
- Açılıştan sonraki ilk **30 sn** yalnızca Wi-Fi + OTA çalışır (HTTP/SSDP/Blynk sonra başlar).
- Art arda **3 çökmeden** sonra kart **kurtarma moduna** girer: sadece Wi-Fi + OTA, LED'ler sabit yanar.
  Yeni bir OTA yüklemesi veya elektriğin kesilip gelmesi bu modu sıfırlar.
- Wi-Fi 60 sn içinde bağlanamazsa `ESP_AP` (şifre `esp123456`, IP `192.168.10.1`) açılır; OTA oradan da çalışır.
- OTA şifresi isteğe bağlı: `secrets.h` içine `#define OTA_PASSWORD "..."` eklenirse etkin olur
  (sonraki yüklemelerde Arduino IDE bu şifreyi sorar).

Yüklemeden sonra kontrol: `http://<kart-ip>/api/info` (sürüm, reset nedeni, çökme sayacı, boş OTA alanı).

## HTTP API

| İstek | Açıklama |
| --- | --- |
| `GET /api/state` | Durum (JSON) |
| `GET /api/set?power=0\|1` | Işıklar açık (kısık seviye) / kapalı |
| `GET /api/set?dim=0..100` | Kısık seviye (%) |
| `GET /api/set?full=0\|1` | Tam parlaklık zorlaması |
| `GET /api/set?fullLevel=0..100` | Tam parlaklık seviyesi (%) |
| `GET /api/set?anim=1` | Animasyonu bir kez oynat |

## SmartThings kurulumu

Gerekenler: SmartThings hub (hub özellikli Samsung TV de olur), [SmartThings CLI](https://github.com/SmartThingsCommunity/smartthings-cli).

```bash
cd smartthings-edge
smartthings edge:drivers:package .          # sürücüyü paketle ve yükle
smartthings edge:channels:create            # bir kez: kendi kanalınızı oluşturun
smartthings edge:channels:assign            # sürücüyü kanala ata
smartthings edge:channels:enroll            # hub'ı (TV) kanala kaydet
smartthings edge:drivers:install            # sürücüyü hub'a kur
```

Sonra SmartThings uygulaması → **Cihaz ekle → Yakındakileri tara**. Kart SSDP ile bulunur.
Bulunmazsa cihaz ayarlarından IP adresini elle girin (kartın IP'sini routerda sabitlemek önerilir).

Cihaz bileşenleri:

- **Merdiven Işığı** (ana): aç/kapat + kısık seviye
- **Tam Parlaklık**: tam parlak zorlama + seviyesi
- **Animasyon**: açınca animasyon bir kez oynar, bitince kendiliğinden kapanır

Sürücü kayıtlarını izlemek için: `smartthings edge:drivers:logcat`
