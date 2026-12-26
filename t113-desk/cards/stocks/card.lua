-- DSC card SDK v1; this file runs entirely on the device.
local function cut(s, count)
  s = tostring(s or "")
  local at = utf8.offset(s, count + 1)
  return at and (s:sub(1, at - 1) .. "…") or s
end
local function number(n)
  if type(n) ~= "number" then return "--" end
  if n >= 1000000 then return string.format("%.2fM", n / 1000000) end
  if n >= 1000 then return string.format("%.1fk", n / 1000) end
  return string.format("%.0f", n)
end
local function palette(ctx)
  if ctx.theme == "light" then
    return { bg="#F3F5F7", fg="#14202D", muted="#526474", panel="#E3E9EE", accent="#147A66", red="#B13E4B" }
  end
  return { bg="#0B1117", fg="#E9F0F4", muted="#8496A7", panel="#17232E", accent="#80DDBA", red="#FF9FAD" }
end
local function canvas(ctx, title, subtitle)
  local p = palette(ctx)
  local sx, sy = ctx.width / 480, ctx.height / 300
  local scene = {width=ctx.width, height=ctx.height, background=p.bg, nodes={}}
  local function add(node)
    node.x, node.y = node.x * sx, node.y * sy
    if node.width then node.width = node.width * sx end
    if node.height then node.height = node.height * sy end
    if node.fontSize then node.fontSize = node.fontSize * math.min(sx, sy) end
    if node.radius then node.radius = node.radius * math.min(sx, sy) end
    scene.nodes[#scene.nodes + 1] = node
  end
  local function text(id, x, y, value, size, color, width, height)
    add({id=id,type="text",x=x,y=y,text=tostring(value or ""),fontSize=size,
         color=color or p.fg,width=width or (456-x),height=height or (size*1.45)})
  end
  text("heading",24,19,title,17,p.fg,320)
  text("subtitle",24,45,subtitle or "",11,p.muted,430)
  if ctx.data.demo then text("demo",372,22,"演示数据",11,p.red,90) end
  return scene, add, text, p
end
local function status(data)
  if not data or data.freshness == "unconfigured" then return "尚未配置数据源" end
  if data.freshness == "error" then return "更新失败 · 保留上次数据" end
  if data.freshness == "cached" then return "缓存数据 · 以更新时间为准" end
  return "已同步 · 以更新时间为准"
end
local function stamp(s)
  return s and tostring(s):gsub("T", " "):sub(1,19) or "尚未同步"
end
local function selection(ctx, count)
  if count < 1 then return 1 end
  return ((tonumber(ctx.state.selected) or 1) - 1) % count + 1
end
local function select_event(ctx, event, count)
  if count < 1 then return nil end
  if event.type == "rotate" or event.type == "click" then
    local delta = event.type == "click" and 1 or (event.delta or 0)
    return {selected=(selection(ctx,count)-1+delta)%count+1}
  end
  return nil
end
return {
  render = function(ctx)
    local rows = ctx.data.stocks or {}
    local scene, add, text, p = canvas(ctx,"行情观察","行情可能延迟，请以数据源时间为准")
    if #rows == 0 then
      text("empty",24,107,"添加你的关注列表",29,p.fg,430)
      text("help",24,164,"配置行情源与 API Key 后由设备联网更新",14,p.muted,430)
      return scene
    end
    local q = rows[selection(ctx,#rows)]
    text("symbol",24,81,cut(q.symbol or "",30),22,p.fg,270)
    text("currency",330,86,q.currency or "",12,p.muted,125)
    text("price",24,113,type(q.price)=="number" and string.format("%.2f",q.price) or "--",49,p.fg,350,65)
    local delta = q.changePercent
    text("change",26,183,type(delta)=="number" and string.format("%+.2f%%",delta) or "暂无报价",17,
         type(delta)=="number" and delta < 0 and p.red or p.accent,200)
    if q.history and #q.history > 1 then
      add({id="history",type="sparkline",x=248,y=183,width=203,height=45,values=q.history,color=p.accent,strokeWidth=2})
    end
    text("status",24,236,status(q),11,p.muted,430)
    text("time",24,262,stamp(q.updatedAt),11,p.muted,430)
    return scene
  end,
  on_event = function(ctx,event) return select_event(ctx,event,#(ctx.data.stocks or {})) end
}
