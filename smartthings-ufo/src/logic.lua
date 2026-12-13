-- UFO ısıtıcı zamanlama mantığı: açıldıktan belirli süre sonra kendiliğinden kapanır.
-- SmartThings'e bağımlı değildir (test edilebilir).
--
-- Durum (st):
--   on       : ısıtıcı açık mı
--   onSince  : açıldığı an (epoch sn)
--   note     : son otomatik olayın açıklaması
local M = {}

local function max_on(p)
  return math.max(1, tonumber(p and p.maxOnMin) or 30) * 60
end

function M.fmt_left(sec)
  sec = math.max(0, math.floor(sec + 0.5))
  if sec < 60 then return sec .. " sn" end
  local m = math.ceil(sec / 60)
  if m < 60 then return m .. " dk" end
  return string.format("%d sa %d dk", m // 60, m % 60)
end

function M.turn_on(st, now)
  st.on = true
  st.onSince = now
  st.note = nil
end

function M.turn_off(st)
  st.on = false
  st.onSince = nil
  st.note = nil
end

-- Zamanı ilerlet. Süre dolduysa kapatır ve true döner.
function M.tick(st, prefs, now)
  if st.on and st.onSince and now - st.onSince >= max_on(prefs) then
    st.on = false
    st.onSince = nil
    st.note = "Süre doldu, kapatıldı"
    return true
  end
  return false
end

-- Kapanma anı (açık değilse nil)
function M.next_event(st, prefs)
  if st.on and st.onSince then return st.onSince + max_on(prefs) end
  return nil
end

function M.status(st, prefs, now)
  if st.on and st.onSince then
    return "Açık · " .. M.fmt_left(st.onSince + max_on(prefs) - now) .. " sonra kapanacak"
  end
  return st.note or "Kapalı"
end

return M
