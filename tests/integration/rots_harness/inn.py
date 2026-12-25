"""What a character does and reads at the harness innkeeper's counter (mob 1105)."""

from __future__ import annotations

from rots_harness.game_text import INNKEEPER_TELLS_START, RENTED_REPLY
from rots_harness.replies import reply_to
from rots_harness.session import CHARACTER_MENU_PROMPT, GameSession

# The start of what the innkeeper's random action shows the room: receptionist (objsave.cpp) acts
# on about one command in 31 in its room, so its lines are not part of any reply.
INNKEEPER_ACTION_START = "The harness innkeeper "


def rent(session: GameSession) -> None:
    """Rent at the harness innkeeper, assert the rent ended the character's play, and close session.

    The innkeeper refuses a character carrying nothing (gen_receptionist, objsave.cpp).
    """
    rented = reply_to(session, "rent", [CHARACTER_MENU_PROMPT, INNKEEPER_TELLS_START])
    assert RENTED_REPLY in rented and CHARACTER_MENU_PROMPT in rented, rented
    session.close()
