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

local P = { maxOnMin = 30 }
local T = 1000000

local st = {}
L.turn_on(st, T)
check("açık metni", L.status(st, P, T) == "Açık · 30 dk sonra kapanacak", L.status(st, P, T))
check("kapanma anı", L.next_event(st, P) == T + 1800)
check("29:59'da açık", not L.tick(st, P, T + 1799) and st.on)
check("30 dk'da kapanır", L.tick(st, P, T + 1800) and not st.on)
check("bir daha açılmaz", not L.tick(st, P, T + 5000) and not st.on)
check("kapanma notu", L.status(st, P, T + 1810) == "Süre doldu, kapatıldı", L.status(st, P, T + 1810))
check("olay yok", L.next_event(st, P) == nil)

st = {}
L.turn_on(st, T); L.turn_off(st)
check("elle kapat", not st.on and L.next_event(st, P) == nil and L.status(st, P, T) == "Kapalı")

st = {}
L.turn_on(st, T); L.turn_on(st, T + 1000)
check("yeniden aç süreyi yeniler", L.next_event(st, P) == T + 2800)

st = {}
L.turn_on(st, T)
check("hub uzun kapalı kaldıysa hemen kapanır", L.tick(st, P, T + 5 * 3600) and not st.on)

st = {}
L.turn_on(st, T)
check("1 dk ayarı", L.next_event(st, { maxOnMin = 1 }) == T + 60)
check("ayar yoksa 30 dk", L.next_event(st, nil) == T + 1800)
check("geçersiz ayar en az 1 dk", L.next_event(st, { maxOnMin = 0 }) == T + 60)
check("ayar sonradan kısaltılırsa", L.tick(st, { maxOnMin = 1 }, T + 61) and not st.on)

check("fmt sn", L.fmt_left(4.2) == "4 sn")
check("fmt dk", L.fmt_left(125) == "3 dk", L.fmt_left(125))
check("fmt sa", L.fmt_left(3 * 3600 + 60) == "3 sa 1 dk", L.fmt_left(3 * 3600 + 60))

print(string.format("%d testten %d başarısız", n, fails))
os.exit(fails == 0 and 0 or 1)
