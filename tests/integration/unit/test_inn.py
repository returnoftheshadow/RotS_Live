"""Unit tests for rots_harness.inn, against a fake session that answers the rent."""

from __future__ import annotations

import pytest

from rots_harness.game_text import INNKEEPER_TELLS_START, RENTED_REPLY
from rots_harness.inn import INNKEEPER_ACTION_START, rent
from rots_harness.session import CHARACTER_MENU_PROMPT
from unit.fakes import RecordingSession


class RentingSession(RecordingSession):
    """A fake session that also records its close."""

    def close(self) -> None:
        """Record the close."""
        self.calls.append(("close",))


def test_a_rent_waits_for_the_menu_or_a_refusal_and_closes_the_session() -> None:
    renter = RentingSession([f"{RENTED_REPLY}\r\n{CHARACTER_MENU_PROMPT}"])
    rent(renter)
    assert renter.calls[0] == ("send_line", "rent")
    assert renter.calls[1] == ("expect", [CHARACTER_MENU_PROMPT, INNKEEPER_TELLS_START], {})
    assert renter.calls[-1] == ("close",)


def test_a_refused_rent_fails_quoting_the_innkeeper() -> None:
    renter = RentingSession([f"{INNKEEPER_TELLS_START}But you have nothing to store!'"])
    with pytest.raises(AssertionError, match="nothing to store"):
        rent(renter)


def test_the_innkeepers_lines_all_start_as_its_actions_do() -> None:
    assert INNKEEPER_TELLS_START.startswith(INNKEEPER_ACTION_START)
    assert RENTED_REPLY.startswith(INNKEEPER_ACTION_START)
