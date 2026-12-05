#!/usr/bin/env python3
"""List saved sessions from a local Remclaude server registry."""

import argparse
import csv
import json
from pathlib import Path
import sys


def main():
    repo = Path(__file__).resolve().parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", type=Path, help="server config (default: config.json next to this script)")
    parser.add_argument("--server-cwd", type=Path, default=repo,
                        help="server startup directory for relative paths (default: repository root)")
    args = parser.parse_args()

    config_path = args.config or repo / "config.json"
    try:
        config = json.loads(config_path.read_text())
    except FileNotFoundError:
        if args.config is not None:
            parser.exit(1, f"{config_path}: config file not found\n")
        config = {}
    except (OSError, ValueError) as error:
        parser.exit(1, f"{config_path}: {error}\n")
    if not isinstance(config, dict):
        parser.exit(1, f"{config_path}: expected a JSON object\n")

    registry = (args.server_cwd / config.get("project_workdir", "")
                / config.get("registry_path", "remclaude_sessions.json"))
    try:
        sessions = json.loads(registry.read_text())
    except FileNotFoundError:
        sessions = []
    except (OSError, ValueError) as error:
        parser.exit(1, f"{registry}: {error}\n")
    if not isinstance(sessions, list) or any(not isinstance(row, dict) for row in sessions):
        parser.exit(1, f"{registry}: expected a JSON array of sessions\n")

    output = csv.writer(sys.stdout, delimiter="\t", lineterminator="\n")
    output.writerow(("NAME", "REMCLAUDE_ID", "CODEX_THREAD_ID", "LAST_USED"))
    for session in sessions:
        output.writerow(session.get(field, "") for field in
                        ("name", "id", "codex_thread_id", "last_used"))


if __name__ == "__main__":
    main()
