#!/usr/bin/env python3
"""A small client for the editor's MCP server, for scripts and one-off calls (MCP_NEXT_PLAN.md N6).

As a library, beside this file:

    from mcp_client import Client
    with Client.http() as c:                      # the running viewer: port 13390, the token file
        clips, text = c.call("scene_query", {"kind": "clips"})
        c.call("render", {"clip": "Attack", "frames": 6}, png="attack.png")
    with Client.stdio(exe, root=folder) as c:     # a hidden instance with no window
        c.call("doc_open", {"path": model})

From a shell:

    python mcp_client.py scene_query "{\"kind\": \"clips\"}"
    python mcp_client.py render "{\"views\": [\"front\"]}" --png front.png
    python mcp_client.py --transport stdio --exe build/standalone/WhiteoutFlakes.exe --open model.wem validate

A write that the user's drag holds is waited for. A server whose tools take `wait_s` gets it and
waits itself (--wait, 30 s by default); an older server is asked again every second until then.
"""
import argparse
import base64
import json
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mcp_probe import LEGACY, HttpClient, StdioClient, token_path  # noqa: E402

BUSY = "user is editing"


class McpError(RuntimeError):
    """A tool that answered with isError, or a protocol error."""


class Client:
    def __init__(self, transport, name="mcp_client", wait=30.0):
        self.transport = transport
        self.wait = wait
        self.waits = {}
        self.next_token = 1
        reply = transport.request("initialize", {"protocolVersion": LEGACY, "capabilities": {},
                                                 "clientInfo": {"name": name, "version": "1"}})
        if "error" in reply:
            raise McpError("initialize: %s" % reply["error"])
        self.server = reply.get("result", {}).get("serverInfo", {})
        transport.notify("notifications/initialized")
        self._list_tools()

    @classmethod
    def http(cls, port=13390, token=None, **kw):
        if token is None:
            path = token_path()
            token = open(path).read().strip() if path and os.path.exists(path) else ""
        return cls(HttpClient(port, token, False), **kw)

    @classmethod
    def stdio(cls, exe, root=None, **kw):
        argv = [os.path.abspath(exe), "--mcp-stdio"] + (["--mcp-root", root] if root else [])
        return cls(StdioClient(argv), **kw)

    def _list_tools(self):
        cursor = None
        while True:
            reply = self.transport.request("tools/list", {"cursor": cursor} if cursor else {})
            result = reply.get("result", {})
            for tool in result.get("tools", []):
                props = tool.get("inputSchema", {}).get("properties", {})
                self.waits[tool["name"]] = "wait_s" in props
            cursor = result.get("nextCursor")
            if not cursor:
                break

    def tools(self):
        return sorted(self.waits)

    def call(self, tool, args=None, png=None, ok_errors=False):
        """(structuredContent, text) of one call; images go to @p png. A tool error raises McpError."""
        args = dict(args or {})
        native = self.waits.get(tool, False)
        if native and "wait_s" not in args:
            args["wait_s"] = min(self.wait, 120.0)
        deadline = time.time() + self.wait
        while True:
            params = {"name": tool, "arguments": args, "_meta": {"progressToken": "mcp_client-%d" % self.next_token}}
            self.next_token += 1
            reply = self.transport.request("tools/call", params, timeout=max(180.0, self.wait + 60.0))
            if "error" in reply:
                raise McpError("%s: %s" % (tool, reply["error"].get("message", reply["error"])))
            result = reply.get("result", {})
            text = "".join(c.get("text", "") for c in result.get("content", []) if c.get("type") == "text")
            # Only a server that cannot wait itself is asked again.
            if result.get("isError") and BUSY in text and not native and time.time() < deadline:
                time.sleep(1.0)
                continue
            break
        if png:
            for c in result.get("content", []):
                if c.get("type") == "image":
                    with open(png, "wb") as f:
                        f.write(base64.b64decode(c["data"]))
                    break
        if result.get("isError") and not ok_errors:
            raise McpError("%s failed: %s" % (tool, text))
        return result.get("structuredContent") or {}, text

    def close(self):
        if isinstance(self.transport, StdioClient):
            self.transport.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tool", nargs="?", help="a tool name; none lists them")
    parser.add_argument("arguments", nargs="?", default="{}", help="the tool's arguments, as JSON")
    parser.add_argument("--transport", choices=["http", "stdio"], default="http")
    parser.add_argument("--port", type=int, default=13390)
    parser.add_argument("--exe", help="stdio: the viewer to start")
    parser.add_argument("--root", help="stdio: a folder the server may read and write")
    parser.add_argument("--open", help="stdio: a model doc_open opens first")
    parser.add_argument("--png", help="where an image result is written")
    parser.add_argument("--wait", type=float, default=30.0, help="seconds a write waits for the user's drag")
    parser.add_argument("--json", action="store_true", help="print structuredContent, not the text")
    args = parser.parse_args()
    if args.transport == "stdio":
        if not args.exe:
            parser.error("--transport stdio needs --exe")
        client = Client.stdio(args.exe, root=args.root or (os.path.dirname(os.path.abspath(args.open)) if args.open else None),
                              wait=args.wait)
    else:
        client = Client.http(args.port, wait=args.wait)
    with client:
        if args.open:
            client.call("doc_open", {"path": os.path.abspath(args.open)})
        if not args.tool:
            print("\n".join(client.tools()))
            return 0
        try:
            data, text = client.call(args.tool, json.loads(args.arguments), png=args.png)
        except McpError as error:
            print(error, file=sys.stderr)
            return 1
        print(json.dumps(data, indent=2) if args.json else text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
