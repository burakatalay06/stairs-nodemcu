-- SmartThings Edge sürücüsü: ESP8266 Merdiven LED (yerel ağ)
local capabilities = require "st.capabilities"
local Driver = require "st.driver"
local log = require "log"
local discovery = require "discovery"
local api = require "api"

local PROFILE = "stair-led.v1"
local MAX_FAILS = 3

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

local function emit(device, component_id, event)
  local comp = device.profile.components[component_id]
  if comp then device:emit_component_event(comp, event) end
end

local function emit_state(device, st)
  device:set_field("fails", 0)
  device:online()
  local sw = capabilities.switch.switch
  emit(device, "main", st.power and sw.on() or sw.off())
  emit(device, "main", capabilities.switchLevel.level(tonumber(st.dim) or 0))
  emit(device, "full", st.full and sw.on() or sw.off())
  emit(device, "full", capabilities.switchLevel.level(tonumber(st.fullLevel) or 0))
  emit(device, "animation", st.anim and sw.on() or sw.off())
end

-- İstek gönder; başarısızsa bir kez yeniden keşfet ve tekrar dene.
local function call(device, fn)
  local ip = current_ip(device)
  local st = ip and fn(ip)
  if not st then
    local new_ip = rediscover(device)
    if new_ip then st = fn(new_ip) end
  end
  if st then
    emit_state(device, st)
  else
    local fails = (device:get_field("fails") or 0) + 1
    device:set_field("fails", fails)
    if fails >= MAX_FAILS then device:offline() end
  end
  return st
end

local function refresh(_, device)
  call(device, api.state)
end

local function send(device, params)
  call(device, function(ip) return api.set(ip, params) end)
end

local function schedule_poll(driver, device)
  local old = device:get_field("poll_timer")
  if old then device.thread:cancel_timer(old) end
  local interval = tonumber(device.preferences and device.preferences.pollInterval) or 15
  local t = device.thread:call_on_schedule(interval, function() refresh(driver, device) end, "poll")
  device:set_field("poll_timer", t)
end

---------------------------------------------------------------- komutlar
local function switch_cmd(value)
  return function(_, device, command)
    local c = command.component
    if c == "full" then
      send(device, { full = value })
    elseif c == "animation" then
      send(device, { anim = value })
    else
      send(device, { power = value })
    end
  end
end

local function set_level(_, device, command)
  local level = math.floor(tonumber(command.args.level) or 0)
  if command.component == "full" then
    send(device, { fullLevel = level })
  else
    send(device, { dim = level, power = (level > 0) and 1 or 0 })
  end
end

---------------------------------------------------------------- yaşam döngüsü
local function device_init(driver, device)
  local ip = discovered_ips[device.device_network_id]
  if ip and not device:get_field("ip") then device:set_field("ip", ip, { persist = true }) end
  schedule_poll(driver, device)
  refresh(driver, device)
end

local function device_added(driver, device)
  refresh(driver, device)
end

local function info_changed(driver, device, _, args)
  local old = args.old_st_store and args.old_st_store.preferences or {}
  if old.pollInterval ~= device.preferences.pollInterval then schedule_poll(driver, device) end
  if old.ipAddress ~= device.preferences.ipAddress then refresh(driver, device) end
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
      [capabilities.switchLevel.commands.setLevel.NAME] = set_level,
    },
    [capabilities.refresh.ID] = {
      [capabilities.refresh.commands.refresh.NAME] = refresh,
    },
  },
})

driver:run()
