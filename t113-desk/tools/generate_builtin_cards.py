"""Rebuild the bundled, self-contained Lua card packages. Python stdlib only."""
from pathlib import Path
import copy
import json

ROOT = Path(__file__).resolve().parents[1]

HELPERS = '''-- T113 Desk card SDK v1; this file runs entirely on the device.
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
'''

CARDS = [
    ("clock", "时钟", "本机时钟与日期，电脑断开后继续运行。", "utility", "Clock", "#80DDBA", 1000,
     ["clock", "storage.state"], [
         {"key":"showSeconds","label":"显示秒","type":"boolean","default":True},
         {"key":"caption","label":"底部文字","type":"string","default":"慢一点，也在向前。"},
     ], '''return {
  render = function(ctx)
    local scene, add, text, p = canvas(ctx,"时钟",ctx.timeZone)
    local show = ctx.state.showSeconds
    if show == nil then show = ctx.settings.showSeconds ~= false end
    local time = ctx.now:sub(12,show and 19 or 16)
    text("time",24,85,time,show and 70 or 88,p.fg,440,108)
    text("date",27,199,ctx.now:sub(1,10),23,p.accent,400)
    text("caption",27,258,cut(ctx.settings.caption or "",34),13,p.muted,420)
    return scene
  end,
  on_event = function(ctx,event)
    if event.type ~= "click" then return nil end
    local show = ctx.state.showSeconds
    if show == nil then show = ctx.settings.showSeconds ~= false end
    return {showSeconds=not show}
  end
}
'''),
    ("ai-usage", "AI 用量", "今日、近 7 天和近 30 天用量，以及按日期排列的每日趋势。", "ai", "Sparkles", "#A4A4A7", 5000,
     ["ai.usage", "storage.state"], [], '''
-- The same scene is embedded in the home carousel and opened as a full card.
local offsets = { UTC=0, ["Asia/Shanghai"]=480, ["Asia/Tokyo"]=540 }
local function month_days(year, month)
  if month == 2 then
    return (year % 4 == 0 and (year % 100 ~= 0 or year % 400 == 0)) and 29 or 28
  end
  return ({31,28,31,30,31,30,31,31,30,31,30,31})[month]
end
local function shift_date(year, month, day, delta)
  while delta < 0 do
    day, delta = day-1, delta+1
    if day == 0 then
      month = month-1
      if month == 0 then year, month = year-1, 12 end
      day = month_days(year, month)
    end
  end
  while delta > 0 do
    day, delta = day+1, delta-1
    if day > month_days(year, month) then
      day, month = 1, month+1
      if month == 13 then year, month = year+1, 1 end
    end
  end
  return year, month, day
end
local function date_in_zone(stamp, offset)
  if type(stamp) ~= "string" then return nil end
  local year, month, day = tonumber(stamp:sub(1,4)), tonumber(stamp:sub(6,7)), tonumber(stamp:sub(9,10))
  if not year or not month or not day or year < 1970 or month < 1 or month > 12 or day < 1 or day > month_days(year,month) then return nil end
  local hour, minute = tonumber(stamp:sub(12,13)) or 0, tonumber(stamp:sub(15,16)) or 0
  local source_offset = 0
  local suffix = stamp:sub(-6)
  if suffix:sub(1,1) == "+" or suffix:sub(1,1) == "-" then
    source_offset = ((tonumber(suffix:sub(2,3)) or 0)*60 + (tonumber(suffix:sub(5,6)) or 0)) * (suffix:sub(1,1)=="-" and -1 or 1)
  end
  return shift_date(year,month,day,math.floor((hour*60+minute+offset-source_offset)/1440))
end
local function key(year, month, day) return string.format("%04d-%02d-%02d",year,month,day) end
local function short_date(date) return date:sub(6,7).."."..date:sub(9,10) end
local function count(value)
  if type(value) ~= "number" or value ~= value or value < 0 or value > 1e15 then return nil end
  return value
end
local function number(value)
  if value == nil then return "—" end
  if value >= 1e9 then return string.format("%.2fB",value/1e9) end
  if value >= 1e7 then return string.format("%.1fM",value/1e6) end
  if value >= 1e6 then return string.format("%.2fM",value/1e6) end
  if value >= 1e3 then return string.format("%.1fk",value/1e3) end
  return string.format("%.0f",value)
end
local function period(ctx) return ctx.state.periodDays == 7 and 7 or 30 end
return {
  render = function(ctx)
    local u = ctx.data.usage or {}
    local days = period(ctx)
    local offset = offsets[u.timeZone] or offsets[ctx.timeZone] or 0
    local year, month, day = date_in_zone(ctx.now,offset)
    local dates, bins, positions = {}, {}, {}
    if year then
      for i=days,1,-1 do
        dates[i], bins[i] = key(year,month,day), 0
        positions[dates[i]] = i
        year, month, day = shift_date(year,month,day,-1)
      end
    end
    local valid, total, peak, active = 0, 0, 0, 0
    for _, record in ipairs(type(u.daily)=="table" and u.daily or {}) do
      if type(record) == "table" then
        local at = positions[record.date]
        local value = count(record.totalTokens) or count(record.tokens)
        if at and value then bins[at],valid = bins[at]+value,valid+1 end
      end
    end
    for _, value in ipairs(bins) do
      total, peak = total+value, math.max(peak,value)
      if value > 0 then active=active+1 end
    end
    local declared = ({today=1,["7d"]=7,["30d"]=30,all=36500})[u.period] or 0
    local cy,cm,cd = date_in_zone(u.collectedAt,offset)
    local same_day = cy and key(cy,cm,cd)==dates[days]
    local ready = type(u.collectedAt)=="string" and #u.collectedAt>0
    local complete = ready and declared>=days and same_day
    local today = ready and same_day and declared>=1 and bins[days] or nil
    if valid==0 and ready and declared==days then total=count(u.totalTokens) or 0; today=nil end
    if not ready then total=nil end
    local average = complete and total/days or nil
    local scale = 2
    if peak > 0 then
      local power = 10^math.floor(math.log(peak,10))
      local ratio = peak/power
      scale = math.max(2,(ratio<=1 and 1 or ratio<=2 and 2 or ratio<=5 and 5 or 10)*power)
    end
    local p = ctx.theme=="light" and
      {bg="#F4F4F5",fg="#202023",muted="#68686D",line="#D8D8DC",button="#E0E0E4",bar="#94949B"} or
      {bg="#232327",fg="#F4F4F5",muted="#A4A4A7",line="#3B3B40",button="#45454B",bar="#99999F"}
    local sx,sy = ctx.width/548,ctx.height/322
    local scene={width=ctx.width,height=ctx.height,background=p.bg,nodes={}}
    local function add(node)
      node.x,node.y=node.x*sx,node.y*sy
      if node.width then node.width=node.width*sx end
      if node.height then node.height=node.height*sy end
      if node.fontSize then node.fontSize=node.fontSize*math.min(sx,sy) end
      if node.radius then node.radius=node.radius*math.min(sx,sy) end
      scene.nodes[#scene.nodes+1]=node
    end
    local function text(id,x,y,w,h,value,size,color,align)
      add({id=id,type="text",x=x,y=y,width=w,height=h,text=tostring(value),fontSize=size,color=color or p.fg,align=align or "left"})
    end
    local function rect(id,x,y,w,h,color,radius)
      add({id=id,type="rect",x=x,y=y,width=w,height=h,color=color,radius=radius or 0})
    end
    text("usage-title",22,14,170,36,"AI 用量",23)
    rect("usage-period-track",208,16,144,32,p.line,9)
    rect("usage-period-active",209+(days==30 and 71 or 0),17,71,30,p.button,8)
    text("usage-period-7",209,20,71,28,"7 天",16,days==7 and p.fg or p.muted,"center")
    text("usage-period-30",280,20,71,28,"30 天",16,days==30 and p.fg or p.muted,"center")
    local badge=ctx.data.demo and "示例数据" or (not ready and "待同步" or (u.freshness=="current" and "已同步" or "缓存"))
    text("usage-status",374,21,151,28,badge,14,p.muted,"right")
    text("usage-total",22,57,295,76,number(total),52)
    text("usage-period",24,130,300,27,"近 "..days.." 天 · "..(complete and "Token" or "已有记录"),16,p.muted)
    rect("usage-metric-rule",316,68,1,76,p.line)
    text("usage-today-label",340,72,48,30,"今日",16,p.muted)
    text("usage-today",391,68,133,34,number(today),23,p.fg,"right")
    text("usage-average-label",340,113,48,30,"日均",16,p.muted)
    text("usage-average",391,109,133,34,number(average),23,p.fg,"right")
    local chart={x=53,y=171,w=471,h=91}
    text("usage-axis-top",8,162,37,24,number(scale),11,p.muted,"right")
    text("usage-axis-middle",8,207,37,24,number(scale/2),11,p.muted,"right")
    text("usage-axis-zero",8,251,37,24,"0",11,p.muted,"right")
    rect("usage-axis",chart.x-4,chart.y,1,chart.h,p.line)
    rect("usage-baseline",chart.x-4,chart.y+chart.h,chart.w+4,1,p.line)
    local values={}
    for i,value in ipairs(bins) do values[i]=value/scale end
    add({id="usage-series",type="bars",x=chart.x,y=chart.y,width=chart.w,height=chart.h,values=values,color=p.bar,radius=2})
    if #bins==days and bins[days]>0 then
      local width=math.floor(chart.w*sx/days)/sx
      local height=math.floor(chart.h*sy*bins[days]/scale)/sy
      rect("usage-current-bar",chart.x+(days-1)*width,chart.y+chart.h-height,width-2/sx,height,p.fg,2)
    end
    if #dates==days then
      text("usage-date-first",chart.x-4,267,91,23,short_date(dates[1]),12,p.muted)
      text("usage-date-middle",chart.x+chart.w/2-45,267,90,23,short_date(dates[math.ceil(days/2)]),12,p.muted,"center")
      text("usage-date-last",chart.x+chart.w-91,267,91,23,short_date(dates[days]),12,p.muted,"right")
    end
    rect("usage-footer-rule",22,294,504,1,p.line)
    text("usage-active-days",22,298,180,22,"活跃 "..active.." 天",13,p.muted)
    local footer=not ready and "在上位机同步用量" or not same_day and "等待今日同步" or not complete and ("已同步 "..declared.." 天范围") or valid==0 and total>0 and "暂无每日明细" or "每日用量"
    text("usage-coverage",204,298,320,22,footer,13,p.muted,"right")
    return scene
  end,
  on_event = function(ctx,event)
    if event.type=="set_period" and (event.days==7 or event.days==30) then return {periodDays=event.days} end
    if event.type=="click" or (event.type=="rotate" and math.abs(event.delta or 0)%2==1) then
      return {periodDays=period(ctx)==30 and 7 or 30}
    end
    return nil
  end
}
'''),
    ("conversations", "对话动态", "显示授权同步的会话标题和摘要；默认不传对话正文。", "ai", "MessagesSquare", "#8AB8FA", 5000,
     ["conversations.summary", "storage.state"], [], '''return {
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
'''),
    ("stocks", "行情观察", "由设备直接请求已配置的行情源；断网展示带时间的缓存。", "finance", "TrendingUp", "#F4CD88", 10000,
     ["stocks.quote", "storage.state"], [], '''return {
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
'''),
    ("system", "设备状态", "显示本机资源、最近 60 秒 CPU 趋势及存储状态。", "utility", "Activity", "#A4A4A7", 1000,
     ["system.info"], [], '''-- Real device samples; the CPU plot always uses a fixed 0..100% scale.
local function valid(n) return type(n)=="number" and n==n and math.abs(n)<1e15 end
local function fmt(n, pattern) return valid(n) and string.format(pattern,n) or "—" end
return {
  render=function(ctx)
    local s=ctx.data.system or {}
    local p=ctx.theme=="light" and {bg="#F1F1F2",fg="#222225",muted="#68686D",line="#CECED2",track="#D1D1D5"}
      or {bg="#232327",fg="#F4F4F5",muted="#A4A4A7",line="#434347",track="#48484C"}
    local scene={width=ctx.width,height=ctx.height,background=p.bg,nodes={}}
    local return_bar=ctx.focused and math.max(.75,ctx.width/1024)*56 or 0
    local sx,sy=ctx.width/548,(ctx.height-return_bar)/360
    local scale=math.min(sx,sy)
    local function add(n)
      n.x,n.y=n.x*sx,n.y*sy
      if n.width then n.width=n.width*sx end
      if n.height then n.height=n.height*sy end
      for _,k in ipairs({"fontSize","radius","strokeWidth"}) do if n[k] then n[k]=n[k]*scale end end
      scene.nodes[#scene.nodes+1]=n
    end
    local function text(id,x,y,w,h,value,size,color,align)
      add({id=id,type="text",x=x,y=y,width=w,height=h,text=value,fontSize=size,color=color or p.fg,align=align or "left"})
    end
    local function line(id,x,y,w,h,color)
      add({id=id,type="line",x=x,y=y,width=w,height=h,color=color or p.line,strokeWidth=1})
    end
    text("heading",23,13,290,41,"设备状态",24)
    text("source",460,20,68,27,ctx.data.demo and "示例数据" or "实时采样",13,p.muted,"right")
    line("top-separator-1",184,55,0,75);line("top-separator-2",364,55,0,75)
    text("cpu-label",24,55,150,26,"CPU",16,p.muted)
    text("cpu-value",24,76,153,49,fmt(s.cpuPercent,"%.0f%%"),37)
    text("cpu-frequency",24,117,155,29,valid(s.cpuFrequencyMhz) and string.format("%.3f GHz",s.cpuFrequencyMhz/1000) or "—",15,p.muted)
    text("ram-label",215,55,142,26,"内存",16,p.muted)
    local used,total=s.memoryUsedMb,s.memoryTotalMb
    local has_memory=valid(used) and valid(total) and total>0
    text("ram-ratio",215,76,142,49,has_memory and string.format("%.0f%%",used/total*100) or "—",37)
    text("ram-value",215,117,145,29,has_memory and string.format("%.0f / %.0f MiB",used,total) or "—",15,p.muted)
    text("temperature-label",395,55,135,26,"温度",16,p.muted)
    text("temperature-value",395,76,135,49,fmt(s.temperatureC,"%.0f°C"),37)
    text("cpu-trend-title",24,149,363,30,"CPU · 最近 60 秒",17)
    text("cpu-range",451,151,77,26,"0 – 100%",13,p.muted,"right")
    local gx,gy,gw,gh=60,184,466,69
    for i,v in ipairs({100,50,0}) do
      local y=gy+(i-1)*gh/2
      text("axis-"..i,20,y-8,34,22,v.."%",11,p.muted,"right")
      line("grid-"..i,gx,y,gw,0)
    end
    line("axis-left",gx,gy,0,gh)
    local points={}
    for _,point in ipairs(s.cpuHistory or {}) do
      if type(point)=="table" and valid(point.ageSeconds) and point.ageSeconds>=0 and point.ageSeconds<=60 and valid(point.percent) then
        points[#points+1]={x=1-point.ageSeconds/60,value=math.max(0,math.min(100,point.percent))}
      end
    end
    table.sort(points,function(a,b) return a.x<b.x end)
    local values,xs={},{}
    for i=math.max(1,#points-59),#points do values[#values+1]=points[i].value;xs[#xs+1]=points[i].x end
    add({id="cpu-series",type="sparkline",x=gx,y=gy,width=gw,height=gh,values=values,xValues=xs,
      rangeMin=0,rangeMax=100,color=p.fg,strokeWidth=1.4})
    text("history-state",gx+7,gy+29,gw-14,26,#values<2 and "正在采集 CPU 状态" or "",13,p.muted)
    text("history-start",gx,259,151,24,"60 秒前",12,p.muted)
    text("history-end",gx+gw-60,259,60,24,"现在",12,p.muted,"right")
    text("available-memory",24,284,286,28,"内存可用  "..(has_memory and string.format("%.0f MiB",math.max(0,total-used)) or "—"),15)
    add({id="memory-track",type="progress",x=26,y=310,width=270,height=8,radius=4,color=p.fg,background=p.track,value=has_memory and math.max(0,math.min(1,(total-used)/total)) or 0})
    line("storage-separator",322,284,0,31)
    local storage=valid(s.dataUsedMiB) and valid(s.dataTotalMiB) and string.format("%.1f / %.1f MiB",s.dataUsedMiB,s.dataTotalMiB) or "—"
    text("storage-value",348,287,185,31,"数据分区  "..storage,13)
    line("footer-line",24,330,504,0)
    local uptime="—"
    if valid(s.uptimeSeconds) then
      local hours=math.floor(s.uptimeSeconds/3600)
      uptime=hours>=24 and string.format("%d 天 %d 小时",math.floor(hours/24),hours%24) or
        hours>0 and string.format("%d 小时 %d 分",hours,math.floor(s.uptimeSeconds/60)%60) or string.format("%d 分钟",math.floor(s.uptimeSeconds/60))
    end
    text("uptime",24,339,290,23,"已运行 "..uptime,13,p.muted)
    text("ip",338,339,190,23,"IP "..(s.ipAddress or "—"),13,p.muted,"right")
    return scene
  end
}'''),
    ("notes", "桌面便签", "储存在设备上的一句话、一件事或一段提醒。", "utility", "StickyNote", "#E9B3CC", 60000,
     [], [
         {"key":"title","label":"标题","type":"string","default":"给今天的自己"},
         {"key":"body","label":"内容","type":"string","default":"保持好奇。\n把想法变成可以触摸的东西。"},
     ], '''return {
  render = function(ctx)
    local scene, add, text, p = canvas(ctx,cut(ctx.settings.title or "桌面便签",24),"保存在设备上")
    add({id="accent",type="rect",x=24,y=96,width=4,height=112,color=p.accent,radius=2})
    text("body",44,95,cut(ctx.settings.body or "",180),23,p.fg,410,142)
    text("footer",24,265,"小事，也值得记住。",12,p.muted,430)
    return scene
  end
}
'''),
]

def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

def main():
    for card_id,name,description,category,icon,accent,refresh,permissions,settings,source in CARDS:
        folder = ROOT / "cards" / card_id
        manifest = dict(schemaVersion=1,id=card_id,name=name,version="1.2.0" if card_id=="system" else "1.1.0" if card_id=="ai-usage" else "1.0.0",
                        description=description,author="DSC",category=category,
                        icon=icon,accent=accent,entry="card.lua",refreshMs=refresh,
                        permissions=permissions,settings=settings)
        write_json(folder / "manifest.json", manifest)
        (folder / "card.lua").write_text(source+"\n" if card_id in ("ai-usage","system") else HELPERS + source, encoding="utf-8")
    empty = dict(schemaVersion=1,receivedAt=None,demo=False,
        usage=dict(source="未配置",scope="unconfigured",collectedAt=None,sourceLastEventAt=None,
                   freshness="unconfigured",period="today",timeZone="Asia/Shanghai",requests=0,
                   inputTokens=0,outputTokens=0,cacheReadTokens=0,cacheWriteTokens=0,
                   totalTokens=0,costUsd=None,estimatedCost=False,models=[],daily=[],warnings=[]),
        conversations=[],stocks=[],
        audio=dict(available=False,rms=0,peak=0,bands=[],updatedAt=None,source="unavailable"),
        system=dict(cpuPercent=None,memoryUsedMb=None,memoryTotalMb=None,temperatureC=None,
                    uptimeSeconds=None,ipAddress=None))
    write_json(ROOT / "protocol" / "empty-snapshot.json", empty)
    demo = copy.deepcopy(empty)
    at = "2026-12-01T09:30:00+08:00"
    demo.update(receivedAt=at,demo=True)
    demo["usage"].update(source="演示数据（非账户用量）",scope="demo",collectedAt=at,
        sourceLastEventAt=at,freshness="cached",requests=42,inputTokens=86400,
        outputTokens=18360,cacheReadTokens=210000,cacheWriteTokens=12000,
        totalTokens=326760,costUsd="1.28",estimatedCost=True,
        models=[dict(model="example-model",requests=42,totalTokens=326760,costUsd="1.28")],
        daily=[dict(date="2026-11-"+str(25+i),requests=8+i*3,totalTokens=40000+i*21000,costUsd=None) for i in range(6)],
        warnings=["示例数据，仅用于界面预览。"])
    demo["conversations"]=[dict(id="demo-1",app="演示",title="为桌面做一张属于自己的卡片",updatedAt=at,model="example-model"),
                            dict(id="demo-2",app="演示",title="整理今天的灵感",updatedAt=at)]
    demo["stocks"]=[dict(symbol="DEMO",name="演示行情",currency="USD",price=123.45,changePercent=1.2,
                         history=[120,121,120.8,122,121.4,122.8,123.45],updatedAt=at,freshness="cached")]
    demo["audio"]=dict(available=True,rms=0.3,peak=0.64,bands=[0.1,0.2,0.4,0.6,0.44,0.36,0.25,0.28,0.43,0.34,0.2,0.13,0.1,0.09,0.06,0.03],updatedAt=at,source="演示波形（非麦克风）")
    demo["system"].update(cpuPercent=24,memoryUsedMb=36,memoryTotalMb=128,temperatureC=42,
                          uptimeSeconds=7200,ipAddress="192.0.2.113")
    write_json(ROOT / "protocol" / "demo-snapshot.json", demo)
    print(f"Generated {len(CARDS)} standalone card packages and two explicit data fixtures.")

if __name__ == "__main__":
    main()
