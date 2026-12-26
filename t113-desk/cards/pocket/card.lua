-- Only the native library can start a game. This is a read-only summary.
local function render(ctx)
    local w,h=ctx.width,ctx.height
    local sy=h/300
    local sx=w/548
    local scale=math.min(sx,sy)
    local s=ctx.state or {}
    local last=type(s.title)=="string" and s.title~=""
    local resume=last and s.resume==true
    local nodes={}
    local function add(id,kind,x,y,width,height,color,txt,size,radius,icon)
        nodes[#nodes+1]={id=id,type=kind,x=x*sx,y=y*sy,width=width*sx,height=height*sy,
            color=color,text=txt,fontSize=size and size*scale,radius=radius and radius*scale,icon=icon}
    end
    local hero=last and s.title or "游戏库"
    local platform=last and s.system or "DSC Pocket"
    local played=tonumber(s.seconds) or 0
    local detail=last and (played<60 and "游玩不足 1 分钟" or "已游玩 "..math.floor(played/60).." 分钟") or "在本机开始游戏"
    local wide=w>h*2.65
    local large=wide and 44 or 37
    add("pocket-banner","rect",0,0,548,300,"#151931",nil,nil,19)
    add("pocket-pad","icon",335,65,151,151,"#424D79",nil,nil,nil,"gamepad-2")
    add("kicker","text",31,29,222,38,"#D7DCEF",platform,wide and 23 or 19)
    add("title","text",29,73,260,64,"#FFFFFF",hero,large)
    add("duration","text",31,144,248,36,"#DFE4F4",detail,wide and 22 or 18)
    add("pill","rect",28,210,166,58,"#FBFBFD",nil,nil,29)
    add("play","icon",43,227,24,24,"#171920",nil,nil,nil,resume and "play" or "library")
    add("go","text",77,224,112,39,"#161922",resume and "继续游戏" or "打开游戏库",wide and 22 or 19)
    return {width=w,height=h,background=ctx.theme=="light" and "#FFFFFF" or "#222225",nodes=nodes}
end
return {render=render}
