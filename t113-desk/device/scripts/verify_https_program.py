"""Check the final ARM executable with its collected HTTPS libraries under qemu."""
from pathlib import Path
import argparse
import json
import os
import secrets
import subprocess
import tempfile
import time
import urllib.error
import urllib.request


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--sysroot", type=Path, required=True)
    args = parser.parse_args()
    work = args.work.resolve()
    if work != Path("/home/guapi/Desktop/T113S3/t113-desk-build/https"):
        raise ValueError("Use the isolated HTTPS task directory")
    export = work / "export"
    with tempfile.TemporaryDirectory(prefix="program-selftest-", dir=work) as temporary:
        test = Path(temporary)
        token = secrets.token_hex(24)
        token_file = test / "token"
        token_file.write_text(token, encoding="ascii")
        os.chmod(token_file, 0o600)
        command = ["qemu-arm-static", "-L", str(args.sysroot.resolve()), "-E", "LD_LIBRARY_PATH=" + str(export / "lib"), "-E", "T113_DESK_CA_BUNDLE=" + str(work / "certs/cacert.pem"), str(export / "bin/t113-desk"), "--headless", "--width", "480", "--height", "300", "--cards", str(work / "project/cards"), "--state", str(test / "state"), "--token-file", str(token_file), "--port", "17837"]
        child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            health = None
            for _ in range(200):
                if child.poll() is not None:
                    raise RuntimeError(child.communicate()[1].decode(errors="replace"))
                try:
                    with urllib.request.urlopen("http://127.0.0.1:17837/v1/health", timeout=2) as response:
                        health = json.load(response)
                    break
                except (urllib.error.URLError, ConnectionError):
                    time.sleep(.05)
            if health is None or not {"stocks.direct", "stocks.alphavantage"}.issubset(health["capabilities"]):
                raise RuntimeError("Final ARM executable does not advertise verified HTTPS provider support")
            request = urllib.request.Request("http://127.0.0.1:17837/v1/state", headers={"Authorization": "Bearer " + token})
            with urllib.request.urlopen(request, timeout=5) as response:
                state = json.load(response)
            if len(state["cards"]) != 7:
                raise RuntimeError("Final ARM executable did not load all built-in cards")
            report = {"health": health, "builtinCards": len(state["cards"]), "authenticatedStateRead": True, "providerNetworkRequests": 0}
            (work / "logs/https-program-verification.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
            print("FINAL_ARM_HTTPS_PROGRAM_OK", flush=True)
        finally:
            child.terminate()
            try:
                child.communicate(timeout=10)
            except subprocess.TimeoutExpired:
                child.kill()
                child.communicate()


if __name__ == "__main__":
    main()
