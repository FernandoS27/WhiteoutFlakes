#!/usr/bin/env python3
"""End-to-end probe of the editor's MCP server (MCP_SERVER_PLAN.md M0a, G-M0).

Starts WhiteoutFlakes.exe as a client would, speaks MCP to it over stdio or
over HTTP, and checks what came back. Standard library only.

  mcp_probe.py --exe build/standalone/WhiteoutFlakes.exe                 # M0a: handshake x1
  mcp_probe.py --exe ... --runs 20 --model war3.mdx                    # M0a gate
  mcp_probe.py --exe ... --transport http --model m.mdx --render out/  # G-M0 item 5

Every check prints one line; the exit code is the number of failures.
"""
import argparse
import base64
import ctypes
import json
import os
import queue
import re
import struct
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import zlib

MODERN = "2026-07-28"
LEGACY = "2025-11-25"


# ---- PNG (8-bit RGB/RGBA, not interlaced: what png::Writer writes) -------------

def decode_png(data):
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos, width, height, channels, idat = 8, 0, 0, 0, b""
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack(">IIBB", body[:10])
            if depth != 8 or colour not in (2, 6):
                raise ValueError("unsupported PNG layout")
            channels = 4 if colour == 6 else 3
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * channels
    out = bytearray(height * stride)
    prev = bytearray(stride)
    for y in range(height):
        filt = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - channels] if x >= channels else 0
            b = prev[x]
            c = prev[x - channels] if x >= channels else 0
            if filt == 1:
                line[x] = (line[x] + a) & 255
            elif filt == 2:
                line[x] = (line[x] + b) & 255
            elif filt == 3:
                line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif filt == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return width, height, channels, bytes(out)


def tile_pixels(png, tile, column, row):
    width, height, channels, pixels = png
    out = bytearray()
    for y in range(row * tile, (row + 1) * tile):
        start = (y * width + column * tile) * channels
        out += pixels[start:start + tile * channels]
    return channels, bytes(out)


def mean_difference(a, b):
    channels, pa = a
    _, pb = b
    total = 0
    count = 0
    for i in range(0, len(pa), channels * 7):  # a sparse sample is plenty
        total += abs(pa[i] - pb[i]) + abs(pa[i + 1] - pb[i + 1]) + abs(pa[i + 2] - pb[i + 2])
        count += 3
    return total / max(count, 1)


# ---- Windows: is any window of the process visible? ------------------------------

def visible_windows(pid):
    if os.name != "nt":
        return 0
    user32 = ctypes.windll.user32
    found = []
    proc = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)

    def each(hwnd, _):
        owner = ctypes.c_ulong()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True

    user32.EnumWindows(proc(each), 0)
    return len(found)


# ---- Clients ----------------------------------------------------------------------

class StdioClient:
    def __init__(self, argv):
        self.proc = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.lines = queue.Queue()
        self.stderr = []
        self.bad_lines = []
        self.next_id = 1
        threading.Thread(target=self._read_out, daemon=True).start()
        threading.Thread(target=self._read_err, daemon=True).start()

    def _read_out(self):
        for raw in self.proc.stdout:
            text = raw.decode("utf-8", "replace").rstrip("\r\n")
            if not text:
                continue
            try:
                self.lines.put(json.loads(text))
            except ValueError:
                self.bad_lines.append(text)
        self.lines.put(None)

    def _read_err(self):
        for raw in self.proc.stderr:
            self.stderr.append(raw.decode("utf-8", "replace").rstrip("\r\n"))

    def send(self, message):
        self.proc.stdin.write((json.dumps(message) + "\n").encode("utf-8"))
        self.proc.stdin.flush()

    def request(self, method, params=None, timeout=120.0, notifications=None):
        rid = self.next_id
        self.next_id += 1
        message = {"jsonrpc": "2.0", "id": rid, "method": method}
        if params is not None:
            message["params"] = params
        self.send(message)
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                reply = self.lines.get(timeout=max(0.05, deadline - time.time()))
            except queue.Empty:
                break
            if reply is None:
                raise RuntimeError("the server closed stdout")
            if reply.get("id") == rid:
                return reply
            if notifications is not None and "method" in reply:
                notifications.append(reply)
        raise TimeoutError(method + " got no reply in %.0f s" % timeout)

    def notify(self, method, params=None):
        message = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            message["params"] = params
        self.send(message)

    def close(self, timeout=5.0):
        try:
            self.proc.stdin.close()
        except OSError:
            pass
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            return None


class HttpClient:
    def __init__(self, port, token, modern):
        self.url = "http://127.0.0.1:%d/mcp" % port
        self.token = token
        self.modern = modern
        self.next_id = 1

    def post(self, message, headers=None):
        data = json.dumps(message).encode("utf-8")
        h = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
        if self.token:
            h["Authorization"] = "Bearer " + self.token
        if headers:
            h.update(headers)
        req = urllib.request.Request(self.url, data=data, headers=h, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=180) as resp:
                body = resp.read().decode("utf-8")
                kind = resp.headers.get("Content-Type", "")
                return resp.status, kind, body
        except urllib.error.HTTPError as err:
            return err.code, err.headers.get("Content-Type", ""), err.read().decode("utf-8", "replace")

    def request(self, method, params=None, timeout=None, notifications=None, headers=None):
        rid = self.next_id
        self.next_id += 1
        params = dict(params or {})
        h = {}
        if self.modern:
            meta = dict(params.get("_meta", {}))
            meta["io.modelcontextprotocol/protocolVersion"] = MODERN
            meta["io.modelcontextprotocol/clientInfo"] = {"name": "mcp_probe", "version": "1"}
            meta["io.modelcontextprotocol/clientCapabilities"] = {}
            params["_meta"] = meta
            h["MCP-Protocol-Version"] = MODERN
            h["Mcp-Method"] = method
            if method == "tools/call":
                h["Mcp-Name"] = params["name"]
            elif method == "resources/read":
                h["Mcp-Name"] = params["uri"]
        else:
            h["MCP-Protocol-Version"] = LEGACY
        h.update(headers or {})
        status, kind, body = self.post({"jsonrpc": "2.0", "id": rid, "method": method, "params": params}, h)
        if kind.startswith("text/event-stream"):
            reply = None
            for block in body.split("\n\n"):
                for line in block.splitlines():
                    if line.startswith("data: "):
                        message = json.loads(line[6:])
                        if message.get("id") == rid:
                            reply = message
                        elif notifications is not None:
                            notifications.append(message)
            if reply is None:
                raise RuntimeError("the event stream ended with no reply")
            return reply
        if status >= 400 and not body:
            raise RuntimeError("HTTP %d" % status)
        return json.loads(body)

    def notify(self, method, params=None):
        self.post({"jsonrpc": "2.0", "method": method, "params": params or {}},
                  {"MCP-Protocol-Version": LEGACY})


def token_path():
    if os.name == "nt":
        return os.path.join(os.environ.get("LOCALAPPDATA", ""), "WhiteoutFlakes", "mcp-token")
    return None


# ---- Checks ---------------------------------------------------------------------

class Report:
    def __init__(self, quiet):
        self.failures = 0
        self.checks = 0
        self.quiet = quiet

    def check(self, ok, what):
        self.checks += 1
        if not ok:
            self.failures += 1
        if not ok or not self.quiet:
            print(("PASS " if ok else "FAIL ") + what)
        return ok


def handshake(client, report, modern):
    if modern:
        reply = client.request("server/discover")
        result = reply.get("result", {})
        report.check(MODERN in result.get("supportedVersions", []), "server/discover lists " + MODERN)
        report.check(result.get("resultType") == "complete", "server/discover has resultType complete")
    else:
        reply = client.request("initialize", {"protocolVersion": LEGACY, "capabilities": {},
                                              "clientInfo": {"name": "mcp_probe", "version": "1"}})
        result = reply.get("result", {})
        report.check(result.get("protocolVersion") == LEGACY, "initialize answers " + LEGACY)
        report.check(result.get("serverInfo", {}).get("name") == "whiteoutflakes", "serverInfo names whiteoutflakes")
        client.notify("notifications/initialized")
    pong = client.request("ping")
    report.check("result" in pong, "ping answers")


def call(client, name, arguments, progress=False):
    params = {"name": name, "arguments": arguments}
    if progress:
        params["_meta"] = {"progressToken": "probe-%s" % name}
    notes = []
    reply = client.request("tools/call", params, notifications=notes)
    return reply, notes


def tools_round(client, report, out_dir, views):
    tools = client.request("tools/list").get("result", {}).get("tools", [])
    names = [t["name"] for t in tools]
    report.check("editor_status" in names and "render" in names, "tools/list holds editor_status and render")

    reply, _ = call(client, "editor_status", {})
    result = reply.get("result", {})
    report.check(not result.get("isError"), "editor_status succeeds")
    status = result.get("structuredContent", {})
    report.check(len(status.get("documents", [])) >= 1, "a document is open")

    reply, _ = call(client, "render", {"views": views, "shading": "lit", "size": 1536})
    result = reply.get("result", {})
    text = " ".join(c.get("text", "") for c in result.get("content", []) if c.get("type") == "text")
    if not report.check(not result.get("isError"), "render succeeds: " + text[:160]):
        return
    images = [c for c in result.get("content", []) if c.get("type") == "image"]
    if not report.check(len(images) == 1, "render returns one image"):
        return
    data = base64.b64decode(images[0]["data"])
    png = decode_png(data)
    sheet = result.get("structuredContent", {})
    report.check(png[0] == sheet.get("width") and png[1] == sheet.get("height"),
                 "the PNG decodes at %dx%d" % (png[0], png[1]))
    tiles = sheet.get("tiles", [])
    for tile in tiles:
        report.check(tile.get("coverage", 0) >= 0.05, "tile '%s' covers %.1f%%" % (tile.get("label"), 100 * tile.get("coverage", 0)))
    labels = [t.get("label") for t in tiles]
    if "front" in labels and "back" in labels:
        size = sheet["tile"]
        cols = sheet["columns"]
        fi, bi = labels.index("front"), labels.index("back")
        front = tile_pixels(png, size, fi % cols, fi // cols)
        back = tile_pixels(png, size, bi % cols, bi // cols)
        report.check(mean_difference(front, back) > 2.0, "the front and back tiles differ")
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
        path = os.path.join(out_dir, "sheet.png")
        with open(path, "wb") as f:
            f.write(data)
        print("     sheet: " + path)


def tool_ok(client, report, name, arguments, what):
    reply, _ = call(client, name, arguments)
    result = reply.get("result", {})
    text = " ".join(c.get("text", "") for c in result.get("content", []) if c.get("type") == "text")
    report.check("result" in reply and not result.get("isError"), what + ": " + text[:150])
    return result.get("structuredContent", {})


def edit_round(client, report, out_dir):
    """G-M1 item 3: a new document, a five-bone chain, a keyed pose, a render,
    and one history undo per call taking it back."""
    tool_ok(client, report, "doc_new", {"name": "Chain", "profile": "wc3_classic"}, "doc_new")
    parent = None
    for i in range(5):
        args = {"op": "add", "kind": "bone", "name": "Chain%d" % i, "position": [0, 0, 20 * i]}
        if parent:
            args["parent"] = parent
        made = tool_ok(client, report, "node_edit", args, "node_edit add Chain%d" % i)
        parent = made.get("handle", "Chain%d" % i)
    nodes = tool_ok(client, report, "scene_query", {"kind": "nodes", "name": "Chain*"}, "scene_query nodes")
    report.check(len(nodes.get("items", [])) == 5, "five chain bones are listed")
    tool_ok(client, report, "clip_edit", {"op": "add", "name": "Walk", "duration_ms": 1000}, "clip_edit add Walk")
    tool_ok(client, report, "clip_edit", {"op": "key_set", "clip": "Walk", "node": "Chain1", "ms": 500,
                                          "rotate": [0, 45, 0]}, "clip_edit key_set")
    status = tool_ok(client, report, "editor_status", {}, "editor_status")
    entries = status.get("active", {}).get("journal", {}).get("cursor", 0)
    report.check(entries >= 7, "the journal holds one entry per call or more (%d)" % entries)
    listed = tool_ok(client, report, "history", {"action": "list", "count": 3}, "history list")
    labels = [s.get("label") for s in listed.get("steps", [])]
    report.check(labels[:1] == ["MCP: clip_edit key_set"], "the newest step is the key: %s" % labels[:3])
    tool_ok(client, report, "history", {"action": "undo"}, "history undo")
    listed = tool_ok(client, report, "history", {"action": "list", "count": 1}, "history list after undo")
    report.check([s.get("label") for s in listed.get("steps", [])] == ["MCP: clip_edit add"],
                 "one undo took back exactly the key")
    tool_ok(client, report, "history", {"action": "redo"}, "history redo")
    batch = tool_ok(client, report, "edit_batch", {"ops": [
        {"id": "tip", "tool": "node_edit", "args": {"op": "add", "kind": "helper", "name": "Tip",
                                                     "parent": "Chain4", "position": [0, 0, 100]}},
        {"tool": "node_edit", "args": {"op": "rename", "node": "$tip.handle", "name": "TipRef"}}]},
        "edit_batch with a reference")
    report.check(batch.get("applied") is True, "the batch applied")
    if out_dir:
        reply, _ = call(client, "render", {"views": ["front", "left"], "shading": "clay", "size": 1024})
        result = reply.get("result", {})
        images = [c for c in result.get("content", []) if c.get("type") == "image"]
        if report.check(len(images) == 1 and not result.get("isError"), "the chain renders"):
            os.makedirs(out_dir, exist_ok=True)
            with open(os.path.join(out_dir, "chain.png"), "wb") as f:
                f.write(base64.b64decode(images[0]["data"]))


def run_stdio(args, report, index):
    argv = [args.exe, "--mcp-stdio"] + ([args.model] if args.model else [])
    if args.http:
        argv += ["--mcp-http", "--mcp-port", "0"]
    if args.iconify:
        argv.append("--mcp-test-iconify")
    client = StdioClient(argv)
    started = time.time()
    try:
        handshake(client, report, args.modern)
        if args.tools:
            tools_round(client, report, args.render, args.views)
        if args.edit:
            edit_round(client, report, args.render)
        if not args.iconify:
            report.check(visible_windows(client.proc.pid) == 0, "no window is visible")
        elif args.tools:
            report.check(any("minimised; calls still run" in l for l in client.stderr),
                         "the calls ran through the minimised branch")
    except Exception as err:  # noqa: BLE001 - a probe reports, it does not crash
        report.check(False, "run %d: %s" % (index, err))
    code = client.close(timeout=args.exit_timeout)
    report.check(code is not None, "run %d exits within %.0f s of stdin closing (code %s, %.1f s)" %
                 (index, args.exit_timeout, code, time.time() - started))
    report.check(not client.bad_lines, "every stdout line is JSON (%d stray)" % len(client.bad_lines))
    for line in client.bad_lines[:5]:
        print("     stray: " + line[:160])
    if report.failures and args.verbose:
        for line in client.stderr[-30:]:
            print("     stderr: " + line)


def run_http(args, report):
    argv = [args.exe, "--mcp-stdio", "--mcp-http", "--mcp-port", str(args.port)] + ([args.model] if args.model else [])
    host = StdioClient(argv)
    port = None
    deadline = time.time() + 60
    while time.time() < deadline and port is None:
        for line in list(host.stderr):
            m = re.search(r"\[mcp\] http 127\.0\.0\.1:(\d+)", line)
            if m:
                port = int(m.group(1))
        time.sleep(0.1)
    if not report.check(port is not None, "the hidden instance logs its HTTP port"):
        host.close()
        return
    token = open(token_path()).read().strip() if token_path() and os.path.exists(token_path()) else ""
    client = HttpClient(port, token, args.modern)
    try:
        handshake(client, report, args.modern)
        if args.tools:
            tools_round(client, report, args.render, args.views)
        # The guard: a foreign Host and a missing token.
        status, _, _ = client.post({"jsonrpc": "2.0", "id": 99, "method": "ping"}, {"Host": "evil.example:%d" % port})
        report.check(status == 403, "a DNS-rebinding Host gets 403 (got %d)" % status)
        bare = HttpClient(port, "", args.modern)
        status, _, _ = bare.post({"jsonrpc": "2.0", "id": 98, "method": "ping"}, {"MCP-Protocol-Version": LEGACY})
        report.check(status == 401, "a missing token gets 401 (got %d)" % status)
    except Exception as err:  # noqa: BLE001
        report.check(False, "http: %s" % err)
    host.close(timeout=args.exit_timeout)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--model", default="")
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--transport", choices=["stdio", "http"], default="stdio")
    parser.add_argument("--port", type=int, default=0)
    parser.add_argument("--http", action="store_true", help="stdio runs also serve HTTP")
    parser.add_argument("--modern", action="store_true", help="speak 2026-07-28 instead of initialize")
    parser.add_argument("--tools", action="store_true", help="call editor_status and render too")
    parser.add_argument("--views", default="front,back,left,right,top,iso")
    parser.add_argument("--render", default="", help="folder to save the contact sheet in (implies --tools)")
    parser.add_argument("--iconify", action="store_true", help="the window is minimised first (F7)")
    parser.add_argument("--edit", action="store_true", help="G-M1: build, key, undo and render a chain")
    parser.add_argument("--exit-timeout", type=float, default=5.0)
    parser.add_argument("--quiet", action="store_true", help="print failures only")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()
    args.views = [v for v in args.views.split(",") if v]
    args.exe = os.path.abspath(args.exe)
    if args.render:
        args.tools = True
    report = Report(args.quiet)
    if args.transport == "http":
        run_http(args, report)
    else:
        for i in range(args.runs):
            run_stdio(args, report, i + 1)
    print("%d failure(s)" % report.failures)
    sys.exit(min(report.failures, 125))


if __name__ == "__main__":
    main()
