"""Exercise the real native home, Lua details and touch dispatcher in both quarter turns."""
import argparse, json, secrets, socket, subprocess, tempfile, time
from pathlib import Path
from urllib import request

def verify(exe,cards):
    with tempfile.TemporaryDirectory(prefix="dsc-portrait-") as temp:
        root=Path(temp);token=secrets.token_hex(24);auth=root/"local-token";auth.write_text(token)
        with socket.socket() as sock:
            sock.bind(("127.0.0.1",0));port=sock.getsockname()[1]
        def api(path,data=None,method=None):
            req=request.Request(f"http://127.0.0.1:{port}/v1/"+path,method=method,data=None if data is None else json.dumps(data).encode(),headers={"Authorization":"Bearer "+token,"Content-Type":"application/json"})
            with request.urlopen(req,timeout=12) as response:return json.load(response)
        proc=subprocess.Popen([str(exe.resolve()),"--home","--headless","--width","2048","--height","1536","--port",str(port),"--cards",str(cards.resolve()),"--state",str(root/"state"),"--token-file",str(auth)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        try:
            for _ in range(80):
                try: state=api("state");break
                except OSError: time.sleep(.05)
            else: raise RuntimeError("native preview did not start")
            def prefs(**patch): api("settings",dict(api("state")["settings"],**patch),"PUT")
            prefs(carouselEnabled=False)
            def key(k): return api("input",{"type":k},"POST")
            def event(phase,u,v):
                px,py=(1-v,u) if degrees==90 else (v,1-u) if degrees==270 else (u,v)
                return api("input",{"type":"touch","phase":phase,"x":px,"y":py},"POST")
            def tap(n,f):
                u=(n["x"]+n["width"]/2)/f["width"];v=(n["y"]+n["height"]/2)/f["height"]
                for phase in ("down","up"):event(phase,u,v)
            def frame():
                f=api("frame");w,h=f["width"],f["height"]
                assert (w,h)==((1536,2048) if degrees in (90,270) else (2048,1536))
                for n in f["nodes"]+f.get("actions",[]):
                    assert n["id"]!="message",n
                    # A line can run in either direction. Both endpoints must fit.
                    assert min(n["x"],n["x"]+n["width"])>=-1 and max(n["x"],n["x"]+n["width"])<=w+1,(n,w)
                    assert min(n["y"],n["y"]+n["height"])>=-1 and max(n["y"],n["y"]+n["height"])<=h+1,(n,h)
                    if n.get("type")=="icon" and degrees: assert abs(n["height"]-n["width"])<=1,n
                return f
            def find(f,id):return next(n for n in f["nodes"] if n["id"]==id)
            tab_count=0
            for degrees in (90,270):
                api("orientation",{"automatic":False,"locked":degrees},"PUT");prefs(activeCardId="clock");f=frame();tap(find(f,"home-next-name"),f);assert api("state")["activeCardId"]!="clock";f=frame();tap(find(f,"home-prev-name"),f);assert api("state")["activeCardId"]=="clock"
                f=frame();hero=find(f,"home-clock-time");tap(hero,f);assert api("state")["view"]=="card";key("back")
                f=frame();base=[(n["id"],n["x"],n["y"]) for n in f["nodes"][f["deckStart"]:f["deckEnd"]]]
                bright=next(n for n in f["nodes"] if n.get("text")=="亮度");tap(bright,f);f=frame();bar=find(f,"home-brightness-slider");assert base==[(n["id"],n["x"],n["y"]) for n in f["nodes"][f["deckStart"]:f["deckEnd"]]]
                for phase,fraction in (("down",.2),("move",.8),("up",.8)):event(phase,(bar["x"]+bar["width"]*fraction)/f["width"],(bar["y"]+bar["height"]/2)/f["height"])
                assert abs(api("state")["settings"]["brightness"]-81)<=1
                event("down",.5,.12);event("up",.5,.12)
                for card in ("clock","ai-usage","system","notes","printers","pc-monitor"):
                    prefs(activeCardId=card);key("click");f=frame();tabs=[a["id"] for a in f["actions"] if "tabSelected" in a]
                    if card=='pc-monitor':
                        assert not tabs and any(n['id']=='pc-status' for n in f['nodes'])
                    else:assert len(tabs)>=3,(card,tabs)
                    for id in tabs:
                        a=next(a for a in f["actions"] if a["id"]==id);tap(a,f);f=frame();assert next(a for a in f["actions"] if a["id"]==id)["tabSelected"],(card,id);tab_count+=1
                    back=next(a for a in f["actions"] if a.get("navigation")=="home");tap(back,f);assert api("state")["view"]=="home"
            degrees=0;api("orientation",{"automatic":False,"locked":0},"PUT");assert not any(n["id"]=="home-next-name" for n in frame()["nodes"])
            print(f"Two quarter turns, six cards, {tab_count} detail-tab taps, preview links, slider drags, back and landscape layout passed.")
        finally:
            proc.terminate();proc.wait(timeout=10)
if __name__=="__main__":
    args=argparse.ArgumentParser();args.add_argument("binary",type=Path);args.add_argument("--cards",type=Path,default=Path(__file__).resolve().parents[2]/"cards");ns=args.parse_args();verify(ns.binary,ns.cards)
