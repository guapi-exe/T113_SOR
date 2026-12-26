-- Run with Lua 5.4 from the t113-desk directory.
local clock=assert(loadfile("cards/clock/card.lua"))()
local system=assert(loadfile("cards/system/card.lua"))()
local printers=assert(loadfile("cards/printers/card.lua"))()
local rendered=0
local function context()
    return {width=1024,height=768,theme="dark",surface="detail",focused=true,actionFocus=0,
        settings={showSeconds=false},state={},now="2026-12-06T20:45:20+09:00",timeZone="Asia/Tokyo",
        data={system={}},clock={revision=9,clockValid=true,now="2026-12-06T20:45:20+09:00",timeZone="Asia/Tokyo",soundAvailable=true,
            timer={state="idle",remainingMs=0,durationSeconds=0},stopwatch={state="idle",elapsedMs=0,laps={}},alarms={},ringing={}}}
end
local function render(card,ctx)
    local scene=assert(card.render(ctx));rendered=rendered+1
    assert(#scene.nodes<=256 and #scene.actions<=32)
    local seen,nodes,motion={},{},0
    for _,n in ipairs(scene.nodes) do
        assert(not nodes[n.id],"duplicate node "..n.id);nodes[n.id]=n
        if n.motion then motion=motion+1 end
        assert(n.x>=0 and n.y>=0 and n.x+n.width<=ctx.width+.01 and n.y+n.height<=ctx.height+.01,"out-of-canvas "..n.id)
    end
    assert(motion<=12)
    for i,a in ipairs(scene.actions) do
        assert(not seen[a.id],"duplicate action "..a.id);seen[a.id]=a
        assert(a.x>=0 and a.y>=0 and a.x+a.width<=ctx.width+.01 and a.y+a.height<=ctx.height+.01)
        if ctx.surface=="detail" then assert(a.width>=44 and a.height>=44,a.id.." touch area") end
        for j=1,i-1 do local b=scene.actions[j]
            assert(a.x+a.width<=b.x or b.x+b.width<=a.x or a.y+a.height<=b.y or b.y+b.height<=a.y,"overlap "..a.id.."/"..b.id)
        end
    end
    return seen,nodes
end
local function click(card,ctx,id)
    local actions=render(card,ctx);assert(actions[id],"missing "..id)
    local result=card.on_event(ctx,{type="action",id=id})
    if result then ctx.state=result end
    return actions[id].clock
end
local function flow(theme)
    local c=context();c.theme=theme
    local actions,nodes=render(clock,c);assert(actions.back.navigation=="home" and nodes.time.text=="20:45")
    assert(nodes.date.text=="2026年12月6日  星期日")
    c.clock.timer={state="running",durationSeconds=300,remainingMs=120000}
    local _,active_timer=render(clock,c)
    assert(active_timer["summary-icon-1"].icon=="hourglass")
    assert(active_timer["summary-icon-1"].width==active_timer["summary-icon-1"].height)
    c.clock.timer={state="idle",durationSeconds=0,remainingMs=0}
    click(clock,c,"tab-timer");click(clock,c,"preset-5");assert(click(clock,c,"timer-start").durationSeconds==300)
    click(clock,c,"custom");click(clock,c,"duration-s-plus");click(clock,c,"custom-accept");assert(click(clock,c,"timer-start").durationSeconds==301)
    for _,state in ipairs({"running","paused","finished"}) do
        c.clock.timer={state=state,durationSeconds=301,remainingMs=12000}
        local a=render(clock,c);assert(a["timer-primary"].clock.type==({running="timer.pause",paused="timer.resume",finished="timer.start"})[state]);assert(a["timer-cancel"].clock.type=="timer.cancel")
    end
    click(clock,c,"tab-stopwatch");assert(click(clock,c,"watch-primary").type=="stopwatch.start")
    local w=c.clock.stopwatch;w.state="running";w.elapsedMs=230045
    for i=1,6 do w.laps[i]={index=i,elapsedMs=i*10000,splitMs=10000} end
    assert(click(clock,c,"watch-secondary").type=="stopwatch.lap");click(clock,c,"laps-next")
    local _,l=render(clock,c);assert(l["lap-index-1"].text=="03")
    w.state="paused";assert(click(clock,c,"watch-secondary").type=="stopwatch.reset")
    click(clock,c,"tab-alarms");click(clock,c,"alarm-new");assert(render(clock,c).back.navigation==nil)
    c.actionError="设备计划已变化，请返回后重新编辑"
    local controls,edit=render(clock,c)
    assert(edit["action-error"].text==c.actionError and not edit.demo)
    assert(c.state.editor=="alarm" and controls["alarm-save"].clock.expectedRevision==9)
    c.actionError=nil
    click(clock,c,"hour-plus");click(clock,c,"minute-minus");click(clock,c,"weekday-1");click(clock,c,"weekday-7")
    click(clock,c,"label-edit");click(clock,c,"label-preset-7");click(clock,c,"snooze-plus");click(clock,c,"volume-minus");click(clock,c,"sound-next")
    local save=click(clock,c,"alarm-save");local a=save.alarm
    assert(save.expectedRevision==9 and save.type=="alarm.upsert")
    assert(a.hour==8 and a.minute==59 and a.weekdays[1]==0 and a.weekdays[2]==1 and #a.weekdays==2)
    assert(a.sound=="chime" and a.volume==45 and a.snoozeMinutes==6 and a.label=="睡前提醒")
    c.clock.alarms={a};assert(click(clock,c,"switch-"..a.id).enabled==false)
    click(clock,c,"edit-"..a.id);click(clock,c,"label-edit");click(clock,c,"label-erase");click(clock,c,"key-1");click(clock,c,"label-done")
    click(clock,c,"alarm-delete");assert(click(clock,c,"delete-confirm").alarmId==a.id)
    c.clock.ringing={{id="ring-1",canSnooze=true,source="alarm",label="提醒"}}
    assert(click(clock,c,"ring-snooze").ringId=="ring-1");assert(click(clock,c,"ring-dismiss").ringId=="ring-1")
    c.clock.ringing={};click(clock,c,"settings");click(clock,c,"show-seconds");click(clock,c,"close-edit");click(clock,c,"tab-clock")
    c.clock.clockValid=false;c.clock.now=nil;local _,invalid=render(clock,c);assert(invalid.time.text=="—")
    c.clock=nil;local offline=render(clock,c);assert(offline["open-timer"]);click(clock,c,"tab-timer");assert(not render(clock,c)["timer-start"])
    c.surface="preview";c.focused=false;c.width=548;c.height=322;local prev=render(clock,c);assert(next(prev)==nil)
    local s=context();s.theme=theme;local sys=s.data.system
    sys.memoryTotalMb=128;sys.memoryUsedMb=64;sys.cpuPercent=26;sys.temperatureC=45;sys.cpuFrequencyMhz=1008
    sys.cpuHistory={{ageSeconds=60,percent=20},{ageSeconds=59,percent=32},{ageSeconds=1,percent=12},{ageSeconds=0,percent=26}}
    sys.memoryHistory={{ageSeconds=1,percent=49},{ageSeconds=0,percent=50}}
    sys.temperatureHistory={{ageSeconds=1,temperatureC=46},{ageSeconds=0,temperatureC=45}}
    local _,plot=render(system,s);assert(plot["plot-2"] and plot["stat-2"].text=="22%")
    click(system,s,"select-memory");local _,ram=render(system,s);assert(ram.current.text=="50%")
    click(system,s,"select-temperature");local _,temp=render(system,s);assert(temp.current.text=="45°C")
    click(system,s,"tab-connection");assert(render(system,s).back.navigation=="home");click(system,s,"tab-device")
    s.data.system={};render(system,s);click(system,s,"tab-performance");local _,empty=render(system,s);assert(empty.current.text=="—")
    s.surface="preview";s.focused=false;s.width=548;s.height=322;local preview=render(system,s);assert(next(preview)==nil)
end
flow("dark");flow("light")
for _,theme in ipairs({"dark","light"}) do
    local ctx={width=1024,height=768,theme=theme,surface="detail",focused=true,actionFocus=0,state={section="control",selected="printer-1"},
        printers={available=true,scanning=false,error="",candidates={},printers={{
            profile={id="printer-1",name="拓竹打印机",kind="bambu",address="192.168.1.20",serial="ABCDEF123",allowControl=true,enabled=true,developerMode=true},
            status={connection="online",stale=false,state="printing",jobName="sample.3mf",progress=42,remainingSeconds=600,currentLayer=12,totalLayers=30,
                nozzle={actual=220,target=220},bed={actual=60,target=60},chamber={actual=nil,target=nil},lightOn=false,controlAccess="signed-required",capabilities={},updatedAt="2026-12-06T20:45:20Z",message="拓竹固件要求授权签名控制，DSC 直连保持只读"},
            secretConfigured=true
        }}}}
    local actions,nodes=render(printers,ctx)
    assert(nodes["control-blocked"].text:find("监控"))
    assert(not actions.pause and not actions["cancel-open"] and not actions["speed-2"] and not actions["light-on"])
    ctx.epochSeconds=1800000000
    local printer=ctx.printers.printers[1]
    local s=printer.status
    s.controlAccess="available";s.speed=2;s.fanPart=53;s.fanAux=0;s.fanChamber=10
    s.capabilities={"pause","cancel","lightOn","speed","fanPart","fanAux","fanChamber"}
    for _,resolution in ipairs({{1024,768},{1536,2048}}) do
        ctx.width,ctx.height=resolution[1],resolution[2]
        click(printers,ctx,"alert-silent")
        assert(ctx.state.alerts["b-abcdef123"]=="silent" and not ctx.state.keepAwake)
        click(printers,ctx,"speed-3")
        local cmd=render(printers,ctx)["adjust-apply"].printer
        assert(cmd.confirmed and cmd.type=="speed" and cmd.target==3 and cmd.jobName==s.jobName)
        ctx.epochSeconds=ctx.epochSeconds+21;assert(not render(printers,ctx)["adjust-apply"])
        click(printers,ctx,"fan-fanAux");assert(not render(printers,ctx)["adjust-apply"])
        click(printers,ctx,"target-0");cmd=render(printers,ctx)["adjust-apply"].printer
        assert(cmd.confirmed and cmd.target==0 and cmd.type=="fanAux")
        s.jobName="changed";assert(not render(printers,ctx)["adjust-apply"]);s.jobName="sample.3mf"
        click(printers,ctx,"adjust-dismiss")
        ctx.printers.pendingId="printer-1";assert(not render(printers,ctx).pause);ctx.printers.pendingId=nil
        click(printers,ctx,"tab-status");local _,view=render(printers,ctx);assert(view["fan-fanAux-value"].text=="0%")
        click(printers,ctx,"go-control")
        ctx.state.distance=true;ctx.state.keepAwake={['printer-1']=true}
        local page,metrics=render(printers,ctx)
        assert(page.pause and not page["board-mode"] and not page["watch-toggle"] and not metrics["board-progress"])
        s.stale=true;assert(not render(printers,ctx).pause);s.stale=false
    end
end
print(string.format("Verified %d Lua scenes across both themes and action flows.",rendered))
