"""Pin the shared board as its author and a second player see it."""

from __future__ import annotations

from typing import TYPE_CHECKING

import pytest

from rots_harness import world
from rots_harness.characters import IMPLEMENTOR, Character
from rots_harness.game_text import EDITOR_OPENED, TEXT_EDITOR_PROMPT
from rots_harness.replies import reply_to
from rots_harness.shaping import EDITOR_SETTLE_SECONDS
from rots_harness.text_lines import stripped_lines
from rots_harness.world_resets import ObjectReset

if TYPE_CHECKING:
    from conftest import HarnessServer
    from rots_harness.session import GameSession

# Exercise the command special assigned to the harness token's object number.
pytestmark = [pytest.mark.scenario, pytest.mark.boards]

# Place a board in the room shared by author and reader.
BOARD_RESET = ObjectReset(world.OBJECT_HARNESS_TOKEN, world.ROOM_IMMORTAL_START)
# A mortal author can remove her own post once she leaves the editor.
AUTHOR = Character(
    name="Testauthor",
    race="human",
    sex="female",
    level=10,
    load_room=world.ROOM_IMMORTAL_START,
    class_name="warrior",
)
# The post body is visible to the second player even before the author saves.
POST_BODY = "Meet by the north gate."
# The subject appears in both the board listing and the numbered post.
SUBJECT = "Gate watch"
# A second post, which nobody looks at before the server stops.
UNSEEN_SUBJECT = "Lost watch"
# A post written after the restart.
LATER_SUBJECT = "Morning watch"
# What removal reports when the writer still has the editor open.
STILL_EDITING = "At least wait until the author is finished before removING(it!"
# What the board shows when it has no messages.
EMPTY_BOARD = "The board is empty."


def write_post(author: GameSession, reader: GameSession, subject: str) -> None:
    """Have author write and finish one post on the board, and wait until reader sees it end."""
    reply_to(author, f"write {subject}", [EDITOR_OPENED], settle=EDITOR_SETTLE_SECONDS)
    reply_to(author, POST_BODY, [TEXT_EDITOR_PROMPT], settle=EDITOR_SETTLE_SECONDS)
    reader.drain(EDITOR_SETTLE_SECONDS)
    author.send_line("%e")
    reader.expect([f"{AUTHOR.name} finished writing."])


@pytest.mark.parametrize("remover", ["author", "immortal"])
@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, AUTHOR)
@pytest.mark.world_resets(BOARD_RESET)
def test_a_post_can_be_seen_during_editing_and_removed_after_completion(
    server: HarnessServer, remover: str
) -> None:
    """Legacy pin: the board shows unfinished posts and protects them against removal.

    Mark this strict xfail if the board starts hiding drafts or changes its removal policy.
    After editing, both the author and the immortal reader can remove the post. Nothing draws.
    """
    reader = server.login(IMPLEMENTOR.name)
    author = server.login(AUTHOR.name)
    empty = reader.command("look board").text
    assert EMPTY_BOARD in stripped_lines(empty), empty

    opened = reply_to(author, f"write {SUBJECT}", [EDITOR_OPENED], settle=EDITOR_SETTLE_SECONDS)
    assert EDITOR_OPENED in stripped_lines(opened), opened
    reply_to(author, POST_BODY, [TEXT_EDITOR_PROMPT], settle=EDITOR_SETTLE_SECONDS)
    listing = reader.command("look board").text
    assert "There are 1 unread messages." in stripped_lines(listing), listing
    assert f"({AUTHOR.name})" in listing and SUBJECT in listing, listing
    draft = reader.command("read 1").text
    assert POST_BODY in stripped_lines(draft), draft
    refused = reader.command("remove 1").text
    assert STILL_EDITING in stripped_lines(refused), refused

    reader.drain(EDITOR_SETTLE_SECONDS)
    author.send_line("%e")
    finished = f"{AUTHOR.name} finished writing."
    observed = reader.expect([finished])
    assert finished in stripped_lines(observed), observed
    saved = reader.command("read 1").text
    assert SUBJECT in saved and POST_BODY in stripped_lines(saved), saved
    removing_player = author if remover == "author" else reader
    removed = removing_player.command("remove 1").text
    assert "Message removed." in stripped_lines(removed), removed
    final = reader.command("look board").text
    assert EMPTY_BOARD in stripped_lines(final), final


@pytest.mark.schedule("affect-hours")
@pytest.mark.characters(IMPLEMENTOR, AUTHOR)
@pytest.mark.world_resets(BOARD_RESET)
def test_a_service_stop_keeps_only_the_posts_somebody_has_looked_at(server: HarnessServer) -> None:
    """Pins that a finished post reaches the disk when somebody next looks at the board.

    The author finishes one post and the immortal looks at the board, then the author finishes a
    second one that nobody looks at. A service stop saves players but no board, so after the
    restart the board shows the first post alone, and the next post takes the lost one's number.
    Nothing draws.
    """
    reader = server.login(IMPLEMENTOR.name)
    author = server.login(AUTHOR.name)
    write_post(author, reader, SUBJECT)
    listing = reader.command("look board").text
    assert "There are 1 unread messages." in stripped_lines(listing), listing
    write_post(author, reader, UNSEEN_SUBJECT)
    unseen = reader.command("read 2").text
    assert UNSEEN_SUBJECT in unseen, unseen

    server.restart()

    returned = server.login(IMPLEMENTOR.name)
    kept = returned.command("look board").text
    assert "There are 1 unread messages." in stripped_lines(kept), kept
    assert SUBJECT in kept and UNSEEN_SUBJECT not in kept, kept
    returned_author = server.login(AUTHOR.name)
    write_post(returned_author, returned, LATER_SUBJECT)
    renumbered = returned.command("read 2").text
    assert LATER_SUBJECT in renumbered, renumbered
