-- SSDP ile yerel ağdaki Merdiven LED kartlarını bulur.
local socket = require "cosock.socket"
local luasocket = require "socket"
local log = require "log"

local M = {}

M.SEARCH_TARGET = "urn:schemas-upnp-org:device:StairLed:1"

local MSEARCH = table.concat({
  "M-SEARCH * HTTP/1.1",
  "HOST: 239.255.255.250:1900",
  'MAN: "ssdp:discover"',
  "MX: 2",
  "ST: " .. M.SEARCH_TARGET,
  "", "",
}, "\r\n")

local function parse_headers(data)
  local headers = {}
  for line in data:gmatch("[^\r\n]+") do
    local k, v = line:match("^([^:]+):%s*(.-)%s*$")
    if k then headers[k:lower()] = v end
  end
  return headers
end

-- { [uuid] = ip, ... } döndürür
function M.search(timeout)
  timeout = timeout or 4
  local found = {}
  local s = socket.udp()
  if not s then return found end
  s:setsockname("*", 0)
  local ok, err = s:sendto(MSEARCH, "239.255.255.250", 1900)
  if not ok then
    log.warn("SSDP gönderilemedi: " .. tostring(err))
    s:close()
    return found
  end

  local deadline = luasocket.gettime() + timeout
  while true do
    local remaining = deadline - luasocket.gettime()
    if remaining <= 0 then break end
    s:settimeout(remaining)
    local data, ip = s:receivefrom()
    if not data then break end -- zaman aşımı
    local h = parse_headers(data)
    if h.st and h.st:lower() == M.SEARCH_TARGET:lower() and h.usn and h.location then
      local uuid = h.usn:match("^(uuid:[^:]+)") or h.usn
      local host = h.location:match("^http://([^:/]+)") or ip
      found[uuid] = host
      log.info(string.format("SSDP: %s -> %s", uuid, host))
    end
  end
  s:close()
  return found
end

return M
