-- Çalıştırma: lua tests/test_logic.lua   (smartthings-kombi-termostat klasöründen)
package.path = "src/?.lua;" .. package.path
local L = require "logic"

local fails, n = 0, 0
local function check(name, cond, extra)
  n = n + 1
  if not cond then
    fails = fails + 1
    print("HATA: " .. name .. (extra and (" -> " .. tostring(extra)) or ""))
  end
end

local prefs = {
  schedMorningTime = "06:30", schedMorningTemp = 21,
  schedDayTime = "09:00", schedDayTemp = 19,
  schedEveningTime = "17:30", schedEveningTemp = 21.5,
  schedNightTime = "23:00", schedNightTemp = 18,
  weekendSkipDay = true, hysteresis = 0.3, minCycle = 3, sensorTimeout = 60,
  frostTemp = 5, tzOffset = 3,
}

-- 2026-12-14 Pazartesi 00:00 Türkiye = 2026-12-13 21:00 UTC
local MON0 = os.time({ year = 2026, month = 12, day = 13, hour = 21, min = 0, sec = 0, isdst = false })
-- os.time yerel saat dilimini kullanır; UTC'ye düzelt
local function utc(y, mo, d, h, mi)
  local t = os.time({ year = y, month = mo, day = d, hour = h, min = mi, sec = 0, isdst = false })
  local lt = os.date("*t", t); local gt = os.date("!*t", t)
  lt.isdst = false
  return t + (os.time(lt) - os.time(gt))
end
MON0 = utc(2026, 12, 13, 21, 0)
local function at(day_offset, hh, mm) return MON0 + day_offset * 86400 + hh * 3600 + mm * 60 end

-- yardımcılar
check("fmt", L.fmt(21.5) == "21,5", L.fmt(21.5))
check("clamp yukarı", L.clamp_setpoint(40) == 30)
check("clamp aşağı", L.clamp_setpoint(1) == 5)
check("clamp adım", L.clamp_setpoint(21.3) == 21.5, L.clamp_setpoint(21.3))
check("hhmm geçerli", L.parse_hhmm("6:05") == 365)
check("hhmm geçersiz", L.parse_hhmm("25:00") == nil and L.parse_hhmm("abc") == nil)

-- program dilimleri (Pazartesi)
local cur, nxt, lbl = L.schedule(prefs, at(0, 7, 0))
check("07:00 sabah", cur and cur.name == "Sabah" and cur.temp == 21, cur and cur.name)
check("07:00 sonraki 09:00", lbl == "09:00" and nxt == at(0, 9, 0), lbl)
cur, nxt, lbl = L.schedule(prefs, at(0, 3, 0))
check("03:00 gece (dünden)", cur and cur.name == "Gece", cur and cur.name)
check("03:00 sonraki 06:30", lbl == "06:30" and nxt == at(0, 6, 30))
cur, nxt, lbl = L.schedule(prefs, at(0, 23, 30))
check("23:30 gece", cur and cur.name == "Gece")
check("23:30 sonraki yarın 06:30", nxt == at(1, 6, 30), nxt - at(1, 6, 30))
-- Cumartesi = Pazartesi + 5 gün: gündüz dilimi atlanır
cur, nxt, lbl = L.schedule(prefs, at(5, 10, 0))
check("Cumartesi 10:00 sabah sürer", cur and cur.name == "Sabah", cur and cur.name)
check("Cumartesi sonraki 17:30", lbl == "17:30")
local p2 = {}; for k, v in pairs(prefs) do p2[k] = v end; p2.weekendSkipDay = false
cur = L.schedule(p2, at(5, 10, 0))
check("Cumartesi (ayar kapalı) gündüz", cur and cur.name == "Gündüz")
-- Cuma 23:30 -> sonraki Cumartesi 06:30
cur, nxt = L.schedule(prefs, at(4, 23, 30))
check("Cuma gece -> Cumartesi 06:30", nxt == at(5, 6, 30))

-- histerezis: hedef 21, hyst 0.3
local st = { mode = "heat", heatTarget = 21, ecoTarget = 18, lastSwitch = 0 }
local t0 = at(0, 12, 0)
L.apply_temperature(st, t0, 20.8)
local r = L.evaluate(st, prefs, t0)
check("20.8 yanmaz (20.7 eşik)", r.op == "idle" and not st.heating, r.op)
L.apply_temperature(st, t0 + 60, 20.7)
r = L.evaluate(st, prefs, t0 + 60)
check("20.7 yanar", r.op == "heating" and st.heating, r.op)
L.apply_temperature(st, t0 + 120, 20.9)
r = L.evaluate(st, prefs, t0 + 120)
check("20.9 yanmaya devam", st.heating)
-- hedefe ulaştı ama min açık süre (3 dk) dolmadı
L.apply_temperature(st, t0 + 150, 21.0)
r = L.evaluate(st, prefs, t0 + 150)
check("21.0 min-süre: hâlâ yanıyor", st.heating and r.status:find("kombi koruması"), r.status)
r = L.evaluate(st, prefs, t0 + 60 + 181)
check("min-süre doldu: söndü", not st.heating and r.op == "idle", r.op)
-- min kapalı süre: hemen tekrar düşerse bekler
L.apply_temperature(st, t0 + 260, 20.6)
r = L.evaluate(st, prefs, t0 + 260)
check("min kapalı: pending heat", r.op == "pending heat" and not st.heating, r.op)
r = L.evaluate(st, prefs, t0 + 60 + 181 + 181)
check("min kapalı doldu: yanar", st.heating)

-- kapalı moda geçiş anında söndürür (min-süreye bakmaz)
L.apply_mode(st, "off")
r = L.evaluate(st, prefs, t0 + 60 + 181 + 190)
check("kapalı: hemen söner", not st.heating and r.op == "idle", r.op)
-- kapalı modda donma koruması
L.apply_temperature(st, t0 + 2000, 4.5)
r = L.evaluate(st, prefs, t0 + 2000)
check("donma koruması yanar", st.heating, r.status)
L.apply_temperature(st, t0 + 2400, 5.2)
r = L.evaluate(st, prefs, t0 + 2400)
check("donma koruması söner", not st.heating)
check("kapalı modda ekranda ısıtma hedefi", L.display_setpoint(st, r.target) == 21)
local p3 = {}; for k, v in pairs(prefs) do p3[k] = v end; p3.frostTemp = 0
L.apply_temperature(st, t0 + 3000, 2)
r = L.evaluate(st, p3, t0 + 3000)
check("donma kapalı: hiç yanmaz", not st.heating)

-- kapalıyken hedef değiştirmek ısıtmayı açar
L.apply_setpoint(st, prefs, t0 + 3100, 22)
check("kapalı + hedef = ısıtma modu", st.mode == "heat" and st.heatTarget == 22)

-- sensör zaman aşımı: ısıtırken 60 dk sıcaklık gelmezse dur
st = { mode = "heat", heatTarget = 22, lastSwitch = 0 }
L.apply_temperature(st, t0, 20)
L.evaluate(st, prefs, t0)
check("zaman aşımı öncesi yanıyor", st.heating)
r = L.evaluate(st, prefs, t0 + 59 * 60)
check("59 dk: yanmaya devam", st.heating)
r = L.evaluate(st, prefs, t0 + 61 * 60)
check("61 dk: arıza, söndü", not st.heating and st.fault ~= nil and r.status:find("Sensör"), r.status)
L.apply_temperature(st, t0 + 62 * 60, 20.2)
r = L.evaluate(st, prefs, t0 + 62 * 60)
check("yeni sıcaklık: arıza temizlendi, koruma süresi bekleniyor",
  st.fault == nil and r.op == "pending heat", r.status)
r = L.evaluate(st, prefs, t0 + 61 * 60 + 181)
check("koruma süresi doldu: yanar", st.heating, r.status)
-- uzun süre sabit sıcaklıkla beklerken ısıtma başlayınca hemen arıza vermemeli
st = { mode = "heat", heatTarget = 21, lastSwitch = 0 }
L.apply_temperature(st, t0, 21.5)
L.evaluate(st, prefs, t0)
L.apply_setpoint(st, prefs, t0 + 5 * 3600, 23)
r = L.evaluate(st, prefs, t0 + 5 * 3600)
check("eski sıcaklık + yeni ısıtma: arıza yok", st.heating and st.fault == nil, r.status)

-- sıcaklık hiç gelmediyse ısıtma yok
st = { mode = "heat", heatTarget = 25, lastSwitch = 0 }
r = L.evaluate(st, prefs, t0)
check("sıcaklık yok: yanmaz", not st.heating and r.status:find("Sıcaklık bekleniyor"), r.status)

-- program + geçici hedef
st = { mode = "schedule", heatTarget = 21, lastSwitch = 0 }
L.apply_temperature(st, at(0, 18, 0), 21.0)
r = L.evaluate(st, prefs, at(0, 18, 0))
check("akşam 21.5 hedef", r.target == 21.5 and r.status:find("Akşam"), r.status)
L.apply_setpoint(st, prefs, at(0, 18, 0), 23)
r = L.evaluate(st, prefs, at(0, 18, 1))
check("geçici 23", r.target == 23 and r.status:find("Geçici") and r.status:find("23:00"), r.status)
r = L.evaluate(st, prefs, at(0, 23, 1))
check("23:00 sonrası geçici bitti, gece 18", r.target == 18 and st.override == nil, r.target)

-- eko
st = { mode = "eco", ecoTarget = 18, heatTarget = 21, lastSwitch = 0 }
L.apply_setpoint(st, prefs, t0, 17)
r = L.evaluate(st, prefs, t0)
check("eko hedefi ayrı", st.ecoTarget == 17 and st.heatTarget == 21 and r.target == 17)

-- geçersiz mod
check("geçersiz mod reddedilir", L.apply_mode(st, "cool") == false and st.mode == "eco")

-- günlük özet
check("süre biçimi dk", L.fmt_duration(14 * 60 + 30) == "14 dk")
check("süre biçimi sa", L.fmt_duration(2 * 3600 + 14 * 60) == "2 sa 14 dk", L.fmt_duration(2 * 3600 + 14 * 60))
st = { mode = "heat", heatTarget = 21, lastSwitch = 0 }
local d0 = at(0, 10, 0)
L.apply_temperature(st, d0, 21.5)
r = L.evaluate(st, prefs, d0)
check("özet: henüz yanmadı", r.status:find("Bugün yanmadı") and r.dayCount == 0, r.status)
-- 10:00-10:20 yanar
L.apply_temperature(st, d0 + 60, 20.5); L.evaluate(st, prefs, d0 + 60)
r = L.evaluate(st, prefs, d0 + 60 + 10 * 60)
check("özet: yanarken süre artar", r.dayCount == 1 and r.dayOnSec == 600, r.dayOnSec)
L.apply_temperature(st, d0 + 60 + 20 * 60, 21.1); r = L.evaluate(st, prefs, d0 + 60 + 20 * 60)
check("özet: söndü, 20 dk 1 kez", not st.heating and r.dayOnSec == 1200 and r.dayCount == 1
  and r.status:find("Bugün 20 dk · 1 kez"), r.status)
-- ikinci yanma 30 dk
local d1 = d0 + 3600
L.apply_temperature(st, d1, 20.6); L.evaluate(st, prefs, d1)
L.apply_temperature(st, d1 + 1800, 21.0); r = L.evaluate(st, prefs, d1 + 1800)
check("özet: 50 dk 2 kez", r.dayOnSec == 3000 and r.dayCount == 2, r.status)
-- gece yarısını geçen yanma: 23:50'de yanar, 00:10'da söner
st = { mode = "heat", heatTarget = 21, lastSwitch = 0 }
local n0 = at(0, 23, 50)
L.apply_temperature(st, n0, 20.5); r = L.evaluate(st, prefs, n0)
check("gece öncesi 1 kez", r.dayCount == 1)
r = L.evaluate(st, prefs, at(1, 0, 5))
check("gece yarısı: yeni gün, süre 5 dk, 1 kez", r.dayCount == 1 and r.dayOnSec == 300, r.dayOnSec)
L.apply_temperature(st, at(1, 0, 10), 21.2); r = L.evaluate(st, prefs, at(1, 0, 10))
check("gece yarısı sonrası söndü: 10 dk", not st.heating and r.dayOnSec == 600 and r.dayCount == 1, r.dayOnSec)
-- ertesi gün yanmadan geçerse sıfırlanır
r = L.evaluate(st, prefs, at(2, 9, 0))
check("yeni gün sıfırlandı", r.dayCount == 0 and r.dayOnSec == 0 and r.status:find("Bugün yanmadı"), r.status)

print(string.format("%d testten %d başarısız", n, fails))
os.exit(fails == 0 and 0 or 1)
