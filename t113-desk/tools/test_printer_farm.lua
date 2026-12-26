-- Run from t113-desk with Lua 5.4. Offline state changes, no printer commands.
local printers=assert(loadfile("cards/printers/card.lua"))()
local rendered=0
local function render(card,ctx)
    local scene=assert(card.render(ctx));rendered=rendered+1
    assert(#scene.nodes<=256 and #scene.actions<=64)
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
            assert(a.x+a.width<=b.x+.001 or b.x+b.width<=a.x+.001 or a.y+a.height<=b.y+.001 or b.y+b.height<=a.y+.001,"overlap "..a.id.."/"..b.id)
        end
    end
    if ctx.surface=="detail" then
        local rail,rule,marker=nodes["usage-section-rail-edge"],nodes["tabs-rule"],nodes["dock-selection"]
        local function mid(n) return n.x+n.width/2 end
        assert(math.abs(mid(rail)-ctx.width/2)<.01 and math.abs(mid(rule)-mid(rail))<.01,"off-center navigation")
        assert(math.abs(seen["tab-fleet"].x-rail.x)<.01 and math.abs(seen["tab-connection"].x+seen["tab-connection"].width+rail.x-ctx.width)<.01)
        for id,a in pairs(seen) do
            if a.tabSelected then
                assert(math.abs(mid(marker)-mid(a))<.01 and math.abs(mid(nodes[id.."-label"])-mid(a))<.01,"misaligned "..id)
            end
        end
        if ctx.width>=ctx.height then
            local extent=0
            for _,n in ipairs(scene.nodes) do
                if n.type=="rect" and n.y<rule.y and n.id~="printer-focus" then extent=math.max(extent,n.y+n.height) end
            end
            assert(extent<=rule.y and rule.y-extent<=ctx.height*.025,"reserved empty footer row")
        end
        if nodes["media-play"] then
            local play,hit=nodes["media-play"],seen["media-toggle"]
            assert(math.abs(mid(play)-mid(hit))<.01 and math.abs(play.y+play.height/2-hit.y-hit.height/2)<.01)
        end
    end
    return seen,nodes
end
local function click(card,ctx,id)
    local actions=render(card,ctx);assert(actions[id],"missing "..id)
    local result=card.on_event(ctx,{type="action",id=id})
    if result then ctx.state=result end
    assert(not actions[id].printer,"unexpected device command")
end
local function device(i)
    return {profile={name="P1S "..i,id="p"..i,serial="Unit"..i,kind="bambu"},
        status={connection="online",state=i==2 and "paused" or "printing",progress=42,capabilities={},
            ams={{id=1,humidityPercent=21,slots={{remaining=0,material="PLA"},{empty=true},{material="ABS"}}}}}}
end
for _,size in ipairs({{1024,768},{2048,1536},{1536,2048}}) do
    local lan={device(1),device(2),device(3),device(4),device(5),device(6)}
    local cloud=device(1);cloud.profile.id="bc/one";cloud.profile.serial="unit1";cloud.profile.source="cloud"
    local c={width=size[1],height=size[2],surface="detail",focused=true,theme="dark",state={},
        settings={},actionFocus=2,printers={available=true,printers=lan,cloud={available=true,loggedIn=true,devices={cloud}}}}
    local function tap(id) click(printers,c,id) end
    local a,n=render(printers,c);assert(n.subtitle.text:match("^6 ") and not a["device-cloud-one"])
    assert(a["device-p4"] and not a["device-p5"] and n["device-p2-percent"].text=="42%")
    lan[4].status.stale=true;lan[4].status.nozzle={actual=210};lan[4].status.currentLayer=101
    a,n=render(printers,c)
    assert(n["device-p4-percent"].text=="—" and n["device-p4-layers"].text=="—" and not n["device-p4-nozzle"].text:match("210"))
    tap("farm-running");a=render(printers,c)
    assert(a["device-p1"] and not a["device-p2"] and not a["device-p4"] and a["device-p6"])
    lan[4].status.stale=nil
    tap("farm-alerts");a=render(printers,c);assert(a["device-p2"] and not a["device-p1"])
    tap("farm-alerts");tap("farm-edit");lan[2],lan[3]=lan[3],lan[2]
    tap("assign-3-b-unit2");assert(c.state.groups["b-unit2"]==3 and not c.state.groups["b-unit3"])
    tap("farm-done");tap("fleet-page-next");a=render(printers,c);assert(a["device-p6"] and not a["device-p1"])
    tap("fleet-page-prev");tap("device-p1");tap("tab-ams");a,n=render(printers,c)
    assert(n["spool-1-remaining"].text=="剩余 0%" and n["spool-2-name"].text=="空槽" and n["spool-3-remaining"].text=="余量未知")
    for _,tab in ipairs({"status","camera","ams","control","history","connection","fleet"}) do
        tap("tab-"..tab);a,n=render(printers,c)
        assert(a["tab-"..tab].tabSelected and not a["cloud-open"] and not a["switch-route"] and not a["manage-cloud"] and not a["fleet-source"])
        assert(not a["board-mode"] and not a["watch-toggle"])
    end
    tap("device-p1");tap("tab-camera");a,n=render(printers,c)
    assert(n["media-play"] and a["media-toggle"].printer.type=="camera.play" and not n["printer-media"])
    c.printers.media={ready=true,kind="camera",id="p2",frame=20}
    a,n=render(printers,c);assert(not n["printer-media"])
    c.printers.media.id="p1";a,n=render(printers,c);assert(n["printer-media"].revision==20 and a["media-toggle"].printer.type=="camera.stop")
    tap("view-cover");a,n=render(printers,c);assert(not n["printer-media"] and not a["media-toggle"])
    c.printers.history={{key="b-unit1",success=true,grams=20,elapsed=61},{key="b-unit2",success=true},{key="b-unit1",success=false}}
    tap("tab-history");a,n=render(printers,c);assert(n["log-ratio"].text:find("50%%") and n["log-1-weight"].text=="20.0 g")
    tap("cool-40");assert(c.state.cool["b-unit1"]==40);tap("cool-0");assert(not c.state.cool["b-unit1"])
    -- Reproduce a completed job with a single device, and a filtered one-device page.
    c.printers={available=true,printers={device(1)}}
    local done=c.printers.printers[1].status
    done.state,done.progress,done.remainingSeconds="complete",100,0
    done.jobName="01_R14_Front_Frame_Right_v02.gcode"
    done.bed,done.nozzle={actual=22},{actual=24}
    c.state={section="fleet"};tap("quick-camera");a,n=render(printers,c)
    assert(not a["machine-prev"] and not a["machine-next"] and not n["media-time"])
    assert(n["media-tail"] and n["media-bed"].text=="22 °C" and n["media-nozzle"].text=="24 °C")
    c.printers.printers[2]=device(2);c.state={section="fleet",onlyIssues=true}
    tap("quick-status");assert(c.state.selected=="p2")
end
print(rendered.." printer farm scenes: touch, grouping, notification settings, media and history OK")
