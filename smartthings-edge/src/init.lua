-- SmartThings Edge sürücüsü: ESP8266 Merdiven LED (yerel ağ, bulut gerekmez)
local capabilities = require "st.capabilities"
local Driver = require "st.driver"
local log = require "log"
local discovery = require "discovery"
local api = require "api"

local PROFILE = "stair-led.v3"
local DURUM_ID = "aboutwinter53853.durum"
local durum_ok, durum_cap = pcall(function() return capabilities[DURUM_ID] end)
if not durum_ok then durum_cap = nil end
local MAX_FAILS = 3
local STEP_COUNT = 6
local OFF_MODE = "Kapalı"

-- keşif sırasında bulunan IP'ler (uuid -> ip)
local discovered_ips = {}

---------------------------------------------------------------- yardımcılar
local function manual_ip(device)
  local p = device.preferences and device.preferences.ipAddress
  if p and p ~= "" and p ~= "auto" then return p end
  return nil
end

local function current_ip(device)
  return manual_ip(device) or device:get_field("ip") or discovered_ips[device.device_network_id]
end

local function rediscover(device)
  if manual_ip(device) then return nil end
  local found = discovery.search(3)
  for uuid, ip in pairs(found) do discovered_ips[uuid] = ip end
  local ip = found[device.device_network_id]
  if ip then device:set_field("ip", ip, { persist = true }) end
  return ip
end

-- Değer değiştiyse olay gönder (her sorguda gereksiz olay üretme).
local function set_attr(device, comp_id, cap, attr, value, event)
  local comp = device.profile.components[comp_id]
  if not comp or value == nil then return end
  if not device:supports_capability_by_id(cap.ID, comp_id) then return end
  if device:get_latest_state(comp_id, cap.ID, attr) == value then return end
  device:emit_component_event(comp, event)
end

local function set_switch(device, comp_id, on)
  local sw = capabilities.switch.switch
  set_attr(device, comp_id, capabilities.switch, "switch", on and "on" or "off", on and sw.on() or sw.off())
end

local function set_level(device, comp_id, level)
  level = tonumber(level)
  if not level then return end
  level = math.max(0, math.min(100, math.floor(level)))
  set_attr(device, comp_id, capabilities.switchLevel, "level", level, capabilities.switchLevel.level(level))
end

-- Animasyon listesini karttan al ve SmartThings'e bildir (bir kez).
local function load_anims(device, ip)
  if device:get_field("anims") then return end
  local list = api.anims(ip)
  if type(list) ~= "table" or #list == 0 then return end
  local names, by_name = {}, {}
  for _, a in ipairs(list) do
    if type(a) == "table" and a.name and a.id then
      names[#names + 1] = a.name
      by_name[a.name] = a.id
    end
  end
  device:set_field("anims", by_name)
  local comp = device.profile.components.animation
  if comp and device:supports_capability_by_id(capabilities.mode.ID, "animation") then
    device:emit_component_event(comp, capabilities.mode.supportedModes(names, { visibility = { displayed = false } }))
  end
end

local function emit_state(device, st)
  device:set_field("fails", 0)
  if device:get_field("is_online") ~= true then
    device:online()
    device:set_field("is_online", true)
  end

  set_switch(device, "main", st.power)
  set_level(device, "main", st.dim)
  set_switch(device, "full", st.full)
  set_level(device, "full", st.fullLevel)
  set_switch(device, "animation", st.anim)
  if st.animName then
    local mode = st.anim and st.animName or OFF_MODE
    set_attr(device, "animation", capabilities.mode, "mode", mode, capabilities.mode.mode(mode))
  end
  if st.ezan ~= nil then
    set_switch(device, "ezan", st.ezan)
    local text
    if not st.timeOk then text = "Saat bekleniyor (internet)"
    elseif (tonumber(st.ezanActive) or 0) > 0 then text = "Şimdi: " .. tostring(st.ezanName)
    elseif st.next and st.next ~= "" then text = "Sıradaki: " .. st.next
    else text = "Bugünün vakitleri bitti" end
    if not st.ezan then text = "Kapalı · " .. text end
    local comp = device.profile.components.ezan
    if durum_cap and comp and device:supports_capability_by_id(DURUM_ID, "ezan")
        and device:get_latest_state("ezan", DURUM_ID, "status") ~= text then
      device:emit_component_event(comp, durum_cap.status(text, { visibility = { displayed = false } }))
    end
  end
  if type(st.leds) == "table" then
    for n = 1, STEP_COUNT do
      local l = st.leds[n]
      if type(l) == "table" then
        set_switch(device, "step" .. n, l[1] == 1)
        set_level(device, "step" .. n, l[2])
      end
    end
  end
end

-- İstek gönder; başarısızsa bir kez yeniden keşfet ve tekrar dene.
local function call(device, fn)
  local ip = current_ip(device)
  local st = ip and fn(ip)
  if not st then
    local new_ip = rediscover(device)
    if new_ip then
      ip = new_ip
      st = fn(ip)
    end
  end
  if st then
    emit_state(device, st)
    load_anims(device, ip)
  else
    local fails = (device:get_field("fails") or 0) + 1
    device:set_field("fails", fails)
    if fails >= MAX_FAILS and device:get_field("is_online") ~= false then
      log.warn("Kart yanıt vermiyor, cihaz çevrimdışı işaretlendi")
      device:offline()
      device:set_field("is_online", false)
    end
  end
  return st
end

local function refresh(_, device)
  call(device, api.state)
end

local function send(device, params)
  call(device, function(ip) return api.set(ip, params) end)
end

local function send_led(device, n, params)
  call(device, function(ip) return api.led(ip, n, params) end)
end

local function schedule_poll(driver, device)
  local old = device:get_field("poll_timer")
  if old then device.thread:cancel_timer(old) end
  local interval = tonumber(device.preferences and device.preferences.pollInterval) or 15
  local t = device.thread:call_on_schedule(interval, function() refresh(driver, device) end, "poll")
  device:set_field("poll_timer", t)
end

local function step_of(component)
  return tonumber(component and component:match("^step(%d)$"))
end

local function start_anim(device, id)
  local params = { anim = id }
  local dur = tonumber(device.preferences and device.preferences.animDuration) or 0
  if id > 0 and dur > 0 then params.dur = dur end
  if id > 0 then device:set_field("last_anim", id, { persist = true }) end
  send(device, params)
end

---------------------------------------------------------------- komutlar
local function switch_cmd(value)
  return function(_, device, command)
    local c = command.component
    local n = step_of(c)
    if n then
      send_led(device, n, { on = value })
    elseif c == "full" then
      send(device, { full = value })
    elseif c == "ezan" then
      send(device, { ezan = value })
    elseif c == "animation" then
      start_anim(device, value == 1 and (device:get_field("last_anim") or 1) or 0)
    else
      send(device, { power = value })
    end
  end
end

local function set_level_cmd(_, device, command)
  local level = math.floor(tonumber(command.args.level) or 0)
  local c = command.component
  local n = step_of(c)
  if n then
    if level > 0 then send_led(device, n, { on = 1, level = level })
    else send_led(device, n, { on = 0 }) end
  elseif c == "full" then
    send(device, { fullLevel = math.max(1, level) })
  else
    if level > 0 then send(device, { power = 1, level = level })
    else send(device, { power = 0 }) end
  end
end

local function set_mode_cmd(_, device, command)
  local name = command.args.mode
  if name == OFF_MODE then return start_anim(device, 0) end
  local by_name = device:get_field("anims") or {}
  local id = by_name[name]
  if not id then
    log.warn("Bilinmeyen animasyon: " .. tostring(name))
    return
  end
  start_anim(device, id)
end

---------------------------------------------------------------- yaşam döngüsü
local function device_init(driver, device)
  -- eski profillerden (v1: basamaksız, v2: ezansız) v3'e geçiş
  if not device.profile.components.ezan then
    log.info("Profil " .. PROFILE .. " olarak güncelleniyor")
    device:try_update_metadata({ profile = PROFILE })
  end
  local ip = discovered_ips[device.device_network_id]
  if ip and not device:get_field("ip") then device:set_field("ip", ip, { persist = true }) end
  schedule_poll(driver, device)
  refresh(driver, device)
end

local function device_added(driver, device)
  refresh(driver, device)
end

local function info_changed(driver, device, _, args)
  local old = args.old_st_store or {}
  local old_prefs = old.preferences or {}
  if old_prefs.pollInterval ~= device.preferences.pollInterval then schedule_poll(driver, device) end
  if old_prefs.ipAddress ~= device.preferences.ipAddress then refresh(driver, device) end
  -- profil değiştiyse animasyon listesini yeni bileşene yeniden gönder
  local old_profile = old.profile and old.profile.components or {}
  if device.profile.components.animation and not old_profile.step1 then
    device:set_field("anims", nil)
    refresh(driver, device)
  end
end

local function device_removed(_, device)
  local t = device:get_field("poll_timer")
  if t then device.thread:cancel_timer(t) end
end

local function discovery_handler(driver, _, should_continue)
  local known = {}
  for _, d in ipairs(driver:get_devices()) do known[d.device_network_id] = true end

  while should_continue() do
    local found = discovery.search(4)
    for uuid, ip in pairs(found) do
      discovered_ips[uuid] = ip
      if not known[uuid] then
        log.info("Yeni cihaz oluşturuluyor: " .. uuid .. " @ " .. ip)
        driver:try_create_device({
          type = "LAN",
          device_network_id = uuid,
          label = "Merdiven LED",
          profile = PROFILE,
          manufacturer = "DIY",
          model = "StairLED",
          vendor_provided_label = "Merdiven LED",
        })
        known[uuid] = true
      end
    end
  end
end

local driver = Driver("stair-led-lan", {
  discovery = discovery_handler,
  lifecycle_handlers = {
    init = device_init,
    added = device_added,
    infoChanged = info_changed,
    removed = device_removed,
  },
  capability_handlers = {
    [capabilities.switch.ID] = {
      [capabilities.switch.commands.on.NAME] = switch_cmd(1),
      [capabilities.switch.commands.off.NAME] = switch_cmd(0),
    },
    [capabilities.switchLevel.ID] = {
      [capabilities.switchLevel.commands.setLevel.NAME] = set_level_cmd,
    },
    [capabilities.mode.ID] = {
      [capabilities.mode.commands.setMode.NAME] = set_mode_cmd,
    },
    [capabilities.refresh.ID] = {
      [capabilities.refresh.commands.refresh.NAME] = refresh,
    },
  },
})

driver:run()
