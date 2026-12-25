"""What a character's own commands show it, read so that two moments can be compared."""

from __future__ import annotations

import re
from collections.abc import Mapping, Sequence

from rots_harness.inn import INNKEEPER_ACTION_START
from rots_harness.session import GameSession

# What an orc reads in `info` and `affections` while the sun is up where it stands (SUN_PENALTY,
# utils.h; act_info.cpp). A boot takes the time of day from the wall clock (reset_time, db.cpp), so
# across a service stop this line can come or go whatever was saved.
SUN_PENALTY_REPLY = "You feel weak under the intensity of light."
# A line that is a prompt, such as the one each reply ends with; it is a bare ">" for a character
# that turned its prompt's fields off.
PROMPT_PATTERN = re.compile(r"^(\S*:\S*)?>")


def lines_shown(session: GameSession, line: str) -> list[str]:
    """Return the lines session is shown in reply to line, sent through GameSession.command.

    Prompts, blank lines, the innkeeper's actions and SUN_PENALTY_REPLY are left out.
    """
    reply = session.command(line)
    reply_text_lines = reply.text.splitlines()
    return [
        text_line.rstrip()
        for text_line in reply_text_lines
        if text_line.strip()
        and not text_line.startswith(INNKEEPER_ACTION_START)
        and text_line.strip() != SUN_PENALTY_REPLY
        and not PROMPT_PATTERN.match(text_line)
    ]


def views_that_differ(
    before: Mapping[str, Sequence[str]], after: Mapping[str, Sequence[str]]
) -> dict[str, tuple[Sequence[str], Sequence[str]]]:
    """Return each command whose lines differ between two views, with both views' lines."""
    return {
        command: (before.get(command, []), after.get(command, []))
        for command in before.keys() | after.keys()
        if before.get(command) != after.get(command)
    }
