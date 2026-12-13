-- SmartThings Edge sürücüsü: UFO ısıtıcı (sanal anahtar + zamanlama)
--
-- Bu sürücü ısıtıcıyı doğrudan sürmez. Kurallar "UFO Isıtıcı" anahtarını izler:
--   açık  -> "Ufo aç" kısayolu,  kapalı -> "Ufo kapat" kısayolu.
-- Zamanlama (otomatik kapanma, döngü modu) burada, hub üzerinde çalışır.
local capabilities = require "st.capabilities"
local Driver = require "st.driver"
local log = require "log"
local logic = require "logic"

local STATUS_ID = "aboutwinter53853.durum"
local st_ok, status_cap = pcall(function() return capabilities[STATUS_ID] end)
if not st_ok then status_cap = nil end

local PROFILE = "ufo-isitici.v2"
local DNI = "ufo-isitici-1"
local STATUS_TICK_SEC = 30
local KEYS = { "on", "onSince", "sessionStart", "waitUntil", "cycle", "note" }

local function load(device)
  local st = {}
  for _, k in ipairs(KEYS) do st[k] = device:get_field(k) end
  return st
end

local function save(device, st)
  for _, k in ipairs(KEYS) do device:set_field(k, st[k], { persist = true }) end
end

local function emit_switch(device, comp_id, on)
  local comp = device.profile.components[comp_id]
  if not comp then return end
  local v = on and "on" or "off"
  if device:get_latest_state(comp_id, capabilities.switch.ID, "switch") ~= v then
    device:emit_component_event(comp, on and capabilities.switch.switch.on() or capabilities.switch.switch.off())
  end
end

local function publish(device, st)
  emit_switch(device, "main", st.on == true)
  emit_switch(device, "cycle", st.cycle == true)
  if status_cap then
    local text = logic.status(st, device.preferences, os.time())
    if device:supports_capability_by_id(STATUS_ID, "main")
        and device:get_latest_state("main", STATUS_ID, "status") ~= text then
      device:emit_event(status_cap.status(text, { visibility = { displayed = false } }))
    end
  end
end

local schedule -- ileri bildirim

local function run(device)
  local st = load(device)
  local ok, changed = pcall(logic.tick, st, device.preferences, os.time())
  if not ok then
    -- Beklenmeyen hata: güvenli tarafta kal, ısıtıcıyı kapat.
    log.error("UFO zamanlama hatası: " .. tostring(changed))
    logic.turn_off(st)
    st.note = "İç hata, kapatıldı"
    changed = true
  end
  if changed then log.info("UFO " .. (st.on and "AÇILDI" or "KAPANDI") .. " (zamanlayıcı)") end
  save(device, st)
  publish(device, st)
  schedule(device)
end

schedule = function(device)
  local old = device:get_field("evt_timer")
  if old then device.thread:cancel_timer(old) end
  device:set_field("evt_timer", nil)
  local ne = logic.next_event(load(device), device.preferences)
  if ne then
    local delay = math.max(0.5, ne - os.time())
    device:set_field("evt_timer", device.thread:call_with_delay(delay, function() run(device) end, "ufo-evt"))
  end
end

local function update(fn)
  return function(_, device, command)
    local st = load(device)
    fn(st, command, device)
    save(device, st)
    run(device)
  end
end

local function on_cmd(st, command)
  if command.component == "cycle" then logic.set_cycle(st, true)
  else logic.turn_on(st, os.time()) end
end

local function off_cmd(st, command)
  if command.component == "cycle" then logic.set_cycle(st, false)
  else logic.turn_off(st) end
end

local function device_init(_, device)
  -- v1 profili (yanlış başlıklı durum yeteneği) -> v2
  if not device:supports_capability_by_id(STATUS_ID, "main") then
    log.info("Profil " .. PROFILE .. " olarak güncelleniyor")
    device:try_update_metadata({ profile = PROFILE })
  end
  local old = device:get_field("status_timer")
  if old then device.thread:cancel_timer(old) end
  device:set_field("status_timer",
    device.thread:call_on_schedule(STATUS_TICK_SEC, function() run(device) end, "ufo-status"))
  device:online()
  run(device)   -- hub yeniden başladıysa geçmiş süreleri hemen uygula
end

local function device_removed(_, device)
  for _, k in ipairs({ "evt_timer", "status_timer" }) do
    local t = device:get_field(k)
    if t then device.thread:cancel_timer(t) end
  end
end

local function discovery_handler(driver)
  for _, d in ipairs(driver:get_devices()) do
    if d.device_network_id == DNI then return end
  end
  log.info("UFO Isıtıcı oluşturuluyor")
  driver:try_create_device({
    type = "LAN",
    device_network_id = DNI,
    label = "UFO Isıtıcı",
    profile = PROFILE,
    manufacturer = "DIY",
    model = "UfoIsitici",
    vendor_provided_label = "UFO Isıtıcı",
  })
end

local driver = Driver("ufo-isitici", {
  discovery = discovery_handler,
  lifecycle_handlers = {
    init = device_init,
    added = device_init,
    infoChanged = function(_, device) run(device) end,
    removed = device_removed,
  },
  capability_handlers = {
    [capabilities.switch.ID] = {
      [capabilities.switch.commands.on.NAME] = update(on_cmd),
      [capabilities.switch.commands.off.NAME] = update(off_cmd),
    },
  },
})

driver:run()
