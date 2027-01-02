#!/usr/bin/env python3
"""Run one turn through a dsh-pi SDK runtime and print the final response."""

from __future__ import annotations

import argparse
import os
from pathlib import Path

from oh_my_agent_sdk import AgentHarness


def main() -> None:
    """Parse one task and print the agent's final response."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prompt", help="Task for the agent")
    parser.add_argument("--workspace", type=Path, default=Path.cwd())
    parser.add_argument("--dsh-bin", help="dsh-pi executable or path (default: dsh-pi on PATH)")
    parser.add_argument("--dsh-home", type=Path)
    parser.add_argument("--profile", default="sdk")
    parser.add_argument("--provider")
    parser.add_argument("--model", default=os.environ.get("DSH_MODEL") or None)
    parser.add_argument("--session-id")
    parser.add_argument("--max-tokens", type=int)
    args = parser.parse_args()

    options: dict[str, object] = {
        "cwd": str(args.workspace.resolve()),
        "profile": args.profile,
        "max_tokens": args.max_tokens,
    }
    if args.dsh_bin is not None:
        options["dsh_bin"] = args.dsh_bin
    if args.dsh_home is not None:
        options["dsh_home"] = str(args.dsh_home.resolve())
    if args.provider is not None:
        options["provider"] = args.provider
    if args.model is not None:
        options["model"] = args.model

    with AgentHarness(**options) as harness:
        result = harness.run(args.prompt, session_id=args.session_id)
    if result.finish_reason not in (None, "completed"):
        raise RuntimeError(f"Input ended with {result.finish_reason}: {result.final_response}")
    print(result.final_response)


if __name__ == "__main__":
    main()
