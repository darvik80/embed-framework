-- Minimal Lua applet: telemetry + desired attrs + dynamic RPC
embed.log(4, "hello lua")

local n = 0

embed.on_attr("mode", function(key, jsonValue)
  embed.log(4, "desired " .. key .. "=" .. tostring(jsonValue))
  embed.report_attr(key, jsonValue)
end)

embed.rpc_register("hello_echo", function(paramsJson)
  embed.log(4, "hello_echo " .. tostring(paramsJson))
  return '{"echo":true,"params":' .. (paramsJson or "{}") .. '}', "ok", 0
end)

embed.every(5000, function()
  n = n + 1
  embed.log(4, "lua tick " .. tostring(n))
  embed.publish_telemetry("hello_lua_ticks", n)
end)
