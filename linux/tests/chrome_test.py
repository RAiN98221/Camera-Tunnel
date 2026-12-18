#!/usr/bin/env python3
"""Chrome against the probe's camera: is it listed, does its picture arrive and
move, does listing alone count as use, and does use end when the page stops?

Runs Chrome without a window on a page served from this machine only. Needs the
module loaded as load_loopback.sh does it. Usage: chrome_test.py <probe>
"""
import http.server
import json
import subprocess
import sys
import tempfile
import threading

PAGE = b"""<!doctype html><meta charset="utf-8"><video id="v" muted playsinline></video><script>
const wait = ms => new Promise(done => setTimeout(done, ms));
const tell = (path, what) => fetch(path, { method: "POST", body: JSON.stringify(what) });
function look(video) {  // brightness along the middle row: a gradient with a white bar in it
  const c = document.createElement("canvas"); c.width = 192; c.height = 108;
  const g = c.getContext("2d"); g.drawImage(video, 0, 0, 192, 108);
  const p = g.getImageData(0, 54, 192, 1).data, row = [];
  for (let i = 0; i < p.length; i += 4) row.push(p[i + 1]);
  return { brightest: Math.max(...row), darkest: Math.min(...row), bar: row.indexOf(Math.max(...row)) };
}
(async () => {
  const result = {};
  try {
    const list = async () => (await navigator.mediaDevices.enumerateDevices()).filter(d => d.kind === "videoinput");
    result.before = (await list()).length;
    await wait(2000);
    await tell("/listed", {});
    const stream = await navigator.mediaDevices.getUserMedia({ video: { width: 1280, height: 720 } });
    result.names = (await list()).map(d => d.label);
    const track = stream.getVideoTracks()[0], s = track.getSettings();
    result.size = s.width + "x" + s.height;
    const v = document.getElementById("v"); v.srcObject = stream; await v.play();
    await wait(1500);
    result.first = look(v);
    const from = v.getVideoPlaybackQuality().totalVideoFrames; await wait(2300);
    result.fps = Math.round((v.getVideoPlaybackQuality().totalVideoFrames - from) / 2.3);
    result.second = look(v);
    track.stop(); v.srcObject = null;
    await wait(1500);
  } catch (error) { result.error = String(error); }
  await tell("/done", result);
})();
</script>"""

probe_lines = []
listed_at = []  # how many probe lines there were when the page had only listed cameras
result = {}
finished = threading.Event()


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.end_headers()
        self.wfile.write(PAGE if self.path == "/" else b"")

    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"]))
        self.send_response(204)
        self.end_headers()
        if self.path == "/listed":
            listed_at.append(len(probe_lines))
        elif self.path == "/done":
            result.update(json.loads(body))
            finished.set()

    def log_message(self, *args):
        pass


def main():
    probe = subprocess.Popen([sys.argv[1], "60"], stdout=subprocess.PIPE, text=True)
    ready = threading.Event()

    def read():
        for line in probe.stdout:
            probe_lines.append(line.rstrip())
            if "ready;" in line:
                ready.set()

    threading.Thread(target=read, daemon=True).start()
    problems = []
    if not ready.wait(10):
        problems.append("the probe did not start")

    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as profile:
        chrome = subprocess.Popen(
            ["google-chrome", "--headless=new", f"--user-data-dir={profile}", "--no-first-run",
             "--use-fake-ui-for-media-stream",  # answers the question "may this page use the camera"
             "--autoplay-policy=no-user-gesture-required",
             f"http://127.0.0.1:{server.server_port}/"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if not finished.wait(40):
            problems.append("Chrome did not finish")
        chrome.terminate()
        chrome.wait(10)
    probe.terminate()
    probe.wait(10)

    uses = [line for line in probe_lines if "IN USE" in line or "AT REST" in line]
    if not problems:
        def check(ok, what):
            if not ok:
                problems.append(what)
        check("error" not in result, "Chrome reported an error")
        check(result.get("names") == ["NVIDIA Broadcast (Host)"], "the camera's name is not listed")
        first, second = result.get("first"), result.get("second")
        check(first and first["brightest"] > 200 and first["darkest"] < 170, "no picture")
        check(first and second and first["bar"] != second["bar"], "the picture does not move")
        check(result.get("fps", 0) >= 25, "fewer than 25 pictures a second")
        check(listed_at and not any("IN USE" in line for line in probe_lines[:listed_at[0]]),
              "listing cameras counted as use")
        check(len(uses) == 2 and "IN USE" in uses[0] and "AT REST" in uses[1],
              "use was not noticed exactly once, with its end")

    text = "\n".join([("FAILED: " + "; ".join(problems)) if problems else "passed",
                      "Chrome: " + json.dumps(result)] + probe_lines)
    print(text)
    kind = "error" if problems else "notice"
    print(f"::{kind} title=chrome::" + text[-3500:].replace("%", "%25").replace("\n", "%0A"))
    return 1 if problems else 0


sys.exit(main())
