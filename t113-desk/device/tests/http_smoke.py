"""End-to-end native simulator checks. No board or existing device state is used."""
from pathlib import Path
import argparse
import json
import secrets
import socket
import subprocess
import tempfile
import time
import urllib.error
import urllib.request


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary", type=Path)
    parser.add_argument("--cards", type=Path, default=Path(__file__).resolve().parents[2] / "cards")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="t113-desk-test-") as temporary:
        base = Path(temporary)
        token = secrets.token_hex(24)
        token_file = base / "pairing-token"
        token_file.write_text(token, encoding="ascii")
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        address = f"http://127.0.0.1:{port}"
        command = [str(args.binary.resolve()), "--headless", "--width", "480", "--height", "300", "--cards", str(args.cards.resolve()), "--state", str(base / "state"), "--token-file", str(token_file), "--port", str(port)]

        def request(method, path, body=None, auth=True, expected=200):
            headers = {"Content-Type": "application/json"}
            if auth:
                headers["Authorization"] = "Bearer " + token
            payload = None if body is None else json.dumps(body, ensure_ascii=False).encode("utf-8")
            req = urllib.request.Request(address + path, data=payload, headers=headers, method=method)
            try:
                response = urllib.request.urlopen(req, timeout=5)
            except urllib.error.HTTPError as error:
                response = error
            with response:
                result = json.loads(response.read())
                assert response.status == expected, (method, path, response.status, result)
                return result

        def start():
            child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            for _ in range(100):
                if child.poll() is not None:
                    raise RuntimeError(child.communicate()[1].decode(errors="replace"))
                try:
                    request("GET", "/v1/health", auth=False)
                    return child
                except (urllib.error.URLError, ConnectionError):
                    time.sleep(0.05)
            child.terminate()
            raise RuntimeError("Simulator did not start")

        child = start()
        try:
            request("GET", "/v1/state", auth=False, expected=401)
            request("GET", "/v1/frame", auth=False, expected=401)
            request("GET", "/v1/display", auth=False, expected=401)
            request("POST", "/v1/display", {"action": "off"}, auth=False, expected=401)
            state = request("GET", "/v1/state")
            expected_cards = {m.parent.name for m in args.cards.glob("*/manifest.json")} - {
                "audio", "conversations", "stocks", "pocket"
            }
            installed = [c["manifest"]["id"] for c in state["cards"]]
            assert {"clock", "ai-tasks"} <= expected_cards
            assert sorted(installed) == sorted(expected_cards), (installed, expected_cards)
            for card in state["cards"]:
                settings = dict(state["settings"], activeCardId=card["manifest"]["id"], showStatusBar=False)
                request("PUT", "/v1/settings", settings)
                frame = request("GET", "/v1/frame")
                assert frame["width"] == 480 and len(frame["nodes"]) <= 256
                assert not any(node.get("id") == "message" and "card.lua" in node.get("text", "") for node in frame["nodes"])
            package = {
                "manifest": {"schemaVersion": 1, "id": "counter-test", "name": "Counter", "version": "1", "description": "Test", "author": "Test", "category": "custom", "icon": "clock", "accent": "#00AA88", "entry": "card.lua", "refreshMs": 1000, "permissions": ["clock", "storage.state"], "settings": []},
                "source": "return {render=function(ctx) return {width=ctx.width,height=ctx.height,background='#000000',nodes={{id='count',type='text',x=10,y=10,text=tostring(ctx.state.count or 0)}}} end,on_event=function(ctx,event) if event.type=='click' then return {count=(ctx.state.count or 0)+1} end end}",
                "settings": {}, "enabled": True,
            }
            request("PUT", "/v1/cards/counter-test", package, auth=False, expected=401)
            request("PUT", "/v1/cards/counter-test", package)
            invalid = dict(package, source="return {render=function() while true do end end}")
            request("PUT", "/v1/cards/counter-test", invalid, expected=400)
            settings = dict(state["settings"], activeCardId="counter-test")
            request("PUT", "/v1/settings", settings)
            request("POST", "/v1/input", {"type": "click"})
            request("POST", "/v1/input", {"type": "click"})
            assert request("GET", "/v1/frame")["nodes"][0]["text"] == "1"
            display = request("POST", "/v1/display", {"action": "sleep"})
            assert display["state"] == "clock" and display["targetBrightness"] <= settings["brightness"]
            assert request("GET", "/v1/frame")["nodes"][0]["id"] == "idle-time"
            request("POST", "/v1/input", {"type": "click"})
            assert request("GET", "/v1/display")["state"] == "active"
            assert request("GET", "/v1/frame")["nodes"][0]["text"] == "1", "Wake click must not increment card state"
            assert request("POST", "/v1/display", {"action": "off"})["effectiveBrightness"] == 0
            assert request("GET", "/v1/frame")["nodes"] == []
            request("POST", "/v1/input", {"type": "rotate", "delta": 1})
            assert request("GET", "/v1/state")["activeCardId"] == "counter-test", "Wake rotation must not navigate"
            request("POST", "/v1/mode", {"mode": "wired"}, expected=501)
            request("DELETE", "/v1/cards/clock", expected=400)
            request("PUT", "/v1/integrations/alphavantage", {"apiKey": "", "symbols": ["IBM"]})
        finally:
            child.terminate()
            child.communicate(timeout=10)
        child = start()
        try:
            assert request("GET", "/v1/frame")["nodes"][0]["text"] == "1"
            request("DELETE", "/v1/cards/counter-test")
            assert all(c["manifest"]["id"] != "counter-test" for c in request("GET", "/v1/cards"))
        finally:
            child.terminate()
            child.communicate(timeout=10)
    print(f"HTTP checks passed: {len(installed)} local cards, authenticated reads/writes, atomic rejection, state restart, legacy unsupported, custom removal.")


if __name__ == "__main__":
    main()
