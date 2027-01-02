"""Round-trip a synthetic card through a loopback-only paste service."""

import random
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path


def main():
    game = sys.argv[1]
    uploaded = []

    def publish(self):
        if self.path != "/" or self.headers.get_content_type() != "text/plain":
            self.send_error(400)
            return
        uploaded.append(self.rfile.read(int(self.headers["Content-Length"])))
        self.send_response(201)
        self.end_headers()
        self.wfile.write(f"{endpoint}save\n".encode())

    def download(self):
        if self.path != "/save" or not uploaded:
            self.send_error(404)
            return
        self.send_response(200)
        self.end_headers()
        self.wfile.write(b"\n".join([uploaded[0][:80], uploaded[0][80:]]))

    class Paste(BaseHTTPRequestHandler):
        do_POST = publish
        do_GET = download

    def run(action, card, value):
        return subprocess.check_output(
            [
                game,
                "--offscreen",
                "--mute",
                f"--save-{action}",
                str(card),
                value,
                "--format",
                "card",
            ],
            timeout=10,
        ).strip()

    with tempfile.TemporaryDirectory() as tmp, HTTPServer(("127.0.0.1", 0), Paste) as server:
        endpoint = f"http://127.0.0.1:{server.server_port}/"
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            path = Path(tmp) / "card1.mcr"
            original = (b"MC" + random.Random(3).randbytes(4096)).ljust(131072, b"\0")
            path.write_bytes(original)
            text = run("export", path, "-")
            assert text.startswith(b"BOF3S1:") and not uploaded
            url = run("upload", path, endpoint).decode()
            assert uploaded == [text] and url == endpoint + "save"
            before = b"MC".ljust(131072, b"\0")
            path.write_bytes(before)
            run("import", path, url)
            assert path.read_bytes() == original
            assert [p.read_bytes() for p in Path(tmp).glob("*.bak")] == [before]
            print(f"Restored {len(original)} bytes from {len(text)} characters")
        finally:
            server.shutdown()
            thread.join()


if __name__ == "__main__":
    main()
