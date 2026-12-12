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

function M.state(ip)
  return get(ip, "/api/state")
end

-- params: { power = 1, dim = 40, ... }
function M.set(ip, params)
  local q = {}
  for k, v in pairs(params) do
    q[#q + 1] = k .. "=" .. tostring(math.floor(tonumber(v) or 0))
  end
  if #q == 0 then return M.state(ip) end
  return get(ip, "/api/set?" .. table.concat(q, "&"))
end

return M
