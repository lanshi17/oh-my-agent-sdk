"""Cross-language integration fixture shared with the Java and C++ tests."""
from __future__ import annotations

import json
import sys
from pathlib import Path

from oh_my_agent_sdk import AgentHarness

ROOT = Path(__file__).resolve().parents[3] / "tests" / "integration"
FIXTURE = ROOT / "fixture_runtime.py"
EXPECTED = ROOT / "expected_run.json"


def test_shared_integration_fixture(tmp_path: Path) -> None:
    expected = json.loads(EXPECTED.read_text(encoding="utf-8"))
    with AgentHarness(
        cwd=str(tmp_path),
        provider="mock",
        model="mock",
        _launch_args=(sys.executable, str(FIXTURE)),
    ) as harness:
        result = harness.run("hello integration", session_id="integration-1")
    assert result.session_id == expected["sessionId"]
    assert result.final_response == expected["finalResponse"]
    assert result.finish_reason == expected["finishReason"]
    assert [event["type"] for event in result.events] == expected["eventTypes"]
    assert [notification.method for notification in result.notifications] == expected["notificationMethods"]
