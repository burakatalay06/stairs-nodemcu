-- Çalıştırma: lua tests/test_logic.lua   (smartthings-ufo klasöründen)
package.path = "src/?.lua;" .. package.path
local L = require "logic"

local fails, n = 0, 0
local function check(name, cond, extra)
  n = n + 1
  if not cond then
    fails = fails + 1
    print("HATA: " .. name .. (extra ~= nil and (" -> " .. tostring(extra)) or ""))
  end
end

local P = { maxOnMin = 30, cycleWaitSec = 5, cycleLimitHours = 4 }
local T = 1000000

-- normal mod: 30 dk sonra kapanır, tekrar açılmaz
local st = {}
L.turn_on(st, T)
check("açık", st.on and L.status(st, P, T):find("30 dk sonra kapanacak"), L.status(st, P, T))
check("29:59'da açık", not L.tick(st, P, T + 1799) and st.on)
check("30 dk'da kapanır", L.tick(st, P, T + 1800) and not st.on)
check("normal: yeniden açılmaz", not L.tick(st, P, T + 1810) and not st.on and st.waitUntil == nil)
check("not: süre doldu", L.status(st, P, T + 1810):find("Süre doldu"), L.status(st, P, T + 1810))
check("olay yok", L.next_event(st, P) == nil)

-- döngü modu: 30 dk açık, 5 sn kapalı, tekrar açık
st = {}
L.set_cycle(st, true)
L.turn_on(st, T)
check("döngü: sonraki olay 30 dk", L.next_event(st, P) == T + 1800)
L.tick(st, P, T + 1800)
check("döngü: kapandı ve bekliyor", not st.on and st.waitUntil == T + 1805)
check("döngü durum metni", L.status(st, P, T + 1801):find("4 sn sonra açılacak"), L.status(st, P, T + 1801))
check("4 sn: hâlâ kapalı", not L.tick(st, P, T + 1804) and not st.on)
check("5 sn: açıldı", L.tick(st, P, T + 1805) and st.on and st.onSince == T + 1805)
check("oturum başlangıcı korunur", st.sessionStart == T)
L.tick(st, P, T + 1805 + 1800)
check("2. döngü kapandı", not st.on and st.waitUntil ~= nil)

-- döngü toplam sınırı: 4 saat
st = {}
L.set_cycle(st, true)
L.turn_on(st, T)
local t = T
local cycles = 0
for _ = 1, 100 do
  local ne = L.next_event(st, P)
  if not ne then break end
  t = ne
  L.tick(st, P, t)
  if st.on then cycles = cycles + 1 end
end
check("sınır dolunca kapalı kaldı", not st.on and st.waitUntil == nil and st.sessionStart == nil)
check("sınır notu", L.status(st, P, t):find("Döngü sınırı doldu"), L.status(st, P, t))
check("4 saatte 7 yeniden açılma", cycles == 7, cycles)   -- 8 açılış × 30 dk ≈ 4 sa
check("son kapanma ~4 sa", t - T >= 4 * 3600 - 60 and t - T <= 4 * 3600 + 60, t - T)

-- sınırsız döngü
st = {}
local P0 = { maxOnMin = 30, cycleWaitSec = 5, cycleLimitHours = 0 }
L.set_cycle(st, true); L.turn_on(st, T)
t = T
for _ = 1, 60 do t = L.next_event(st, P0); L.tick(st, P0, t) end
check("sınırsız: 15 sa sonra hâlâ döngüde", st.on or st.waitUntil ~= nil)
check("sınırsız metni", (not st.on) or L.status(st, P0, t):find("döngü sınırsız"))

-- elle kapatma döngüyü bitirir
st = {}
L.set_cycle(st, true); L.turn_on(st, T)
L.turn_off(st)
check("elle kapat: bekleme yok", not st.on and st.waitUntil == nil and L.next_event(st, P) == nil)
check("elle kapat metni", L.status(st, P, T) == "Kapalı", L.status(st, P, T))

-- beklerken döngü modu kapatılırsa kapalı kalır
st = {}
L.set_cycle(st, true); L.turn_on(st, T); L.tick(st, P, T + 1800)
L.set_cycle(st, false)
check("beklerken döngü kapatıldı", not st.on and st.waitUntil == nil and not L.tick(st, P, T + 1810))

-- açıkken döngü kapatılırsa süre dolunca kapanır, yeniden açılmaz
st = {}
L.set_cycle(st, true); L.turn_on(st, T); L.set_cycle(st, false)
L.tick(st, P, T + 1800)
check("açıkken döngü kapatıldı: normal kapanma", not st.on and st.waitUntil == nil)

-- hub uzun süre kapalı kaldıysa: geçmiş süre hemen uygulanır
st = {}
L.turn_on(st, T)
check("hub dönüşü: süre geçmiş, kapanır", L.tick(st, P, T + 5 * 3600) and not st.on)

-- açıkken tekrar "aç" süreyi yeniler
st = {}
L.turn_on(st, T); L.turn_on(st, T + 1000)
check("yeniden aç: süre yenilendi", L.next_event(st, P) == T + 1000 + 1800)

-- farklı süre ayarı
st = {}
L.turn_on(st, T)
check("10 dk ayarı", L.next_event(st, { maxOnMin = 10 }) == T + 600)

-- süre biçimi
check("fmt sn", L.fmt_left(4.2) == "4 sn")
check("fmt dk", L.fmt_left(125) == "3 dk", L.fmt_left(125))
check("fmt sa", L.fmt_left(3 * 3600 + 60) == "3 sa 1 dk", L.fmt_left(3 * 3600 + 60))

print(string.format("%d testten %d başarısız", n, fails))
os.exit(fails == 0 and 0 or 1)
