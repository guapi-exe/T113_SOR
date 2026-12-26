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
    local rows = ctx.data.conversations or {}
    local scene, add, text, p = canvas(ctx,"对话动态","最近同步的会话 · 不是实时聊天窗口")
    if #rows == 0 then
      text("empty",24,111,"还没有对话记录",29,p.fg,430)
      text("help",24,165,"连接可用的数据源后，在此查看会话摘要",14,p.muted,430)
      return scene
    end
    local i = selection(ctx,#rows)
    local row = rows[i]
    text("app",24,81,cut(row.app or "AI",32),13,p.accent,420)
    text("title",24,111,cut(row.title or "未命名会话",34),25,p.fg,432,74)
    text("preview",24,191,cut(row.preview or "正文预览未开启",58),13,p.muted,430,44)
    text("time",24,257,stamp(row.updatedAt),11,p.muted,330)
    text("page",390,257,i.." / "..#rows,11,p.accent,70)
    return scene
  end,
  on_event = function(ctx,event) return select_event(ctx,event,#(ctx.data.conversations or {})) end
}
