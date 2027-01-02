#!/usr/bin/env python3
"""Deterministic fake runtime shared by Python, Java and C++ integration tests."""
import json
import sys


def send(frame):
    print(json.dumps(frame), flush=True)


def event(session_id, event_type, data):
    send({
        "jsonrpc": "2.0",
        "method": "session.event",
        "params": {"sessionId": session_id, "event": {"type": event_type, "data": data}},
    })


for line in sys.stdin:
    message = json.loads(line)
    method = message.get("method")
    params = message.get("params") or {}
    if method == "initialize":
        send({
            "jsonrpc": "2.0",
            "id": message["id"],
            "result": {"serverInfo": {"name": "integration-fixture", "version": "1"}},
        })
    elif method == "session/query":
        session = params["sessionId"]
        event(session, "agent/inbox/spliced",
              {"target": "next-turn", "start": 0, "inserted": [{"id": "integration-input"}]})
        send({"jsonrpc": "2.0", "method": "session.status",
              "params": {"sessionId": session, "status": "running"}})
        send({"jsonrpc": "2.0", "id": message["id"],
              "result": {"kind": "prompt", "messageId": "integration-input"}})
        event(session, "assistant/message",
              {"message": {"role": "assistant", "content": [
                  {"type": "text", "text": "integration answer"}]}})
        event(session, "turn/end", {"turn": 1, "reason": {"kind": "completed"}})
        send({"jsonrpc": "2.0", "method": "session.status",
              "params": {"sessionId": session, "status": "idle"}})
    elif method == "session/prompt":
        send({"jsonrpc": "2.0", "id": message["id"], "result": {"messageId": "integration-input"}})
    elif method == "shutdown":
        send({"jsonrpc": "2.0", "id": message["id"], "result": {}})
        break
    elif method is not None:
        send({"jsonrpc": "2.0", "id": message.get("id"), "result": {}})
