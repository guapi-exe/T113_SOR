"""Run the actual ARM curl under qemu, with positive/negative TLS checks."""
from pathlib import Path
import argparse
import http.server
import json
import os
import ssl
import subprocess
import tempfile
import threading


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        payload = b"T113 Desk ARM HTTPS verification\n"
        self.send_response(200)
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *args):
        pass


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--curl", type=Path, required=True)
    parser.add_argument("--sysroot", type=Path, required=True)
    parser.add_argument("--libs", type=Path, required=True)
    parser.add_argument("--ca-bundle", type=Path, required=True)
    parser.add_argument("--work", type=Path, required=True)
    parser.add_argument("--host", default="www.alphavantage.co")
    parser.add_argument("--address", help="IPv4 resolved on the build controller; TLS still verifies --host")
    parser.add_argument("--https-proxy", help="Optional explicitly configured CONNECT proxy for the public-host check")
    args = parser.parse_args()
    work = args.work.resolve()
    if work != Path("/home/guapi/Desktop/T113S3/t113-desk-build/https"):
        raise ValueError("Use the isolated HTTPS task directory")
    command = ["qemu-arm-static", "-L", str(args.sysroot.resolve()), "-E", "LD_LIBRARY_PATH=" + str(args.libs.resolve()), str(args.curl.resolve()), "-q"]
    version = subprocess.run(command + ["--version"], capture_output=True, text=True, check=True)
    if "OpenSSL/3.5.9" not in version.stdout or "https" not in version.stdout or "SSL" not in version.stdout:
        raise RuntimeError("Actual ARM curl lacks the required OpenSSL/HTTPS feature")
    report = {"armCurlVersion": version.stdout.strip(), "tests": [], "certificateVerificationDisabled": False}
    output = work / "logs/https-qemu-verification.json"
    output.parent.mkdir(exist_ok=True)

    def save_report():
        output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    def check(name, ca, url, expected, resolve=None, proxy=None):
        options = ["--silent", "--show-error", "--noproxy", "*", "--connect-timeout", "8", "--max-time", "20", "--cacert", str(ca), "--output", "/dev/null", "--write-out", "http=%{http_code} verify=%{ssl_verify_result}\n"]
        if resolve:
            options += ["--resolve", resolve]
        if proxy:
            options += ["--proxy", proxy, "--noproxy", ""]
        result = subprocess.run(command + options + [url], capture_output=True, text=True, timeout=30)
        item = {"name": name, "exitCode": result.returncode, "expectedExitCode": expected, "metrics": result.stdout.strip(), "passed": result.returncode == expected}
        if result.returncode:
            item["diagnostic"] = result.stderr.strip()[:800]
        report["tests"].append(item)
        save_report()
        print(json.dumps(item), flush=True)
        if result.returncode != expected:
            raise RuntimeError(name + " failed")

    # A generated local test certificate is trusted only by the explicit test
    # CA file. It never modifies the shipped Mozilla store or global trust.
    with tempfile.TemporaryDirectory(prefix="tls-selftest-", dir=work) as temporary:
        directory = Path(temporary)
        cert, key = directory / "localhost.pem", directory / "localhost.key"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-sha256", "-days", "1", "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost", "-keyout", str(key), "-out", str(cert)], capture_output=True, check=True)
        os.chmod(key, 0o600)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        server.socket = context.wrap_socket(server.socket, server_side=True)
        port = server.server_address[1]
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            check("explicit-test-CA-valid-host", cert, f"https://localhost:{port}/", 0, f"localhost:{port}:127.0.0.1")
            check("untrusted-certificate-rejected", args.ca_bundle, f"https://localhost:{port}/", 60, f"localhost:{port}:127.0.0.1")
            check("hostname-mismatch-rejected", cert, f"https://127.0.0.1:{port}/", 60)
        finally:
            server.shutdown()
            server.server_close()
            thread.join(timeout=3)
    if args.address or args.https_proxy:
        resolve = f"{args.host}:443:{args.address}" if args.address else None
        check("official-CA-public-HTTPS", args.ca_bundle, "https://" + args.host + "/", 0, resolve, args.https_proxy)
    save_report()
    print("Actual ARM HTTPS verification recorded:", output, flush=True)


if __name__ == "__main__":
    main()
