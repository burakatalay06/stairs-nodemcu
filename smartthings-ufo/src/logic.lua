-- UFO ısıtıcı zamanlama mantığı. SmartThings'e bağımlı değildir (test edilebilir).
--
-- Durum (st):
--   on            : ısıtıcı açık mı
--   onSince       : bu açılışın başladığı an (epoch sn)
--   sessionStart  : döngü oturumunun başladığı an (ilk elle açılış)
--   waitUntil     : döngü modunda yeniden açılma anı (kapalı beklerken)
--   cycle         : döngü modu açık mı
--   note          : son otomatik olayın açıklaması
local M = {}

local function prefs_of(p)
  p = p or {}
  return {
    max_on = math.max(1, tonumber(p.maxOnMin) or 30) * 60,
    wait = math.max(1, tonumber(p.cycleWaitSec) or 5),
    limit = math.max(0, tonumber(p.cycleLimitHours) or 4) * 3600,
  }
end

function M.fmt_left(sec)
  sec = math.max(0, math.floor(sec + 0.5))
  if sec < 60 then return sec .. " sn" end
  local m = math.ceil(sec / 60)
  if m < 60 then return m .. " dk" end
  return string.format("%d sa %d dk", m // 60, m % 60)
end

-- Elle açma
function M.turn_on(st, now)
  st.on = true
  st.onSince = now
  st.sessionStart = st.sessionStart or now
  st.waitUntil = nil
  st.note = nil
end

-- Elle kapatma: döngü oturumu da biter
function M.turn_off(st)
  st.on = false
  st.onSince = nil
  st.sessionStart = nil
  st.waitUntil = nil
  st.note = nil
end

function M.set_cycle(st, enabled)
  st.cycle = enabled and true or false
  if not st.cycle and st.waitUntil then
    -- beklerken döngü kapatıldı: kapalı kal
    st.waitUntil = nil
    st.sessionStart = nil
    st.note = "Döngü kapatıldı"
  end
end

-- Zamanı ilerlet. Durum değiştiyse true döner (on/off değişimi).
function M.tick(st, prefs, now)
  local p = prefs_of(prefs)
  if st.on and st.onSince and now - st.onSince >= p.max_on then
    st.on = false
    st.onSince = nil
    local session_ok = p.limit == 0 or (st.sessionStart and now - st.sessionStart < p.limit)
    if st.cycle and session_ok then
      st.waitUntil = now + p.wait
      st.note = nil
    else
      st.note = st.cycle and "Döngü sınırı doldu, kapatıldı" or "Süre doldu, kapatıldı"
      st.sessionStart = nil
      st.waitUntil = nil
    end
    return true
  end
  if not st.on and st.waitUntil and now >= st.waitUntil then
    st.waitUntil = nil
    st.on = true
    st.onSince = now
    return true
  end
  return false
end

-- Bir sonraki zamanlanmış olayın anı (yoksa nil)
function M.next_event(st, prefs)
  local p = prefs_of(prefs)
  if st.on and st.onSince then return st.onSince + p.max_on end
  if not st.on and st.waitUntil then return st.waitUntil end
  return nil
end

function M.status(st, prefs, now)
  local p = prefs_of(prefs)
  local parts = {}
  if st.on then
    parts[#parts + 1] = "Açık · " .. M.fmt_left(st.onSince + p.max_on - now) .. " sonra kapanacak"
    if st.cycle then
      if p.limit == 0 then
        parts[#parts + 1] = "döngü sınırsız"
      elseif st.sessionStart then
        parts[#parts + 1] = "döngü " .. M.fmt_left(st.sessionStart + p.limit - now) .. " daha"
      end
    end
  elseif st.waitUntil then
    parts[#parts + 1] = "Döngü · " .. M.fmt_left(st.waitUntil - now) .. " sonra açılacak"
  else
    parts[#parts + 1] = st.note or "Kapalı"
  end
  return table.concat(parts, " · ")
end

return M
