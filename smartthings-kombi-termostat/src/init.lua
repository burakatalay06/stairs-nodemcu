-- SmartThings Edge sürücüsü: Sanal kombi termostatı (hub üzerinde, yerel çalışır)
--
-- Sıcaklık girişi: bir kural termometrenin sıcaklığını setTemperature komutuyla gönderir.
-- Kombi çıkışı: bir kural thermostatOperatingState = heating ise kombiyi açar, değilse kapatır.
local capabilities = require "st.capabilities"
local Driver = require "st.driver"
local log = require "log"
local logic = require "logic"

local CUSTOM_ID = "aboutwinter53853.kombiTermostat"
local kt_ok, kt = pcall(function() return capabilities[CUSTOM_ID] end)
if not kt_ok then kt = nil end
local PROFILE = "kombi-termostat.v1"
local DNI = "kombi-termostat-1"
local TICK_SEC = 30

local STATE_KEYS = { "mode", "heatTarget", "ecoTarget", "override", "temp", "tempTs",
                     "heating", "lastSwitch", "heatStart", "fault",
                     "dayKey", "dayOnSec", "dayCount" }

---------------------------------------------------------------- kalıcı durum
local function load_state(device)
  local st = {}
  for _, k in ipairs(STATE_KEYS) do st[k] = device:get_field(k) end
  st.mode = st.mode or "heat"
  st.heatTarget = st.heatTarget or 21
  st.ecoTarget = st.ecoTarget or 18
  return st
end

local function save_state(device, st)
  for _, k in ipairs(STATE_KEYS) do device:set_field(k, st[k], { persist = true }) end
end

---------------------------------------------------------------- olaylar
local function latest(device, cap, attr)
  return device:get_latest_state("main", cap.ID, attr)
end

local function emit_if(device, cap, attr, value, event)
  if latest(device, cap, attr) ~= value then device:emit_event(event) end
end

local function publish(device, st, res)
  emit_if(device, capabilities.thermostatMode, "thermostatMode", st.mode,
    capabilities.thermostatMode.thermostatMode(st.mode))
  local sp = logic.display_setpoint(st, res.target)
  emit_if(device, capabilities.thermostatHeatingSetpoint, "heatingSetpoint", sp,
    capabilities.thermostatHeatingSetpoint.heatingSetpoint({ value = sp, unit = "C" }))
  emit_if(device, capabilities.thermostatOperatingState, "thermostatOperatingState", res.op,
    capabilities.thermostatOperatingState.thermostatOperatingState(res.op))
  if st.temp then
    emit_if(device, capabilities.temperatureMeasurement, "temperature", st.temp,
      capabilities.temperatureMeasurement.temperature({ value = st.temp, unit = "C" }))
  end
  if kt then
    -- Durum satırı sık değişir (dakika sayacı); geçmiş listesini doldurmasın.
    emit_if(device, kt, "status", res.status,
      kt.status(res.status, { visibility = { displayed = false } }))
  end
end

local function evaluate(device)
  local st = load_state(device)
  local was = st.heating
  local ok, res = pcall(logic.evaluate, st, device.preferences or {}, os.time())
  if not ok then
    -- Mantıkta beklenmeyen hata: güvenli tarafta kal, ısıtmayı durdur.
    log.error("Termostat hatası: " .. tostring(res))
    st.heating = false
    st.fault = "İç hata, ısıtma durdu"
    res = { op = "idle", target = nil, status = "⚠ İç hata, ısıtma durdu" }
  end
  save_state(device, st)
  if was ~= st.heating then
    log.info(string.format("Kombi %s (sıcaklık %s, hedef %s)", st.heating and "AÇ" or "KAPAT",
      tostring(st.temp), tostring(res.target)))
  end
  publish(device, st, res)
end

local function init_static(device)
  device:emit_event(capabilities.thermostatMode.supportedThermostatModes(logic.MODES,
    { visibility = { displayed = false } }))
  device:emit_event(capabilities.thermostatHeatingSetpoint.heatingSetpointRange(
    { value = { minimum = logic.MIN_SETPOINT, maximum = logic.MAX_SETPOINT, step = logic.STEP }, unit = "C" },
    { visibility = { displayed = false } }))
end

---------------------------------------------------------------- komutlar
local function with_state(fn)
  return function(_, device, command)
    local st = load_state(device)
    fn(st, device, command)
    save_state(device, st)
    evaluate(device)
  end
end

local set_mode = function(mode)
  return with_state(function(st) logic.apply_mode(st, mode) end)
end

local handlers = {
  set_setpoint = with_state(function(st, device, command)
    logic.apply_setpoint(st, device.preferences or {}, os.time(), command.args.setpoint)
  end),
  set_mode = with_state(function(st, _, command)
    if not logic.apply_mode(st, command.args.mode) then
      log.warn("Desteklenmeyen mod: " .. tostring(command.args.mode))
    end
  end),
  set_temperature = with_state(function(st, _, command)
    logic.apply_temperature(st, os.time(), command.args.temperature)
  end),
}

---------------------------------------------------------------- yaşam döngüsü
local function device_init(_, device)
  init_static(device)
  local old = device:get_field("tick")
  if old then device.thread:cancel_timer(old) end
  device:set_field("tick", device.thread:call_on_schedule(TICK_SEC, function() evaluate(device) end, "tick"))
  device:online()
  evaluate(device)
end

local function info_changed(_, device)
  evaluate(device)
end

local function device_removed(_, device)
  local t = device:get_field("tick")
  if t then device.thread:cancel_timer(t) end
end

-- "Yakındakileri tara" ile tek bir sanal termostat oluşturur.
local function discovery_handler(driver, _, _)
  for _, d in ipairs(driver:get_devices()) do
    if d.device_network_id == DNI then return end
  end
  log.info("Kombi termostatı oluşturuluyor")
  driver:try_create_device({
    type = "LAN",
    device_network_id = DNI,
    label = "Kombi Termostatı",
    profile = PROFILE,
    manufacturer = "DIY",
    model = "KombiTermostat",
    vendor_provided_label = "Kombi Termostatı",
  })
end

local capability_handlers = {
  [capabilities.thermostatHeatingSetpoint.ID] = {
    [capabilities.thermostatHeatingSetpoint.commands.setHeatingSetpoint.NAME] = handlers.set_setpoint,
  },
  [capabilities.thermostatMode.ID] = {
    [capabilities.thermostatMode.commands.setThermostatMode.NAME] = handlers.set_mode,
    [capabilities.thermostatMode.commands.heat.NAME] = set_mode("heat"),
    [capabilities.thermostatMode.commands.off.NAME] = set_mode("off"),
    [capabilities.thermostatMode.commands.auto.NAME] = set_mode("schedule"),
  },
}
if kt then
  capability_handlers[CUSTOM_ID] = {
    [kt.commands.setTemperature.NAME] = handlers.set_temperature,
  }
else
  log.error("Özel yetenek yüklenemedi: " .. CUSTOM_ID)
end

local driver = Driver("kombi-termostat", {
  discovery = discovery_handler,
  lifecycle_handlers = {
    init = device_init,
    added = device_init,
    infoChanged = info_changed,
    removed = device_removed,
  },
  capability_handlers = capability_handlers,
})

driver:run()
