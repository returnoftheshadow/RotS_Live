"""Unit tests for rots_harness.player_views, against a fake session that answers from a table."""

from __future__ import annotations

import pytest

from rots_harness.inn import INNKEEPER_ACTION_START
from rots_harness.player_views import SUN_PENALTY_REPLY, lines_shown, views_that_differ
from unit.fakes import RecordingSession


@pytest.mark.parametrize("prompt", [">", "HP:Healthy>"])
def test_reply_lines_leave_out_blanks_prompts_the_sun_and_the_innkeeper(prompt: str) -> None:
    reply = (
        f"You are carrying:\r\n{INNKEEPER_ACTION_START}yawns.\r\n\r\na leather bag   \r\n"
        f"{SUN_PENALTY_REPLY}\r\n{prompt}"
    )
    session = RecordingSession(command_replies={"inventory": reply})
    assert lines_shown(session, "inventory") == ["You are carrying:", "a leather bag"]


def test_views_that_differ_name_each_changed_or_missing_command() -> None:
    before = {"score": ["Gold: 5"], "alias": ["none"], "info": ["same"]}
    after = {"score": ["Gold: 4"], "info": ["same"]}
    assert views_that_differ(before, after) == {
        "score": (["Gold: 5"], ["Gold: 4"]),
        "alias": (["none"], []),
    }
