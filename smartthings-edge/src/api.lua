-- Kartın yerel HTTP API'si için küçük istemci.
local cosock = require "cosock"
local http = cosock.asyncify "socket.http"
local ltn12 = require "ltn12"
local json = require "dkjson"
local log = require "log"

http.TIMEOUT = 5

local M = {}

local function get(ip, path)
  local chunks = {}
  local ok, code = http.request({
    url = "http://" .. ip .. path,
    method = "GET",
    sink = ltn12.sink.table(chunks),
  })
  if not ok or code ~= 200 then
    log.warn(string.format("HTTP %s%s başarısız: %s", ip, path, tostring(code)))
    return nil
  end
  local obj = json.decode(table.concat(chunks))
  if type(obj) ~= "table" then return nil end
  return obj
end

local function query(params)
  local q = {}
  for k, v in pairs(params) do
    q[#q + 1] = k .. "=" .. tostring(math.floor(tonumber(v) or 0))
  end
  table.sort(q)
  return table.concat(q, "&")
end

function M.state(ip)
  return get(ip, "/api/state")
end

-- params: { power = 1, level = 40, anim = 2, dur = 10, ... }
function M.set(ip, params)
  local q = query(params)
  if q == "" then return M.state(ip) end
  return get(ip, "/api/set?" .. q)
end

-- n: 1..6 (1 = en alt basamak), params: { on = 1, level = 40 }
function M.led(ip, n, params)
  params.n = n
  return get(ip, "/api/led?" .. query(params))
end

-- { {id=0,key="none",name="Kapalı",sec=0}, ... } ; eski firmware'de nil
function M.anims(ip)
  return get(ip, "/api/anims")
end

return M
