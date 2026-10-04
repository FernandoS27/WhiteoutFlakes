#!/usr/bin/env python3
"""The official MCP conformance suite against the editor (MCP_SERVER_PLAN.md G-M0 item 4).

Starts the hidden instance (`--mcp-stdio --mcp-http --mcp-port 0`, with
`--mcp-test-no-token`, since the suite cannot send a bearer token), runs the
scenarios that apply to a server whose tools are its own, and stops it.

  mcp_conformance.py --exe build/standalone/WhiteoutFlakes.exe [--model m.mdx]

The suite's other scenarios call fixture tools and prompts a reference
server defines (`test_simple_text`, ...), so they do not apply here.
"""
import argparse
import os
import re
import subprocess
import sys
import threading
import time

SCENARIOS = ["server-initialize", "ping", "tools-list", "resources-list", "dns-rebinding-protection"]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", required=True)
    parser.add_argument("--model", default="")
    parser.add_argument("--scenarios", default=",".join(SCENARIOS))
    args = parser.parse_args()
    argv = [os.path.abspath(args.exe), "--mcp-stdio", "--mcp-http", "--mcp-port", "0", "--mcp-test-no-token"]
    if args.model:
        argv.append(args.model)
    proc = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    lines = []
    threading.Thread(target=lambda: [lines.append(l.decode("utf-8", "replace")) for l in proc.stderr],
                     daemon=True).start()
    port = None
    deadline = time.time() + 60
    while port is None and time.time() < deadline:
        for line in list(lines):
            m = re.search(r"\[mcp\] http 127\.0\.0\.1:(\d+)", line)
            if m:
                port = int(m.group(1))
        time.sleep(0.1)
    if port is None:
        print("FAIL the server did not report a port")
        proc.kill()
        return 1
    url = "http://127.0.0.1:%d/mcp" % port
    failures = 0
    npx = "npx.cmd" if os.name == "nt" else "npx"
    for scenario in args.scenarios.split(","):
        result = subprocess.run([npx, "-y", "@modelcontextprotocol/conformance", "server", "--url", url,
                                 "--scenario", scenario], capture_output=True, text=True, timeout=300)
        out = (result.stdout + result.stderr).strip()
        # The verdict is the suite's own line: on Windows, Node can trip a libuv
        # assertion while exiting after a clean run, which only the exit code sees.
        summary = re.search(r"Passed: (\d+)/(\d+), (\d+) failed", out)
        ok = bool(summary) and summary.group(1) == summary.group(2) and summary.group(3) == "0"
        failures += 0 if ok else 1
        print(("PASS " if ok else "FAIL ") + scenario)
        if not ok:
            print("\n".join("     " + l for l in out.splitlines()[-25:]))
    proc.stdin.close()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
    print("%d failure(s)" % failures)
    return failures


if __name__ == "__main__":
    sys.exit(main())
