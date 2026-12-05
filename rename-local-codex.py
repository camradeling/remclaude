#!/usr/bin/env python3
"""Set the title of the calling Codex thread from a native CLI session."""

import argparse
import json
import os
import signal
import subprocess
import uuid


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("title")
    args = parser.parse_args()
    title = " ".join(args.title.split())
    if not title:
        parser.error("title must not be empty")
    try:
        thread_id = str(uuid.UUID(os.environ.get("CODEX_THREAD_ID", "")))
    except ValueError:
        parser.error("run this from an active Codex thread")

    def timeout(_signum, _frame):
        raise TimeoutError("Codex App Server did not respond")

    signal.signal(signal.SIGALRM, timeout)
    signal.alarm(15)
    try:
        with subprocess.Popen(
            ["codex", "app-server"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            text=True,
        ) as server:
            def send(message):
                server.stdin.write(json.dumps(message) + "\n")
                server.stdin.flush()

            def request(request_id, method, params):
                send({"id": request_id, "method": method, "params": params})
                for line in server.stdout:
                    response = json.loads(line)
                    if response.get("id") != request_id:
                        continue
                    if "error" in response:
                        raise RuntimeError(response["error"]["message"])
                    return
                raise RuntimeError("Codex App Server closed the connection")

            try:
                request(1, "initialize", {"clientInfo": {"name": "remclaude-session-name", "version": "1"}})
                send({"method": "initialized", "params": {}})
                request(2, "thread/name/set", {"threadId": thread_id, "name": title})
            finally:
                server.kill()
    except (OSError, RuntimeError, ValueError) as error:
        parser.exit(1, f"{error}\n")
    finally:
        signal.alarm(0)


if __name__ == "__main__":
    main()
