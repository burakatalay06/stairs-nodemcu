-- Kombi termostatı karar mantığı. SmartThings'e bağımlı değildir (test edilebilir).
local M = {}

M.MODES = { "off", "heat", "eco", "schedule" }
M.MODE_NAMES = { off = "Kapalı", heat = "Isıtma", eco = "Eko", schedule = "Program" }
M.MIN_SETPOINT, M.MAX_SETPOINT, M.STEP = 5, 30, 0.5

local SLOTS = {
  { key = "Morning", name = "Sabah" },
  { key = "Day",     name = "Gündüz" },
  { key = "Evening", name = "Akşam" },
  { key = "Night",   name = "Gece" },
}

function M.valid_mode(m)
  for _, x in ipairs(M.MODES) do if x == m then return true end end
  return false
end

function M.clamp_setpoint(v)
  v = tonumber(v) or 20
  v = math.max(M.MIN_SETPOINT, math.min(M.MAX_SETPOINT, v))
  return math.floor(v / M.STEP + 0.5) * M.STEP
end

function M.fmt_duration(sec)
  local m = math.floor((sec or 0) / 60)
  if m < 60 then return m .. " dk" end
  return string.format("%d sa %d dk", m // 60, m % 60)
end

function M.fmt(t)
  return (string.format("%.1f", t):gsub("%.", ","))
end

local function parse_hhmm(s)
  local h, m = tostring(s or ""):match("^%s*(%d%d?)[:%.](%d%d)%s*$")
  h, m = tonumber(h), tonumber(m)
  if not h or h > 23 or m > 59 then return nil end
  return h * 60 + m
end
M.parse_hhmm = parse_hhmm

-- Yerel zaman bilgisi: { day = gün numarası, min = gece yarısından dakika, wday = 1..7 (1 = pazar) }
function M.local_time(now, tz_hours)
  local t = now + (tonumber(tz_hours) or 0) * 3600
  local d = os.date("!*t", t)
  return { day = math.floor(t / 86400), min = d.hour * 60 + d.min, wday = d.wday }
end

-- Bir günün program dilimleri (dakikaya göre sıralı)
local function day_slots(prefs, wday)
  local weekend = (wday == 1 or wday == 7)
  local list = {}
  for _, s in ipairs(SLOTS) do
    local skip = (s.key == "Day" and weekend and prefs.weekendSkipDay ~= false)
    local min = parse_hhmm(prefs["sched" .. s.key .. "Time"])
    local temp = tonumber(prefs["sched" .. s.key .. "Temp"])
    if not skip and min and temp then
      list[#list + 1] = { name = s.name, min = min, temp = temp }
    end
  end
  table.sort(list, function(a, b) return a.min < b.min end)
  return list
end

-- Şu anki dilim ve bir sonraki dilimin başlangıcı (UTC epoch).
-- Dönüş: current = {name, temp}, next_epoch, next_label ("23:00") ; dilim yoksa nil
function M.schedule(prefs, now)
  local tz = tonumber(prefs.tzOffset) or 3
  local lt = M.local_time(now, tz)
  local today = day_slots(prefs, lt.wday)
  local yday = day_slots(prefs, (lt.wday + 5) % 7 + 1)
  local tomorrow = day_slots(prefs, lt.wday % 7 + 1)
  if #today == 0 and #yday == 0 then return nil end

  local current
  for _, s in ipairs(today) do if s.min <= lt.min then current = s end end
  if not current then current = yday[#yday] or today[#today] end

  local next_slot, next_day_offset
  for _, s in ipairs(today) do
    if s.min > lt.min then next_slot, next_day_offset = s, 0; break end
  end
  if not next_slot then
    next_slot, next_day_offset = tomorrow[1] or today[1], 1
  end

  local local_midnight = (lt.day + next_day_offset) * 86400
  local next_epoch = local_midnight + next_slot.min * 60 - tz * 3600
  local label = string.format("%02d:%02d", next_slot.min // 60, next_slot.min % 60)
  return current, next_epoch, label
end

-- Durumdan hedef sıcaklığı bul. Dönüş: hedef (nil = ısıtma yok), açıklama
function M.target(st, prefs, now)
  local mode = st.mode or "heat"
  if mode == "off" then
    local frost = tonumber(prefs.frostTemp) or 5
    if frost > 0 then return frost, "Kapalı · donma koruması " .. M.fmt(frost) .. "°C" end
    return nil, "Kapalı"
  elseif mode == "eco" then
    return st.ecoTarget or 18, "Eko " .. M.fmt(st.ecoTarget or 18) .. "°C"
  elseif mode == "schedule" then
    local cur, _, label = M.schedule(prefs, now)
    if st.override and st.override.untilEpoch and now < st.override.untilEpoch then
      local ul = st.override.untilLabel or ""
      return st.override.temp, "Geçici " .. M.fmt(st.override.temp) .. "°C · " .. ul .. "'e kadar"
    end
    if not cur then return st.heatTarget or 21, "Program boş · " .. M.fmt(st.heatTarget or 21) .. "°C" end
    return cur.temp, cur.name .. " " .. M.fmt(cur.temp) .. "°C · " .. label .. "'e kadar"
  end
  return st.heatTarget or 21, "Hedef " .. M.fmt(st.heatTarget or 21) .. "°C"
end

-- Ana karar. st: kalıcı durum (değiştirilir), prefs: tercihler, now: epoch sn.
-- Dönüş: { op = "heating"|"idle"|"pending heat", target = n|nil, status = metin }
function M.evaluate(st, prefs, now)
  local hyst = tonumber(prefs.hysteresis) or 0.3
  local min_cycle = (tonumber(prefs.minCycle) or 3) * 60
  local timeout = (tonumber(prefs.sensorTimeout) or 60) * 60
  if st.override and st.override.untilEpoch and now >= st.override.untilEpoch then
    st.override = nil
  end

  -- Günlük özet: yerel gece yarısında sıfırla
  local tz = tonumber(prefs.tzOffset) or 3
  local lt = M.local_time(now, tz)
  local day_start = lt.day * 86400 - tz * 3600
  if st.dayKey ~= lt.day then
    st.dayKey, st.dayOnSec, st.dayCount = lt.day, 0, (st.heating and 1 or 0)
  end

  local target, desc = M.target(st, prefs, now)
  local temp = st.temp
  local want, forced = false, false
  local note

  -- Sensör güvenliği: ısıtırken sıcaklık uzun süre hiç değişmediyse dur.
  if st.heating then
    local since = math.max(st.tempTs or 0, st.heatStart or 0)
    if now - since > timeout then
      st.fault = "Sensör yanıt vermiyor, ısıtma durdu"
    end
  end

  if st.fault then
    want, forced = false, true
  elseif temp == nil then
    want, forced = false, true
    note = "Sıcaklık bekleniyor"
  elseif target == nil then
    want, forced = false, true
  elseif st.heating then
    want = temp < target
  else
    want = temp <= target - hyst
  end
  if st.mode == "off" and not want then forced = true end

  local pending = false
  if want ~= (st.heating == true) then
    local elapsed = now - (st.lastSwitch or 0)
    if not forced and elapsed < min_cycle then
      pending = true
      local left = math.ceil((min_cycle - elapsed) / 60)
      note = "kombi koruması " .. left .. " dk"
    else
      if want then
        st.dayCount = (st.dayCount or 0) + 1
      else
        st.dayOnSec = (st.dayOnSec or 0) + math.max(0, now - math.max(st.heatStart or now, day_start))
      end
      st.heating = want
      st.lastSwitch = now
      if want then st.heatStart = now end
    end
  end

  local op
  if st.heating then op = "heating"
  elseif pending and want then op = "pending heat"
  else op = "idle" end

  local head
  if st.fault then head = "⚠ " .. st.fault
  elseif op == "heating" then head = "Isıtıyor"
  elseif op == "pending heat" then head = "Isıtma bekliyor"
  else head = "Bekliyor" end

  local parts = { head }
  if not st.fault then parts[#parts + 1] = desc end
  if note then parts[#parts + 1] = note end
  local on_sec = st.dayOnSec or 0
  if st.heating then on_sec = on_sec + math.max(0, now - math.max(st.heatStart or now, day_start)) end
  if (st.dayCount or 0) == 0 then
    parts[#parts + 1] = "Bugün yanmadı"
  else
    parts[#parts + 1] = "Bugün " .. M.fmt_duration(on_sec) .. " · " .. st.dayCount .. " kez"
  end
  return { op = op, target = target, status = table.concat(parts, " · "),
           dayOnSec = on_sec, dayCount = st.dayCount or 0 }
end

-- Hedef sıcaklık değiştirildiğinde moda göre nereye yazılacağı.
function M.apply_setpoint(st, prefs, now, value)
  value = M.clamp_setpoint(value)
  local mode = st.mode or "heat"
  if mode == "off" then
    st.mode, st.heatTarget = "heat", value
  elseif mode == "eco" then
    st.ecoTarget = value
  elseif mode == "schedule" then
    local _, next_epoch, label = M.schedule(prefs, now)
    if next_epoch then
      st.override = { temp = value, untilEpoch = next_epoch, untilLabel = label }
    else
      st.heatTarget = value
    end
  else
    st.heatTarget = value
  end
  return value
end

function M.apply_temperature(st, now, value)
  value = tonumber(value)
  if not value then return false end
  st.temp = value
  st.tempTs = now
  st.fault = nil
  return true
end

function M.apply_mode(st, mode)
  if not M.valid_mode(mode) then return false end
  st.mode = mode
  st.override = nil
  st.fault = nil
  return true
end

-- Ekranda gösterilecek hedef: kapalı modda ısıtma hedefini göster (donma değil)
function M.display_setpoint(st, target)
  if (st.mode or "heat") == "off" then return st.heatTarget or 21 end
  return target or st.heatTarget or 21
end

return M
