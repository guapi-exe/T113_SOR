-- BEGIN shared detail navigation (tools/sync_detail_navigation.py)
local nav_themes = {
    dark={rail="#141416",edge="#2C2C2F",selected="#323235",line="#38383F",fg="#FAFAFB",muted="#ADADB5",focus="#E4E4E8"},
    light={rail="#E8E8EB",edge="#D3D3D7",selected="#D1D1D6",line="#D4D5D8",fg="#141518",muted="#56585F",focus="#25252A"}
}
local function detail_back(d,theme,id,navigation)
    local p=nav_themes[theme] or nav_themes.dark
    d.box(id.."-fill",20,14,92,40,p.rail,11)
    d.text(id.."-label",20,22.5,92,25,"‹ 返回",16,p.muted,"center")
    d.action(id,18,12,96,44,"返回",nil,navigation)
end
local function detail_tabs(d,theme,items,section,prefix,marker)
    local p=nav_themes[theme] or nav_themes.dark
    local x,y,gap=28,714,5
    local width=1024-2*x
    local w=(width-(#items-1)*gap)/#items
    d.box("tabs-rule",x,704,width,1,p.line,0)
    d.box("usage-section-rail-edge",x,y,width,44,p.edge,13)
    d.box("usage-section-rail",x+1,y+1,width-2,42,p.rail,12)
    local selected=1
    for i,item in ipairs(items) do if item[1]==section then selected=i end end
    d.box(marker,x+(selected-1)*(w+gap)+4,y+4,w-8,36,p.selected,10,"selection")
    for i,item in ipairs(items) do
        local left=x+(i-1)*(w+gap)
        local id=prefix..item[1]
        d.text(id.."-label",left+2,y+10.5,w-4,25,item[2],16,i==selected and p.fg or p.muted,"center")
        d.action(id,left,y,w,44,item[2]).tabSelected=i==selected
    end
end
-- Portrait lays out the same controls in a 1024 x 1360 design space. Transforms
-- operate on both nodes and actions; a touched row and its focus never diverge.
local function portrait_page(draw,arrange)
    return function(ctx)
        local w,h=ctx.width,ctx.height
        if w>=h or ctx.surface=="preview" or (ctx.surface==nil and not ctx.focused) then return draw(ctx) end
        ctx.width,ctx.height=1024,768
        local scene=draw(ctx)
        ctx.width,ctx.height=w,h
        local unit=math.min(w/1024,h/1360)
        local left,top=(w-unit*1024)/2,(h-unit*1360)/2
        local function place(n)
            local x,y=n.x,n.y
            local dx,dy,k
            if y<64 then dx,dy,k=0,18,1
            elseif y>=700 then dx,dy,k=0,576,1 end
            if arrange then
                local a,b,c=arrange(ctx,n,x,y)
                if a~=nil then dx,dy,k=a,b,c end
            end
            if dx==nil then dx,dy,k=0,260,1 end
            k=k or 1
            n.x,n.y=left+(dx+x*k)*unit,top+(dy+y*k)*unit
            n.width,n.height=n.width*k*unit,n.height*k*unit
            for _,key in ipairs({"fontSize","radius","focusInset","strokeWidth","knobRadius","cellGap"}) do
                if n[key] then n[key]=n[key]*k*unit end
            end
        end
        for _,n in ipairs(scene.nodes) do place(n) end
        for _,a in ipairs(scene.actions or {}) do place(a) end
        scene.width,scene.height=w,h
        return scene
    end
end
-- END shared detail navigation
-- Each card is independently installable; drawing and hit testing use one logical canvas.
local light={bg="#F6F6F5",panel="#FFFFFF",rail="#EBEBEA",select="#DADAD9",line="#CFCFCD",fg="#202020",muted="#626260",blue="#235EA9",green="#126F58",amber="#89580D",purple="#7041AA",cyan="#16687C",grid="#E6E7E8"}
local dark={bg="#19191B",panel="#232325",rail="#202023",select="#38383B",line="#424245",fg="#F3F3F2",muted="#ACACAD",blue="#82B7FF",green="#67D5B4",amber="#F0BE70",purple="#C2A2FF",cyan="#7AC9DF",grid="#37383C"}
local function canvas(ctx)
    local small=ctx.surface=="preview" or (ctx.surface==nil and not ctx.focused)
    local tall=not small and ctx.width<ctx.height
    local sx,sy=ctx.width/(small and 471 or 1024),ctx.height/(small and 245 or tall and 1360 or 768)
    local scale=math.min(sx,sy)
    if small or tall then sx,sy=scale,scale end
    local p=ctx.theme=="light" and light or dark
    local scene={width=ctx.width,height=ctx.height,background=small and p.panel or p.bg,nodes={},actions={}}
    local mode=DSC and DSC.density and DSC.density(ctx) or (ctx.settings or {}).dscDensity or "detailed"
    local d={p=p,scene=scene,small=small,w=ctx.width/sx,h=ctx.height/sy,low=mode=='compact',high=mode=='detailed'}
    function d.node(n)
        n.x,n.y,n.width,n.height=n.x*sx,(n.y+(d.footer or 0))*sy,n.width*sx,n.height*sy
        for _,key in ipairs({"fontSize","radius","focusInset","strokeWidth"}) do if n[key] then n[key]=n[key]*scale end end
        scene.nodes[#scene.nodes+1]=n
    end
    function d.text(id,x,y,w,h,value,size,color,align)
        d.node({id=id,type="text",x=x,y=y,width=w,height=h,text=tostring(value or "—"),fontSize=size,color=color or p.fg,align=align or "left"})
    end
    function d.box(id,x,y,w,h,color,r,motion)
        d.node({id=id,type="rect",x=x,y=y,width=w,height=h,color=color,radius=r or 0,motion=motion})
    end
    function d.icon(id,x,y,size,name,color)
        local side=size*scale
        d.node({id=id,type="icon",x=x+(size-side/sx)/2,y=y+(size-side/sy)/2,width=side/sx,height=side/sy,icon=name,color=color or p.fg})
    end
    local focus
    function d.action(id,x,y,w,h,label,command,nav)
        y=y+(d.footer or 0)
        if not small and ctx.focused and ctx.actionFocus==#scene.actions then focus={x=x,y=y,w=w,h=h} end
        scene.actions[#scene.actions+1]={id=id,x=x*sx,y=y*sy,width=w*sx,height=h*sy,label=label,clock=command,navigation=nav}
        return scene.actions[#scene.actions]
    end
    function d.header(title,sub,editor)
        local navigation
        if not editor then navigation="home" end
        detail_back(d,ctx.theme,"back",navigation)
        d.text("title",133,15,145,40,title,27)
        if sub then d.text("subtitle",297,23,220,25,sub,16,p.muted) end
    end
    function d.finish()
        if not small then
            d.footer=0
            local a=focus or {x=18,y=12,w=96,h=44}
            d.node({id="encoder-focus",type="rect",x=a.x+3,y=a.y+3,width=a.w-6,height=a.h-6,color=p.green,radius=43,opacity=focus and .16 or 0,motion="action-focus",focusInset=3})
        end
        return scene
    end
    return d
end
local function trim(text,limit)
    local n=0
    text=tostring(text or "")
    for i,c in utf8.codes(text) do
        n=n+(c<128 and .62 or 1)
        if n>limit-.9 then return text:sub(1,i-1).."…" end
    end
    return text
end
local function time(ms)
    local t=math.floor((ms or 0)/1000)
    return string.format("%d:%02d",math.floor(t/60),t%60)
end
local function render(ctx)
    local d=canvas(ctx)
    local m=ctx.music or {}
    local p=d.p
    local remote,online=m.remote,m.online
    local active=m.title and m.title~=""
    local song=active and m.title or remote and (m.connected and "等待播放" or "等待电脑连接") or online and "在线音乐" or "本机音乐"
    local artist=m.artist and m.artist~="" and m.artist or (remote and "电脑播放" or online and "Audius" or active and "本地曲库" or "TF 卡 · Music")
    local source=remote and (d.high and m.source and m.source~="" and ("电脑 · "..trim(m.source,8)) or "电脑") or online and "在线 · Audius" or "本机"
    local page=m.page or 0
    local disconnected=remote and not m.connected
    local message=m.message and m.message~="" and m.message or disconnected and active and "电脑已断开连接"
    local knownPos=type(m.positionMs)=="number" and m.positionMs>=0
    local dur,pos=math.max(0,m.durationMs or 0),knownPos and m.positionMs or 0
    if dur>0 then pos=math.min(dur,pos) end
    local lines=m.lines or {}
    local cue=lines[m.line or 0]
    local lyric=cue and cue.text~="" and cue.text
    local state=disconnected and "离线" or m.searching and "获取曲目中" or m.buffering and "正在缓冲" or m.playing and "正在播放" or active and online and knownPos and pos==0 and "待播放" or active and "已暂停" or "未播放"
    local rate=active and (m.kbps or 0)>0 and ((m.approximate and "≈" or "")..string.format("%.0f kbps",m.kbps)) or ""
    if d.high and rate~="" and not disconnected and (not d.small or not DSC or DSC.field(ctx,4)) then state=rate.."   ·   "..state end
    -- The latest peaks face the play button. Keep meter nodes non-interactive.
    local function waves(cx,cy,gap,width,overlay)
        local rows=m.levels
        if d.low or not (m.playing and rows and rows[1] and rows[2]) then return end
        local n=width<90 and 12 or 24
        for c=1,2 do
            local left=c==1
            local x=left and cx-gap-width or cx+gap
            local label=left and "L" or "R"
            local color=left and (overlay and "#8BE3BE" or p.green) or ((overlay or ctx.theme~="light") and "#87B8F4" or "#386C9F")
            local values={}
            for i=1,n do
                local value=rows[c][i] or 0
                values[left and n-i+1 or i]=math.max(.055,value/255)
            end
            d.node({id="level-"..label,type="bars",centered=true,x=x,y=cy-19,width=width,height=38,values=values,color=color,radius=2})
            d.text("side-"..label,left and x-24 or x+width+3,cy-14,21,28,label,14,overlay and "#FFFFFF" or p.muted,"center")
        end
    end
    local function progress(x,y,w,h)
        d.box("track",x,y,w,h,p.line,h/2)
        local fill=dur>0 and math.max(0,math.min(1,pos/dur))*w or 0
        if dur>0 and fill>1 then d.box("played",x,y,fill,h,p.green,h/2) end
        if not d.small and m.seek and dur>0 then
            if knownPos then d.box("knob",x+fill-7,y+h/2-7,14,14,p.fg,7) end
            d.action("seek",x,y-20,w,45,"调整进度")
        end
    end
    -- Static sleeve, crisp even when reduced to a grid tile.
    local function record(x,y,a,sleeve)
        if (m.artRevision or 0)>0 then
            -- All grooves are behind the art, with no texture copies or timers.
            if sleeve then
                local cx,cy=x+a*.70,y+a*.50
                d.box("record-rim",cx-a*.46,cy-a*.46,a*.92,a*.92,"#47494D",a*.46)
                for i=0,3 do
                    local r=a*(.455-i*.046)
                    d.box("record-groove-"..i,cx-r,cy-r,2*r,2*r,"#292B2F",r)
                    r=r-a*.007
                    d.box("record-band-"..i,cx-r,cy-r,2*r,2*r,"#141719",r)
                end
            end
            d.node({id="music-cover",type="rect",x=x,y=y,width=a,height=a,color=p.rail,radius=a*.061,revision=m.artRevision})
            return
        end
        local light=ctx.theme=="light"
        local function ring(id,size,color)
            d.box("vinyl-"..id,x+(a-size)/2,y+(a-size)/2,size,size,color,size/2)
        end
        ring("edge",a,light and "#393E41" or "#44494A")
        ring("wax",a*.978,"#141719")
        for i=1,5 do
            ring("outer"..i,a*(.95-i*.08),"#2B3032")
            ring("inner"..i,a*(.937-i*.08),"#191C1F")
        end
        ring("paper",a*.415,"#91C7B2")
        d.icon("vinyl-logo",x+a*.401,y+a*.397,a*.20,"music","#183C32")
    end
    if d.small then
        local w,h=d.w,d.h
        local stack=h>=420
        local showArtist=not d.low and (not DSC or DSC.field(ctx,1))
        local hasTime=active and dur>0 and knownPos and not disconnected and not d.low and (not DSC or DSC.field(ctx,3))
        local bottom=h-(hasTime and (d.high and 58 or 38) or 18)
        local side=stack and math.min(350,bottom-207) or math.min(167,bottom-60,w*.29)
        local tx=stack and 20 or 38+side*1.16
        local tw=w-tx-20
        local top=stack and 65+side or 48
        local align=stack and "center" or "left"
        local station=online and m.station and ({"本屏收藏","日落慢拍","夜行列车","海风假日"})[m.station+1]
        local hint=not active and (remote and "在电脑上播放音乐" or online and (m.searching and "正在连接 Audius" or m.station==0 and "还没有收藏的歌曲" or "暂无曲目") or "打开曲库或连接电脑")
        local line=message or d.high and ((not DSC or DSC.field(ctx,2)) and lyric or hint or station or (dur==0 or not knownPos) and "等待播放进度")
        local y=(top+bottom-(showArtist and 76 or 42)-(line and 36 or 0))/2
        d.icon("note",20,18,21,"music",p.fg)
        d.text("caption",48,12,65,32,"音乐",20)
        local origin=remote and "电脑" or online and "在线" or "本机"
        d.text("playing",118,14,w-138,28,origin.."   ·   "..state,16,disconnected and p.amber or m.playing and p.green or p.muted,"right")
        record(stack and (w-side)/2 or 20,stack and 55 or (48+bottom-side)/2,side,not stack)
        d.text("song",tx,y,tw,42,trim(song,tw/29),28,p.fg,align)
        if showArtist then d.text("artist",tx,y+43,tw,30,trim(artist,tw/19),18,p.muted,align) end
        if line then d.text("lyric",tx,y+(showArtist and 77 or 44),tw,32,trim(line,tw/20),19,message and p.amber or p.fg,align) end
        if hasTime then
            progress(20,bottom+9,w-40,5)
            if d.high then
                d.text("elapsed",20,bottom+19,130,28,time(pos),16,p.muted)
                d.text("duration",w-150,bottom+19,130,28,time(dur),16,p.muted,"right")
            end
        end
        return d.finish()
    end
    local tall=ctx.width<ctx.height
    local function button(id,x,by,bw,label,icon)
        d.box(id.."-button",x,by,bw,46,p.select,13)
        if icon then d.icon(id.."-mark",x+14,by+12,22,icon,p.fg) end
        d.text(id.."-name",x+(icon and 30 or 0),by+10,bw-(icon and 30 or 0),29,label,17,p.fg,"center")
        d.action(id,x,by,bw,46,label)
    end
    -- Online is a dedicated radio desk. Keep the banner, actions and scrub
    -- surface stable when a station changes, even before its reply arrives.
    if online and m.station~=nil then
        local station=m.station
        local names={"本屏收藏","日落慢拍","夜行列车","海风假日"}
        local tags={"MY MUSIC","LO-FI","SYNTHWAVE","BOSSA NOVA"}
        local n=m.count or 0
        local waiting=m.searching
        local white="#FFFFFF"
        local quiet="#E7E6F1"
        local ink="#191C2E"
        local by=tall and 104 or 75
        local function pill(id,x,y,width,label,icon)
            d.box(id.."-pad",x,y,width,48,white,24)
            d.icon(id.."-icon",x+18,y+13,22,icon,ink)
            d.text(id.."-label",x+43,y+10,width-54,30,label,18,ink,"center")
            d.action(id,x,y,width,48,label)
        end
        d.header("音乐",nil,false)
        d.text("status",296,19,537,34,trim(message or (waiting and "正在获取曲目" or d.low and state or "Audius   ·   "..state),28),17,message and p.amber or m.playing and p.green or p.muted,"right")
        local mode=({"顺序播放","列表循环","单曲循环"})[(m.loop or 0)+1]
        button("repeat",855,11,141,mode,m.loop==2 and "repeat-1" or m.loop==1 and "repeat" or "list")
        d.node({id="music-cover",type="rect",x=28,y=by,width=968,height=266,color=ink,radius=21,revision=m.bannerRevision or 0})
        d.icon("radio-logo",64,by+27,21,"disc-3",quiet)
        d.text("radio-tag",94,by+24,370,28,d.high and (station==0 and "MY MUSIC" or names[station+1].."    /    "..tags[station+1]) or names[station+1],16,quiet)
        local title=active and song or waiting and names[station+1] or station==0 and "本屏收藏" or "暂时没有曲目"
        local titleSize=utf8.len(title)>13 and 30 or 38
        d.text("song",62,by+65,435,58,trim(title,429/titleSize),titleSize,white)
        d.text("artist",65,by+124,419,34,active and trim(artist,20) or waiting and "正在连接 Audius…" or station==0 and "选择电台，收藏喜欢的歌" or "请重试或选择其他电台",19,quiet)
        if active then
            pill("toggle",63,by+187,124,m.buffering and "取消" or m.playing and "暂停" or "播放",m.playing and "pause" or "play")
            for i,item in ipairs({{"previous","上一首","skip-back",m.previous},{"next","下一首","skip-forward",m.next}}) do
                local x=146+i*57
                d.icon(item[1].."-icon",x+11,by+198,26,item[3],item[4] and white or "#888898")
                if item[4] then d.action(item[1],x,by+187,48,48,item[2]) end
            end
            if not d.low and m.playing and m.levels then
                d.node({id="levels-back",type="rect",x=587,y=by+183,width=374,height=56,color="#090B19",opacity=.70,radius=19})
                waves(774,by+211,8,144,true)
            end
            local id=station==0 and "unfavorite" or "radio-save"
            local label=station==0 and "移除收藏" or m.saved and "取消收藏" or "加入收藏"
            d.node({id="save-pad",type="rect",x=329,y=by+187,width=119,height=48,color="#090B19",opacity=.56,radius=24})
            d.text("save-text",329,by+197,119,30,label,17,white,"center")
            d.action(id,329,by+187,119,48,label)
        elseif not waiting then
            if station==0 then pill("radio-start",63,by+187,157,"发现音乐","music")
            else pill("radio-retry",63,by+187,119,"重试","refresh-cw") end
        end
        local line=by+(tall and 313 or 296)
        progress(98,line,828,5)
        d.text("elapsed",28,line-11,65,30,active and knownPos and time(pos) or "—",16,p.muted)
        d.text("duration",930,line-11,66,30,dur>0 and time(dur) or "—",16,p.muted,"right")
        local ty=line+(tall and 51 or 31)
        local tabs={28,193,327,461}
        local lens={154,123,123,123}
        d.box("radio-active",tabs[station+1],ty,lens[station+1],47,p.select,24,"selection")
        for i,name in ipairs(names) do
            local id="radio-"..(i-1)
            d.text(id.."-label",tabs[i],ty+10,lens[i],29,i==1 and name.."  "..(m.favorites or 0) or name,18,station+1==i and p.fg or p.muted,"center")
            d.action(id,tabs[i],ty,lens[i],47,name)
        end
        if n>6 then
            if page>0 then button("earlier",720,ty,99,"上一页") end
            d.text("page",820,ty+10,75,29,(page+1).." / "..math.ceil(n/6),16,p.muted,"center")
            if (page+1)*6<n then button("later",897,ty,99,"下一页") end
        elseif n>0 then d.text("number",806,ty+10,180,29,n.." 首",17,p.muted,"right") end
        local start=ty+(tall and 70 or 59)
        local rowh=tall and 115 or 77
        local columns=(tall or n<=3) and 1 or 2
        local width=columns==1 and 968 or 472
        if n==0 then
            local cy=start+(tall and 286 or 61)
            d.icon("empty-icon",490,cy,44,"music",p.muted)
            d.text("hint",55,cy+63,914,40,waiting and "正在加载曲目…" or station==0 and "点上方电台选歌，或在「电脑」页收藏歌曲" or "点「重试」重新获取电台曲目",19,p.muted,"center")
        end
        for i,file in ipairs(m.tracks or {}) do
            local idx=page*6+i-1
            local id="song-"..idx
            local x=28+((i-1)%columns)*496
            local y=start+math.floor((i-1)/columns)*rowh
            local selected=idx==m.selected
            local part=file:find(" · ",1,true)
            local name=part and file:sub(1,part-1) or file
            local author=part and file:sub(part+4) or "Audius"
            local sw=width-(d.high and 152 or 82)
            local cy=y+rowh/2-3
            if selected then d.box(id.."-bg",x,y,width,rowh-6,ctx.theme=="light" and "#E0F0E9" or "#21332D",14) end
            if selected then d.icon(id.."-icon",x+18,cy-12,24,"disc-3",p.green)
            else d.text(id.."-number",x+10,cy-12,40,25,string.format("%02d",idx+1),16,p.muted,"center") end
            d.text(id.."-title",x+58,cy-(d.low and 15 or 27),sw,31,trim(name,sw/20),20,selected and p.green or p.fg)
            if not d.low then d.text(id.."-artist",x+58,cy+4,sw,25,trim(author,sw/16),16,p.muted) end
            local ms=m.lengths and m.lengths[i] or 0
            if d.high and ms>0 then d.text(id.."-time",x+width-90,cy-14,70,30,time(ms),16,p.muted,"right") end
            d.action(id,x,y,width,rowh-6,trim(file,19))
        end
        d.footer=tall and 592 or 0
        detail_tabs(d,ctx.theme,{{"local","本机"},{"online","在线"},{"computer","电脑"}},"online","","music-tab")
        return d.finish()
    end
    local lyrics=active and #lines>0 and not m.queue and (not remote or dur>0)
    local large=lyrics and m.large
    -- One fixed transport rail for the cover, queue and large lyrics.
    local rail=tall and 1138 or 546
    local right=(tall or large) and 28 or 454
    local rw=996-right
    local top=tall and not large and 530 or 78
    local rh=rail-top-24
    d.header("音乐",nil,false)
    local status=message or d.low and state or source.."  ·  "..state
    d.text("status",288,23,lyrics and 548 or 704,32,trim(status,lyrics and 31 or 39),17,(message or disconnected) and p.amber or m.playing and p.green or p.muted,"right")
    if lyrics then button("large",857,11,139,large and "封面与歌词" or "大字歌词") end
    if not lyrics then
        d.box("verses",right,top,rw,rh,p.panel,22)
    end
    local function control(id,label,x,cy,s,icon,enabled,main)
        if main then d.box("play-button",x-s/2,cy-s/2,s,s,enabled and p.fg or p.line,s/2) end
        d.icon(id.."-icon",x-16,cy-16,32,icon,not enabled and p.muted or main and p.panel or p.fg)
        local hit=main and s+16 or s
        if enabled then d.action(id,x-hit/2,cy-hit/2,hit,hit,label) end
    end
    local function keys(x,y,gap)
        control("toggle",m.playing and "暂停" or "播放",x,y,76,m.playing and "pause" or "play",m.toggle,true)
        control("previous","上一首",x-gap,y,65,"skip-back",m.previous)
        control("next","下一首",x+gap,y,65,"skip-forward",m.next)
    end
    local controls=rail+84
    local mode=({"顺序播放","列表循环","单曲循环"})[(m.loop or 0)+1]
    local modeIcon=m.loop==2 and "repeat-1" or m.loop==1 and "repeat" or "list"
    if large then
        record(36,controls-31,62)
        local textWidth=not d.low and m.levels and 140 or 212
        d.text("song",114,controls-31,textWidth,33,trim(song,textWidth/21),21)
        d.text("artist",114,controls+3,textWidth,28,trim(artist,textWidth/16),16,p.muted)
    else
        local a=tall and 318 or 312
        local left=tall and (1024-a)/2 or 48
        local py=tall and 92 or 87
        local sleeve=not tall and (m.artRevision or 0)>0
        record(left+(not tall and not sleeve and 24 or 0),py,a,sleeve)
        local tx,tw=tall and 67 or left,tall and 890 or 362
        local align=tall and "center" or "left"
        d.text("song",tx,py+a+18,tw,49,trim(song,tw/30),29,p.fg,align)
        d.text("artist",tx,py+a+67,tw,32,trim(artist,tw/19),18,p.muted,align)
    end
    progress(104,rail,816,5)
    d.text("elapsed",28,rail-12,70,31,active and knownPos and dur>0 and time(pos) or "—",17,p.muted)
    d.text("duration",926,rail-12,70,31,dur>0 and time(dur) or "—",17,p.muted,"right")
    keys(512,controls,108)
    waves(512,controls,156,large and 72 or 144,false)
    if remote and m.canSave then
        button("favorite",842,controls-23,154,m.saved and "取消收藏" or "收藏到本屏")
    elseif not remote and (m.count or 0)>0 then
        if not large then button("repeat",28,controls-23,145,mode,modeIcon) end
        button("library",850,controls-23,146,m.queue and "返回播放" or "曲库",m.queue and "music" or "library")
    end
    local x=right+27
    if not lyrics then
        local title=m.queue and (online and "本屏收藏" or "曲库") or active and "歌词" or remote and "电脑音乐" or "本机音乐"
        d.text("section",x,top+17,rw-219,35,title,21)
        if m.queue then
            local count=m.count or 0
            local number=count>0 and (m.selected or 0)+1 or 0
            d.text("counter",right+rw-210,top+19,182,30,number.." / "..count..(m.limited and "+" or ""),17,p.muted,"right")
        end
    end
    if m.queue then
        local height=(rh-133)/6
        for i,file in ipairs(m.tracks or {}) do
            local idx=page*6+i-1
            local ty=top+60+(i-1)*height
            local id="song-"..idx
            if idx==m.selected then d.box(id.."-bg",right+17,ty,rw-34,height-4,p.select,12) end
            if idx==m.selected then d.icon(id.."-disc",x+7,ty+height/2-13,22,"disc-3",p.green)
            else d.text(id.."-n",x+5,ty+height/2-16,50,27,string.format("%02d",idx+1),16,p.muted) end
            d.text(id.."-title",x+55,ty+height/2-20,rw-128,35,trim(online and file or file:sub(1,file:sub(-5,-5)=="." and -6 or -5),(rw-128)/20),19,idx==m.selected and p.green or p.fg)
            d.action(id,right+17,ty,rw-34,height-4,trim(file,19))
        end
        local by=top+rh-61
        if page>0 then button("earlier",x,by,98,"上一页") end
        if (page+1)*6<(m.count or 0) then button("later",right+rw-125,by,98,"下一页") end
        if online then
            if active and math.floor((m.selected or 0)/6)==page then button("unfavorite",right+rw/2-69,by,138,"移除当前歌曲") end
        else button("scan",right+rw/2-65,by,130,"重新扫描","refresh-cw") end
    elseif not active then
        d.icon("empty-icon",right+rw/2-34,top+rh/2-108,68,remote and "monitor" or "music",p.muted)
        local hint=remote and (m.connected and "在电脑上播放一首歌" or "打开电脑上的 DSC 并连接屏幕") or online and "还没有收藏的歌曲" or "将歌曲放进 TF 卡的 Music 文件夹"
        d.text("empty-hint",x,top+rh/2-4,rw-54,42,hint,22,p.fg,"center")
        if d.high then d.text("empty-sub",x,top+rh/2+46,rw-54,38,remote and "支持接入系统媒体控制的播放器" or online and "电脑播放 Audius 歌曲后，在「电脑」页收藏" or "MP3、FLAC、WAV  ·  同名 LRC 歌词",17,p.muted,"center") end
        if not remote and not online then button("scan",right+rw/2-77,top+rh/2+105,154,"扫描歌曲","refresh-cw") end
    else
        if remote and dur==0 then
            d.text("no-position",x,top+rh/2-26,rw-54,45,"播放器未提供播放进度",22,p.muted,"center")
        elseif #lines==0 then
            d.text("no-lyrics",x,top+rh/2-48,rw-54,42,"暂无同步歌词",25,p.fg,"center")
            if not d.low then d.text("lyrics-hint",x,top+rh/2+3,rw-54,34,remote and "可按歌曲名和歌手查询 LRCLIB" or "把同名 .lrc 文件放在歌曲旁边",17,p.muted,"center") end
            if remote and m.connected and m.artist and m.artist~="" then
                button("lyrics",right+rw/2-85,top+rh/2+72,170,"在线匹配歌词","refresh-cw")
            end
        else
            local offset=tall and (large and 111 or 24) or 0
            local step=(rh-offset*2)/5
            local lastCue=-1
            for i,row in ipairs(lines) do
                local current=i==m.line
                local slot=i-(m.line or 0)
                if slot>=-2 and slot<=2 then
                    local cy=top+offset+step*(slot+2.5)
                    local id="word-"..i
                    local size=large and (current and 40 or 27) or (current and 30 or 22)
                    local label=row.text~="" and row.text or "···"
                    local width=rw-70
                    local wrap=trim(label,width/size)~=label and not row.translation
                    if wrap then size=math.min(size,large and 28 or 22) end
                    local height=wrap and 70 or large and 53 or 41
                    local align=(large or tall) and "center" or "left"
                    local tone=current and p.fg or math.abs(slot)==1 and p.muted or (ctx.theme=="light" and "#747579" or "#898A90")
                    d.text(id,x+8,cy-height/2-(row.translation and (large and 15 or 12) or 0),width,height,trim(label,width/size*(wrap and 1.85 or 1)),size,tone,align)
                    if row.translation then d.text(id.."-tr",x+8,cy+(large and 11 or 9),width,large and 29 or 28,trim(row.translation,width/(large and 23 or 17)),large and 20 or 16,current and p.green or tone,align) end
                    if m.seek and row.ms<dur and row.ms~=lastCue then lastCue=row.ms;d.action("cue-"..row.ms,x,cy-step/2,rw-54,step-1,trim(label,16)) end
                end
            end
        end
    end
    d.footer=tall and 592 or 0
    detail_tabs(d,ctx.theme,{{"local","本机"},{"online","在线"},{"computer","电脑"}},remote and "computer" or online and "online" or "local","","music-tab")
    return d.finish()
end
local entry={render=render}
if DSC then return DSC.bind("music",entry) end
return entry
