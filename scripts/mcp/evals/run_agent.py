#!/usr/bin/env python3
"""The four eval tasks run by an agent (MCP_SERVER_PLAN.md E).

Each run is `claude -p` with only this editor's MCP server (started over stdio
on a folder of the run's own), the task's prompt from this folder, and its
score from score.py. The rig task's figure is prepared first: the model given
with --figure, saved as a boneless OBJ.

These runs cost tokens and need a model: they are not in CI.

    python scripts/mcp/evals/run_agent.py --exe build/standalone/WhiteoutFlakes.exe \\
        --figure C:/Projects/WhiteoutLib/Corpus/hero_footman.mdx --runs 5 --out <folder>
"""

import argparse
import json
import os
import shutil
import statistics
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, ".."))
import mcp_probe as probe  # noqa: E402
import score as scoring  # noqa: E402


def prepare_rig(exe, figure, out):
    """The figure as the rig task opens it: one mesh, no bones, no weights."""
    report = probe.Report(True)
    client = probe.StdioClient([exe, "--mcp-stdio", "--mcp-root", out])
    try:
        probe.handshake(client, report, False)
        probe.tool_ok(client, report, "doc_open", {"path": figure}, "doc_open the figure")
        probe.tool_ok(client, report, "doc_save", {"path": os.path.join(out, "figure.obj"), "textures": False},
                      "doc_save figure.obj")
    finally:
        client.close()
    return report.failures == 0


def run_once(args, task, out):
    os.makedirs(out, exist_ok=True)
    if task == "rig" and not prepare_rig(args.exe, args.figure, out):
        return {"task": task, "error": "the figure could not be prepared"}
    config = os.path.join(out, "mcp.json")
    with open(config, "w", encoding="utf-8") as f:
        json.dump({"mcpServers": {"whiteoutflakes": {"command": args.exe,
                                                     "args": ["--mcp-stdio", "--mcp-root", out]}}}, f)
    with open(os.path.join(HERE, task + ".md"), encoding="utf-8") as f:
        prompt = f.read().replace("{OUT}", out.replace("\\", "/"))
    # The prompt goes in on stdin: on Windows `claude` is a .cmd shim, and cmd.exe
    # ends an argument, and every flag after it, at the prompt's first newline.
    command = [args.claude, "-p", "--mcp-config", config, "--strict-mcp-config",
               "--allowedTools", "mcp__whiteoutflakes", "--output-format", "json",
               "--max-turns", str(args.max_turns)]
    if args.model:
        command += ["--model", args.model]
    started = time.time()
    # From the run's own folder: the agent knows the editor through its MCP
    # server alone, not through this repository's AGENTS.md or memory.
    ran = subprocess.run(command, input=prompt, capture_output=True, text=True, encoding="utf-8",
                         timeout=args.timeout, cwd=out)
    seconds = time.time() - started
    with open(os.path.join(out, "agent.json"), "w", encoding="utf-8") as f:
        f.write(ran.stdout)
    if ran.stderr:
        with open(os.path.join(out, "agent.stderr.txt"), "w", encoding="utf-8") as f:
            f.write(ran.stderr)
    agent = {}
    try:
        agent = json.loads(ran.stdout)
    except ValueError:
        pass
    passed, checks, failures = scoring.score(task, args.exe, out)
    return {"task": task, "passed": passed, "checks": checks, "failures": failures,
            "turns": agent.get("num_turns"), "cost_usd": agent.get("total_cost_usd"),
            "seconds": round(seconds), "agent_error": agent.get("is_error")}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--figure", required=True, help="the model the rig task strips to a boneless OBJ")
    parser.add_argument("--out", required=True)
    parser.add_argument("--tasks", nargs="+", choices=scoring.TASKS, default=list(scoring.TASKS))
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--model", help="the agent's model (default: the CLI's)")
    parser.add_argument("--claude", default=shutil.which("claude") or "claude")
    parser.add_argument("--max-turns", type=int, default=150)
    parser.add_argument("--timeout", type=int, default=3600, help="seconds per run")
    args = parser.parse_args()
    args.exe = os.path.abspath(args.exe)
    args.figure = os.path.abspath(args.figure)
    base = os.path.abspath(args.out)

    results = []
    for task in args.tasks:
        for run in range(args.runs):
            result = run_once(args, task, os.path.join(base, task, "run%d" % (run + 1)))
            results.append(result)
            print(json.dumps(result))
    with open(os.path.join(base, "results.json"), "w", encoding="utf-8") as f:
        json.dump(results, f, indent=1)

    print("\n| Task | Passed | Median turns | Mean cost (USD) |\n|---|---|---|---|")
    for task in args.tasks:
        mine = [r for r in results if r["task"] == task]
        turns = [r["turns"] for r in mine if r.get("turns") is not None]
        costs = [r["cost_usd"] for r in mine if r.get("cost_usd") is not None]
        print("| %s | %d/%d | %s | %s |" % (task, sum(1 for r in mine if r.get("passed")), len(mine),
                                            statistics.median(turns) if turns else "-",
                                            "%.2f" % statistics.mean(costs) if costs else "-"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
