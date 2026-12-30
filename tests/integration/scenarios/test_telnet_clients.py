"""Telnet clients: each harness client profile negotiating with the real server.

Each profile is answered as the server's protocol code says it should be: the options offered,
the terminal type cycle, the character set, MSDP, MSSP, the MXP acknowledgement and the marker
that ends each prompt.
"""

from __future__ import annotations

import dataclasses
from collections.abc import Iterable

import pytest

from rots_harness import world
from rots_harness.accounts import closes_within
from rots_harness.characters import IMPLEMENTOR, custom_mage
from rots_harness.game_text import PURGED_REPLY, TARGET_ABSENT_REPLY, TEXT_EDITOR_PROMPT
from rots_harness.immortal_commands import goto, load_mob
from rots_harness.launcher import LOGIN_EMAIL_PROMPT
from rots_harness.replies import reply_to
from rots_harness.session import CSI_PATTERN, GameSession
from rots_harness.shaping import (
    EDITOR_SETTLE_SECONDS,
    IMMORTAL_START_ROOM_PROMPT,
    ROOM_IMPLEMENTED_REPLY,
    ROOM_RELEASED_REPLY,
    release_editor,
)
from rots_harness.telnet import (
    DO,
    DONT,
    OPTION_ATCP,
    OPTION_CHARSET,
    OPTION_ECHO,
    OPTION_MSDP,
    OPTION_MSP,
    OPTION_MSSP,
    OPTION_MXP,
    OPTION_NAWS,
    OPTION_TTYPE,
    WILL,
    WONT,
    TelnetCommand,
    TelnetEvent,
    TelnetNegotiation,
    TelnetSubnegotiation,
    TelnetText,
    describe_event,
)
from rots_harness.telnet_payloads import (
    CHARSET_REJECTED,
    MSDP_VAL,
    MSDP_VAR,
    TTYPE_SEND,
    MsdpValue,
    decode_charset_request,
    decode_msdp,
    decode_mssp,
)
from rots_harness.telnet_profile import (
    FULL_CLIENT,
    MSDP_CLIENT,
    REFUSING_CLIENT,
    TelnetClientProfile,
)
from rots_harness.telnet_record import TelnetDirection

pytestmark = [pytest.mark.scenario, pytest.mark.telnet]

# A mage with a custom profession split, logging in to the arena.
MAGE = custom_mage(level=30, load_room=world.ROOM_ARENA_CENTRE)

# What the server sends a new connection before the email prompt: a request for the terminal
# type.
CONNECT_OFFER = TelnetNegotiation(DO, OPTION_TTYPE)

# The server's first eight offers, in order: DO TTYPE at connect, then the seven it makes once the
# client answers DO TTYPE either way.
OFFERS_IN_ORDER = [
    TelnetNegotiation(DO, OPTION_TTYPE),
    TelnetNegotiation(DO, OPTION_NAWS),
    TelnetNegotiation(DO, OPTION_CHARSET),
    TelnetNegotiation(WILL, OPTION_MSDP),
    TelnetNegotiation(WILL, OPTION_MSSP),
    TelnetNegotiation(DO, OPTION_ATCP),
    TelnetNegotiation(WILL, OPTION_MSP),
    TelnetNegotiation(DO, OPTION_MXP),
]

# The commands that offer or request an option; the server's offers use only these.
OFFER_COMMANDS = (WILL, DO)

# The commands that refuse an option.
REFUSAL_COMMANDS = (WONT, DONT)

# SB TTYPE SEND: the server asking for the next terminal type.
TTYPE_SEND_PAYLOAD = bytes([TTYPE_SEND])

# How many times the server asks MSDP_CLIENT for a terminal type: it stops once a reply repeats
# the one before.
MSDP_CLIENT_TTYPE_REQUESTS = 4

# MSDP_CLIENT's TTYPE IS replies, one per request; the last name repeats.
MSDP_CLIENT_TTYPE_REPLIES = [
    b"\x00ROTS-HARNESS",
    b"\x00XTERM-256COLOR",
    b"\x00MTTS 9",
    b"\x00MTTS 9",
]

# MSDP_CLIENT's CHARSET reply: ACCEPTED, then the one character set the server offers.
MSDP_CLIENT_CHARSET_REPLIES = [b"\x02ISO-8859-1"]

# The variable an MSDP LIST COMMANDS reply sets.
MSDP_COMMANDS_VARIABLE = "COMMANDS"

# The start of the MSDP frame that sets COMMANDS; selecting by it leaves other frames undecoded.
COMMANDS_FRAME_START = (
    bytes([MSDP_VAR]) + MSDP_COMMANDS_VARIABLE.encode("ascii") + bytes([MSDP_VAL])
)

# The server's answer to MSDP LIST COMMANDS.
MSDP_COMMANDS_REPLY = {MSDP_COMMANDS_VARIABLE: ["LIST", "REPORT", "RESET", "SEND", "UNREPORT"]}

# The command that chooses the always MSDP mode, in which every variable is sent unasked.
MSDP_ON_COMMAND = "set msdp on"

# The game's reply when the always MSDP mode is chosen.
MSDP_ON_REPLY = "MSDP mode is now always: your MUD client gets all MSDP data as it changes."

# The command that chooses the off MSDP mode, in which nothing is sent in the game.
MSDP_OFF_COMMAND = "set msdp off"

# The game's reply when the off MSDP mode is chosen.
MSDP_OFF_REPLY = "MSDP mode is now off: your MUD client gets no MSDP data."

# What a player in the standard MSDP mode is told when its client agreed to MSDP but has sent
# neither REPORT nor SEND ten seconds after entering the game (MSDPNoteInGamePulse, protocol.cpp).
NOTHING_REPORTED_HINT = (
    "Your MUD client supports MSDP but has not asked for any data. If its gauges or map stay "
    "empty, type 'set msdp always'; 'set msdp off' stops this message."
)

# What a player in the always MSDP mode is told when its client sends UNREPORT or RESET
# (tell_unreport_ignored, protocol.cpp).
UNREPORT_IGNORED_NOTICE = (
    "Your MUD client asked to stop receiving some MSDP data, but 'set msdp always' sends "
    "everything. Type 'set msdp standard' to let your client choose."
)

# How long a test waits for the standard mode hint: its ten seconds and a margin.
NOTHING_REPORTED_HINT_WAIT_SECONDS = 20.0

# The variable carrying the vnum of the character's room.
ROOM_VNUM_VARIABLE = "ROOM_VNUM"

# The start of the MSDP frame that sets ROOM_VNUM; the server sends one variable per frame.
ROOM_VNUM_FRAME_START = (
    bytes([MSDP_VAR]) + ROOM_VNUM_VARIABLE.encode("ascii") + bytes([MSDP_VAL])
)

# The variable carrying the table that describes the character's room.
ROOM_VARIABLE = "ROOM"

# The start of the MSDP frame that sets ROOM.
ROOM_FRAME_START = bytes([MSDP_VAR]) + ROOM_VARIABLE.encode("ascii") + bytes([MSDP_VAL])

# The room south of ROOM_ARENA_CENTRE (wld/11.wld), which no other scenario names.
ROOM_ARENA_CORRIDOR = 1134

# ROOM's EXITS from ROOM_ARENA_CENTRE: each direction letter with the vnum it leads to, in the
# server's direction order (n, e, s, w), which the legacy list keeps. The north exit leads to the
# Dark Cell, which a human mage cannot see into, so it has no vnum.
ARENA_CENTRE_EXITS = {
    "n": "",
    "e": str(world.ROOM_ARENA_EAST),
    "s": str(ROOM_ARENA_CORRIDOR),
    "w": str(world.ROOM_ARENA_WEST),
}

# The command that walks the mage from ROOM_ARENA_CENTRE into the Dark Cell.
NORTH_COMMAND = "north"

# ROOM in the Dark Cell, which a human mage cannot see: its one exit leads back to the lit arena
# centre, and nothing tells which room the mage is in.
DARK_CELL_ROOM = {"EXITS": {"s": str(world.ROOM_ARENA_CENTRE)}}

# The ROOM_VNUM a player is sent while it cannot see its room.
UNSEEN_ROOM_VNUM = "-1"

# The variable carrying the name of the character's room.
ROOM_NAME_VARIABLE = "ROOM_NAME"

# The name the implementor gives the immortal start room in the room editor: a builder's text
# holding quote marks.
QUOTED_ROOM_NAME = 'The "Quoted" Hall'

# The word in QUOTED_ROOM_NAME that tells its ROOM_NAME frame from the frames before the renaming.
QUOTED_ROOM_NAME_WORD = b"Quoted"

# QUOTED_ROOM_NAME with each quote mark behind a backslash, as the legacy pin expects.
QUOTED_ROOM_NAME_ESCAPED = 'The \\"Quoted\\" Hall'

# What shape room prints once it has read the immortal start room (load_room, shaperom.cpp).
IMMORTAL_START_ROOM_LOADED_REPLY = f"loading room #{world.ROOM_IMMORTAL_START}"

# The start of the room editor's prompt for the room's name (LINECHANGE, shaperom.cpp).
ROOM_NAME_FIELD_PROMPT = "Enter line NAME"

# What /implement prints in place of ROOM_IMPLEMENTED_REPLY when it refuses (implement_room,
# shaperom.cpp).
IMPLEMENT_REFUSALS = ["You may not do that in this zone.", "You have nothing to implement"]

# The command that turns the legacyexits preference on.
LEGACY_EXITS_ON_COMMAND = "set legacyexits on"

# The game's reply when the legacyexits preference turns on.
LEGACY_EXITS_ON_REPLY = "MSDP will now send room exits as a list of room numbers."

# The variable carrying the character's hit points.
HEALTH_VARIABLE = "HEALTH"

# The server's name (MUD_NAME, protocol.h), sent as MSDP SERVER_ID and MSSP NAME.
SERVER_NAME = "Return of the Shadow"

# The MSDP variable holding the server's name.
SERVER_ID_VARIABLE = "SERVER_ID"

# How long a test reads for MSDP frames that must not come: several pulses, each of which runs
# an MSDP update.
MSDP_UPDATES_SECONDS = 2.0

# The MSSP status the server sends once a client accepts MSSP.
SERVER_STATUS = {
    "NAME": [SERVER_NAME],
    "PLAYERS": ["0"],
    "UPTIME": ["0"],
    "CRAWL DELAY": ["-1"],
}

# The control sequence the server sends as text after its empty SB MXP, opening a secure MXP
# channel.
MXP_SECURE_CHANNEL = "\x1b[7z"

# The server's request for the client's MXP version, sent as text after the secure channel opens.
MXP_VERSION_REQUEST = "\x1b[1z<VERSION>\x1b[7z"

# The MXP version request as the session's text shows it, its control sequences removed.
MXP_VERSION_REQUEST_TEXT = "<VERSION>"

# Mudlet's answer to the MXP version request, byte for byte, with a line end on each side.
MUDLET_VERSION_REPLY = b"\n\x1b[1z<VERSION MXP=1.0 CLIENT=Mudlet VERSION=4.19.1>\n"

# The line the server writes once it has read an MXP version reply naming MXP 1.0.
MXP_VERSION_ANNOUNCEMENT = "MXP version 1.0 detected and enabled."

# Seconds the server has to close a connection after a blank line at the email prompt; it closes
# it on the next pass of the game loop.
BLANK_LINE_CLOSE_SECONDS = 4.0

# The telnet option for End of Record, which lets a server mark the end of a prompt.
OPTION_EOR = 25

# The telnet option for Suppress Go-Ahead; a client sends DO SGA to stop GA after prompts.
OPTION_SGA = 3

# The go-ahead command byte, which follows IAC to end a prompt for a client without EOR.
COMMAND_GA = 249

# The end-of-record command byte, which follows IAC to end a prompt for a client that agreed to
# EOR.
COMMAND_EOR = 239

# The options TINTIN_CLIENT accepts when the server offers them. TinTin++ answers the server's
# WILL EOR with DO EOR without a script.
TINTIN_CLIENT_OPTIONS = frozenset(
    (
        OPTION_TTYPE,
        OPTION_ECHO,
        OPTION_NAWS,
        OPTION_CHARSET,
        OPTION_MSDP,
        OPTION_MSSP,
        OPTION_EOR,
    )
)

# TinTin++ 2.02.61 running a script that handles MSDP, as client mappers do; without one it
# refuses MSDP and leaves MSSP unanswered. Its window size stands in for the real terminal's.
TINTIN_CLIENT = TelnetClientProfile(
    name="tintin",
    answers_negotiation=True,
    accepted_options=TINTIN_CLIENT_OPTIONS,
    terminal_types=("TINTIN++", "xterm-256color", "MTTS 2831"),
    window_size=(120, 40),
    charsets=("UTF-8",),
)

# How many times the server asks TINTIN_CLIENT for a terminal type: once for each of its three
# names, and once more for the repeat.
TINTIN_CLIENT_TTYPE_REQUESTS = 4

# The client variables MSDP SEND reports for TINTIN_CLIENT's terminal types. The first terminal
# type becomes CLIENT_NAME, and MTTS 2831 holds the ANSI (1), UTF-8 (4) and 256-colour (8) bits.
# CLIENT_VERSION keeps its default: the MTTS number goes only to the variable's number, and the
# variable is sent as text.
TINTIN_CLIENT_VARIABLES = {
    "CLIENT_NAME": "TINTIN++",
    "CLIENT_VERSION": "Unknown",
    "ANSI_COLORS": "1",
    "XTERM_256_COLORS": "1",
    "UTF_8": "1",
}

# The character sets the server's CHARSET request offers.
SERVER_CHARSETS = ["ISO-8859-1"]

# TINTIN_CLIENT's CHARSET reply: REJECTED, since the server offers no UTF-8.
TINTIN_CLIENT_CHARSET_REPLIES = [bytes([CHARSET_REJECTED])]

# The commands that mark the end of a prompt.
PROMPT_MARKER_COMMANDS = (COMMAND_GA, COMMAND_EOR)

# A protocol client that refuses EOR and, once it asks for suppress-go-ahead, agrees when the
# server answers WILL SGA rather than refusing it.
GO_AHEAD_SUPPRESSING_CLIENT = dataclasses.replace(
    MSDP_CLIENT,
    name="go-ahead-suppressing",
    accepted_options=MSDP_CLIENT.accepted_options | {OPTION_SGA},
)

# The command that opens the text editor on the character's own description.
TEXT_EDITOR_OPEN_COMMAND = "set description"

# The text editor's command that abandons the text and leaves the editor (string_add, modify.cpp).
TEXT_EDITOR_ABORT_COMMAND = "%q"

# The last characters of a prompt: the game prompt's ">", the shaping prompt's "]" and the text
# editor's "] " once its space is stripped.
PROMPT_ENDINGS = (">", "]")

# A command whose reply ends at the in-game prompt.
LOOK_COMMAND = "look"

# The variable an MSDP LIST REPORTABLE_VARIABLES reply sets, and the name REPORT takes for every
# variable that list names.
MSDP_REPORTABLE_VARIABLE = "REPORTABLE_VARIABLES"

# The variable LIST REPORTED_VARIABLES sets: the names the client has reported.
REPORTED_VARIABLES_LIST = "REPORTED_VARIABLES"

# The start of the MSDP frame that sets REPORTABLE_VARIABLES.
REPORTABLE_FRAME_START = (
    bytes([MSDP_VAR]) + MSDP_REPORTABLE_VARIABLE.encode("ascii") + bytes([MSDP_VAL])
)

# The first name in the server's reportable-variables list.
FIRST_REPORTABLE_VARIABLE = "CHARACTER_NAME"

# The leading names the legacy pin expects at the start of the reportable-variables list.
LEADING_REPORTABLE_VARIABLES = ["", FIRST_REPORTABLE_VARIABLE]

# The GUI variable holding the Score button: its label, then the command a click sends.
SCORE_BUTTON_VARIABLE = "BUTTON_3"

# The Score button as the legacy pin expects it, sending help.
SCORE_BUTTON_SENDING_HELP = ["Score", "help"]

# The Score button sending score.
SCORE_BUTTON_SENDING_SCORE = ["Score", "score"]

# The variable holding the opponent's health as a percentage, 0 out of a fight.
OPPONENT_HEALTH_VARIABLE = "OPPONENT_HEALTH"

# The variable the Opponent gauge (GAUGE_5) divides OPPONENT_HEALTH by.
OPPONENT_HEALTH_MAX_VARIABLE = "OPPONENT_HEALTH_MAX"

# Both opponent gauge variables out of a fight.
NO_OPPONENT_VALUE = "0"

# OPPONENT_HEALTH_MAX in a fight: OPPONENT_HEALTH is a percentage.
FIGHTING_OPPONENT_HEALTH_MAX = "100"

# The keyword the mage attacks the hardy target orc by; no other test-world mob answers to it.
HARDY_ORC_KEYWORD = "hardy"

# What the mage reads as it attacks the hardy target orc (do_hit, act_offe.cpp).
MAGE_ATTACKS_HARDY_ORC_REPLY = f"You attack {world.MOB_HARDY_TARGET_ORC_SHORT_DESCRIPTION}!"

# The game hours of anger a player's blow at a mob gives (on_attacked_character,
# char_utils_combat.cpp); do_quit (act_othe.cpp) refuses anyone angry.
ANGER_HOURS = 2


def events_in_direction(game_session: GameSession, direction: TelnetDirection) -> list[TelnetEvent]:
    """Return the session's telnet events in one direction, text included, oldest first."""
    return [
        recorded.event for recorded in game_session.telnet_events if recorded.direction is direction
    ]


def non_text_received_before_email_prompt(game_session: GameSession) -> list[TelnetEvent]:
    """Return the received events other than text that came before the email prompt was complete.

    The prompt is found in the text accumulated across text events, since a read can split it.
    Fails the test when the prompt never arrived.
    """
    prompt = LOGIN_EMAIL_PROMPT.encode("latin-1")
    received_text = bytearray()
    non_text: list[TelnetEvent] = []
    received = events_in_direction(game_session, TelnetDirection.RECEIVED)
    for event in received:
        if isinstance(event, TelnetText):
            received_text.extend(event.data)
            if prompt in received_text:
                return non_text
        else:
            non_text.append(event)

    pytest.fail(
        f"{game_session.character_name}: no {LOGIN_EMAIL_PROMPT!r} among the received text events"
    )


def subnegotiation_payloads(events: Iterable[TelnetEvent], option: int) -> list[bytes]:
    """Return the payloads of the subnegotiations for option, in order."""
    return [
        event.payload
        for event in events
        if isinstance(event, TelnetSubnegotiation) and event.option == option
    ]


def wire_listing(game_session: GameSession) -> str:
    """Return every telnet event other than text, one line each with its direction.

    The listing is an assertion message.
    """
    return "\n".join(
        f"{recorded.direction.value:<8} {describe_event(recorded.event)}"
        for recorded in game_session.telnet_events
        if not isinstance(recorded.event, TelnetText)
    )


def sets_msdp_commands(payload: bytes) -> bool:
    """Return whether an MSDP frame sets the COMMANDS variable."""
    return payload.startswith(COMMANDS_FRAME_START)


def sets_room_vnum(payload: bytes) -> bool:
    """Return whether an MSDP frame sets the ROOM_VNUM variable."""
    return payload.startswith(ROOM_VNUM_FRAME_START)


def sets_room(payload: bytes) -> bool:
    """Return whether an MSDP frame sets the ROOM variable."""
    return payload.startswith(ROOM_FRAME_START)


def sets_reportable_variables(payload: bytes) -> bool:
    """Return whether an MSDP frame sets the REPORTABLE_VARIABLES variable."""
    return payload.startswith(REPORTABLE_FRAME_START)


def frame_start(variable: str) -> bytes:
    """Return the bytes an MSDP frame setting variable starts with."""
    return bytes([MSDP_VAR]) + variable.encode("ascii") + bytes([MSDP_VAL])


def wait_for_ttype_cycle(game_session: GameSession, requests: int) -> None:
    """Wait until the server has asked for a terminal type requests times.

    Fails the test when a request does not arrive.
    """
    for _ in range(requests):
        game_session.expect_subnegotiation(OPTION_TTYPE, matching=is_ttype_send)


def received_prompt_markers(game_session: GameSession) -> list[tuple[str, int]]:
    """Return each received GA or EOR with the text received just before it, oldest first.

    The text has its colour codes and trailing spaces removed. A marker whose previous event is
    not text pairs with "".
    """
    markers: list[tuple[str, int]] = []
    previous_text = ""
    received = events_in_direction(game_session, TelnetDirection.RECEIVED)
    for event in received:
        if isinstance(event, TelnetText):
            previous_text = event.data.decode("latin-1")
        elif isinstance(event, TelnetCommand) and event.command in PROMPT_MARKER_COMMANDS:
            colourless_text = CSI_PATTERN.sub("", previous_text)
            cleaned = colourless_text.rstrip()
            markers.append((cleaned, event.command))
            previous_text = ""
        else:
            previous_text = ""
    return markers


def follows_a_prompt(marker: tuple[str, int]) -> bool:
    """Return whether a marker from received_prompt_markers comes right after a prompt's end."""
    text, _ = marker
    return text.endswith(PROMPT_ENDINGS)


def log_in_and_look(game_session: GameSession) -> None:
    """Log in, send look, read its reply up to the prompt, and read whatever follows the prompt."""
    game_session.login()
    reply = game_session.command(LOOK_COMMAND)
    assert reply.text, wire_listing(game_session)

    # A marker can arrive after the prompt text, in a later read.
    game_session.drain()


def is_ttype_send(payload: bytes) -> bool:
    """Return whether a TTYPE subnegotiation asks for the next terminal type."""
    return payload == TTYPE_SEND_PAYLOAD


def is_empty(payload: bytes) -> bool:
    """Return whether a subnegotiation carries no payload."""
    return payload == b""


def next_msdp_value(game_session: GameSession, variable: str) -> MsdpValue:
    """Claim the oldest unclaimed MSDP frame setting variable and return its value.

    Fails the test when none arrives.
    """
    start = frame_start(variable)
    frame = game_session.expect_subnegotiation(
        OPTION_MSDP, matching=lambda payload: payload.startswith(start)
    )
    variables = decode_msdp(frame.event.payload)
    return variables[variable]


def received_msdp_values(game_session: GameSession, variable: str) -> list[MsdpValue]:
    """Return every value received so far in MSDP frames setting variable, oldest first."""
    start = frame_start(variable)
    received = events_in_direction(game_session, TelnetDirection.RECEIVED)
    payloads = subnegotiation_payloads(received, OPTION_MSDP)
    return [decode_msdp(payload)[variable] for payload in payloads if payload.startswith(start)]


def turn_msdp_on(game_session: GameSession) -> None:
    """Choose the always MSDP mode for the session, asserting the game's reply."""
    reply = game_session.command(MSDP_ON_COMMAND)
    assert MSDP_ON_REPLY in reply.text, reply.text


def report(game_session: GameSession, *variables: str) -> None:
    """Send MSDP REPORT for each of variables, one frame each."""
    for variable in variables:
        game_session.send_msdp("REPORT", variable)


def list_reported_variables(game_session: GameSession) -> MsdpValue:
    """Send MSDP LIST REPORTED_VARIABLES and return the list the server answers."""
    game_session.send_msdp("LIST", REPORTED_VARIABLES_LIST)
    return next_msdp_value(game_session, REPORTED_VARIABLES_LIST)


def name_the_immortal_start_room(implementor: GameSession, room_name: str) -> None:
    """Give the immortal start room room_name in the room editor, implement it and release it."""
    loaded = reply_to(
        implementor,
        f"shape room {world.ROOM_IMMORTAL_START}",
        [IMMORTAL_START_ROOM_LOADED_REPLY, IMMORTAL_START_ROOM_PROMPT],
        settle=EDITOR_SETTLE_SECONDS,
    )
    assert IMMORTAL_START_ROOM_LOADED_REPLY in loaded, loaded
    prompt = reply_to(
        implementor,
        "/1",
        [ROOM_NAME_FIELD_PROMPT, IMMORTAL_START_ROOM_PROMPT],
        settle=EDITOR_SETTLE_SECONDS,
    )
    assert ROOM_NAME_FIELD_PROMPT in prompt, prompt
    reply_to(implementor, room_name, [IMMORTAL_START_ROOM_PROMPT], settle=EDITOR_SETTLE_SECONDS)
    implemented = reply_to(
        implementor,
        "/implement",
        [ROOM_IMPLEMENTED_REPLY, *IMPLEMENT_REFUSALS],
        settle=EDITOR_SETTLE_SECONDS,
    )
    assert ROOM_IMPLEMENTED_REPLY in implemented, implemented
    release_editor(implementor, ROOM_RELEASED_REPLY, settle=EDITOR_SETTLE_SECONDS)


def room_name_after_renaming(server, room_name: str) -> MsdpValue:
    """Rename the implementor's room to room_name, look, and return the ROOM_NAME the look sends.

    The implementor uses an MSDP client reporting ROOM_NAME. room_name must hold
    QUOTED_ROOM_NAME_WORD, which tells the renamed room's frame from the login's.
    """
    implementor = server.login(IMPLEMENTOR.name, client=MSDP_CLIENT)
    report(implementor, ROOM_NAME_VARIABLE)
    name_the_immortal_start_room(implementor, room_name)
    reply = implementor.command(LOOK_COMMAND)
    assert reply.text, wire_listing(implementor)

    start = frame_start(ROOM_NAME_VARIABLE)

    def is_renamed_room_name(payload: bytes) -> bool:
        """Return whether an MSDP frame sets ROOM_NAME to the renamed room's name."""
        return payload.startswith(start) and QUOTED_ROOM_NAME_WORD in payload

    frame = implementor.expect_subnegotiation(OPTION_MSDP, matching=is_renamed_room_name)
    return decode_msdp(frame.event.payload)[ROOM_NAME_VARIABLE]


def start_fight_reporting_opponent_gauge(server) -> tuple[GameSession, GameSession]:
    """Set the mage, reporting the opponent gauge's variables, on the hardy target orc.

    Returns the implementor and the mage; end the fight with end_fight, since a fighting
    character cannot quit. The mage reports both variables, so each arrives once as 0 before the
    attack, and OPPONENT_HEALTH arrives as a percentage after it.

    do_hit (act_offe.cpp) runs one hit(), and every way out of hit() sets both sides fighting: a
    dodge or parry falls through to set_fighting, and a blow calls damage(), which sets them. The
    orc's 900 hit points outlast the blow, and the affect-hours schedule runs no combat round
    after it, so the fight lasts until the orc is purged.
    """
    implementor = server.login(IMPLEMENTOR.name)
    goto(implementor, world.ROOM_ARENA_CENTRE, world.ROOM_ARENA_CENTRE_NAME)
    load_mob(implementor, world.MOB_HARDY_TARGET_ORC, world.MOB_HARDY_TARGET_ORC_SHORT_DESCRIPTION)

    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    gauge_variables = (OPPONENT_HEALTH_VARIABLE, OPPONENT_HEALTH_MAX_VARIABLE)
    report(mage, *gauge_variables)
    for variable in gauge_variables:
        reported = next_msdp_value(mage, variable)
        assert reported == NO_OPPONENT_VALUE, wire_listing(mage)

    attacked = reply_to(
        mage, f"hit {HARDY_ORC_KEYWORD}", [MAGE_ATTACKS_HARDY_ORC_REPLY, TARGET_ABSENT_REPLY]
    )
    assert MAGE_ATTACKS_HARDY_ORC_REPLY in attacked, attacked
    health = next_msdp_value(mage, OPPONENT_HEALTH_VARIABLE)
    full_health = int(FIGHTING_OPPONENT_HEALTH_MAX)
    assert isinstance(health, str) and 1 <= int(health) <= full_health, wire_listing(mage)
    return implementor, mage


def end_fight(server, implementor: GameSession) -> None:
    """Purge the hardy target orc, ending the mage's fight, then run the hours its anger lasts.

    The frames the purge brings stay claimable; the hours only let the mage quit.
    """
    purged = implementor.command(f"purge {HARDY_ORC_KEYWORD}")
    assert purged.contains(PURGED_REPLY), purged.text
    server.advance_hours(ANGER_HOURS + 1)


@pytest.mark.characters(MAGE)
def test_a_silent_client_is_offered_only_ttype(server) -> None:
    """Pins the server offering a client that never answers only DO TTYPE before the email prompt.

    The client answers no negotiation, so the server's other offers, which follow an answer to
    DO TTYPE, never come, and everything the client sends through login is text.
    """
    mage = server.connect(MAGE.name)
    mage.login()
    # The password prompt's WILL ECHO comes after the email prompt and is not an offer.
    before_prompt = non_text_received_before_email_prompt(mage)
    assert before_prompt == [CONNECT_OFFER], wire_listing(mage)

    sent = events_in_direction(mage, TelnetDirection.SENT)
    assert all(isinstance(event, TelnetText) for event in sent), wire_listing(mage)


@pytest.mark.characters(MAGE)
@pytest.mark.xfail(strict=True, raises=AssertionError, reason="MSDP waits for the client's DO")
def test_a_silent_client_with_msdp_on_is_sent_msdp_it_never_agreed_to(server) -> None:
    """Legacy pin: a client that never answers WILL MSDP is sent MSDP frames once msdp is on.

    This becomes a strict xfail when MSDP waits for the client's DO.
    """
    mage = server.login(MAGE.name)
    turn_msdp_on(mage)
    reply = mage.command(LOOK_COMMAND)
    assert reply.text, wire_listing(mage)

    mage.expect_subnegotiation(OPTION_MSDP)


@pytest.mark.characters(MAGE)
def test_a_silent_client_with_msdp_on_is_sent_no_msdp(server) -> None:
    """Fix pin (#616): no MSDP frame reaches a client that never answers WILL MSDP, with msdp on.

    The reads run through several MSDP updates, which run every pulse.
    """
    mage = server.login(MAGE.name)
    turn_msdp_on(mage)
    reply = mage.command(LOOK_COMMAND)
    assert reply.text, wire_listing(mage)
    mage.drain(MSDP_UPDATES_SECONDS)

    received = events_in_direction(mage, TelnetDirection.RECEIVED)
    assert not subnegotiation_payloads(received, OPTION_MSDP), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_is_sent_the_server_id_only_when_it_asks(server) -> None:
    """Fix pin (#616): SERVER_ID arrives only in answer to SEND SERVER_ID at the login prompt.

    The server reads the client's DO MSDP before its second terminal type, so once the last
    terminal type request has arrived, anything sent when MSDP came on has arrived too.
    """
    mage = server.connect(MAGE.name, client=MSDP_CLIENT)
    wait_for_ttype_cycle(mage, MSDP_CLIENT_TTYPE_REQUESTS)
    assert not received_msdp_values(mage, SERVER_ID_VARIABLE), wire_listing(mage)

    mage.send_msdp("SEND", SERVER_ID_VARIABLE)
    server_id = next_msdp_value(mage, SERVER_ID_VARIABLE)
    assert server_id == SERVER_NAME, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_that_never_reports_is_sent_its_health_with_msdp_on(server) -> None:
    """Pins that an MSDP client that never sends REPORT is sent HEALTH after `set msdp on`."""
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    turn_msdp_on(mage)
    health = next_msdp_value(mage, HEALTH_VARIABLE)
    assert isinstance(health, str) and health.isdigit(), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_with_msdp_off_is_sent_no_health_it_reports(server) -> None:
    """Pins that with `set msdp off` an MSDP client reporting HEALTH is sent no HEALTH.

    The reads run through several MSDP updates, which run every pulse.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    reply = mage.command(MSDP_OFF_COMMAND)
    assert MSDP_OFF_REPLY in reply.text, reply.text
    mage.send_msdp("REPORT", HEALTH_VARIABLE)
    reply = mage.command(LOOK_COMMAND)
    assert reply.text, wire_listing(mage)
    mage.drain(MSDP_UPDATES_SECONDS)

    assert not received_msdp_values(mage, HEALTH_VARIABLE), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_is_sent_only_what_it_reports(server) -> None:
    """Fix pin (#624): in the standard mode an MSDP client reporting HEALTH is sent HEALTH alone.

    A new character starts in the standard mode. The reads run through several MSDP updates,
    which run every pulse, and a look, which sends the room to a client reporting it.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    report(mage, HEALTH_VARIABLE)
    health = next_msdp_value(mage, HEALTH_VARIABLE)
    assert isinstance(health, str) and health.isdigit(), wire_listing(mage)

    reply = mage.command(LOOK_COMMAND)
    assert reply.text, wire_listing(mage)
    mage.drain(MSDP_UPDATES_SECONDS)
    received = events_in_direction(mage, TelnetDirection.RECEIVED)
    payloads = subnegotiation_payloads(received, OPTION_MSDP)
    sent_variables: set[str] = set()
    for payload in payloads:
        frame_variables = decode_msdp(payload)
        sent_variables.update(frame_variables)
    assert sent_variables == {HEALTH_VARIABLE}, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_health_reported_at_the_login_screen_arrives_in_the_game(server) -> None:
    """Fix pin (#624): HEALTH reported before login arrives in the game with no further request.

    The server reads the client's DO MSDP before its second terminal type, so once the last
    terminal type request has arrived, MSDP is on. The server answers the LIST COMMANDS sent after
    the REPORT once it has read the REPORT; HEALTH needs a character, so it has not arrived then.
    """
    mage = server.connect(MAGE.name, client=MSDP_CLIENT)
    wait_for_ttype_cycle(mage, MSDP_CLIENT_TTYPE_REQUESTS)
    report(mage, HEALTH_VARIABLE)
    mage.send_msdp("LIST", MSDP_COMMANDS_VARIABLE)
    mage.expect_subnegotiation(OPTION_MSDP, matching=sets_msdp_commands)
    assert not received_msdp_values(mage, HEALTH_VARIABLE), wire_listing(mage)

    mage.login()
    health = next_msdp_value(mage, HEALTH_VARIABLE)
    assert isinstance(health, str) and int(health) > 0, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_new_msdp_client_lists_no_reported_variables(server) -> None:
    """Fix pin (#624): LIST REPORTED_VARIABLES before any REPORT answers an empty array."""
    mage = server.connect(MAGE.name, client=MSDP_CLIENT)
    mage.expect_subnegotiation(OPTION_CHARSET)
    reported = list_reported_variables(mage)
    assert reported == [], wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_report_reportable_variables_reports_the_whole_list_and_unreport_drops_one(server) -> None:
    """Fix pin (#624): REPORT REPORTABLE_VARIABLES reports every name the list holds.

    LIST REPORTED_VARIABLES then answers the reportable list, and after UNREPORT HEALTH the same
    list without HEALTH. Both lists are in the variable table's order.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    mage.send_msdp("LIST", MSDP_REPORTABLE_VARIABLE)
    reportable = next_msdp_value(mage, MSDP_REPORTABLE_VARIABLE)
    assert isinstance(reportable, list) and HEALTH_VARIABLE in reportable, wire_listing(mage)

    report(mage, MSDP_REPORTABLE_VARIABLE)
    reported = list_reported_variables(mage)
    assert reported == reportable, wire_listing(mage)

    mage.send_msdp("UNREPORT", HEALTH_VARIABLE)
    reported = list_reported_variables(mage)
    assert reported == [name for name in reportable if name != HEALTH_VARIABLE], wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_standard_mode_client_that_reports_nothing_is_told_how_to_get_data(server) -> None:
    """Fix pin (#624): ten seconds into the game, the player is told its client asked for no data.

    The MSDP client agrees to MSDP and never sends REPORT or SEND; a new character starts in the
    standard mode.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    hint = mage.expect([NOTHING_REPORTED_HINT], timeout=NOTHING_REPORTED_HINT_WAIT_SECONDS)
    assert NOTHING_REPORTED_HINT in hint, hint


@pytest.mark.characters(MAGE)
def test_unreport_in_the_always_mode_tells_the_player_it_changes_nothing(server) -> None:
    """Fix pin (#624): UNREPORT with `set msdp always` tells the player to choose standard."""
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    turn_msdp_on(mage)
    mage.send_msdp("UNREPORT", HEALTH_VARIABLE)
    notice = mage.expect([UNREPORT_IGNORED_NOTICE])
    assert UNREPORT_IGNORED_NOTICE in notice, notice


@pytest.mark.characters(MAGE)
def test_a_refusing_client_is_offered_every_other_option_and_refuses_each(server) -> None:
    """Pins the server's eight offers, in order, to a client that refuses every option.

    Once the client answers DO TTYPE, even with a refusal, the server offers NAWS, CHARSET, MSDP,
    MSSP, ATCP, MSP and MXP; every negotiation the client sends is a WONT or a DONT.
    """
    mage = server.connect(MAGE.name, client=REFUSING_CLIENT)
    mage.expect_negotiation(DO, OPTION_MXP)
    mage.login()
    received = events_in_direction(mage, TelnetDirection.RECEIVED)
    offers = [
        event
        for event in received
        if isinstance(event, TelnetNegotiation) and event.command in OFFER_COMMANDS
    ]
    # Later offers are the server's WILL MXP after our WONT MXP and its DO TTYPE at game entry.
    assert offers[: len(OFFERS_IN_ORDER)] == OFFERS_IN_ORDER, wire_listing(mage)

    sent = events_in_direction(mage, TelnetDirection.SENT)
    sent_negotiations = [event for event in sent if isinstance(event, TelnetNegotiation)]
    assert sent_negotiations, wire_listing(mage)
    assert all(event.command in REFUSAL_COMMANDS for event in sent_negotiations), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_completes_the_ttype_cycle_and_accepts_iso_8859_1(server) -> None:
    """Pins the server's TTYPE cycle and CHARSET offer with a client that accepts both.

    The server asks for a terminal type four times, stopping once a reply repeats the one before,
    and the client accepts ISO-8859-1, the one character set the server offers.
    """
    mage = server.connect(MAGE.name, client=MSDP_CLIENT)
    mage.expect_subnegotiation(OPTION_CHARSET)
    # Wait for every request: the entry-token login can finish before the cycle does.
    for _ in range(MSDP_CLIENT_TTYPE_REQUESTS):
        mage.expect_subnegotiation(OPTION_TTYPE, matching=is_ttype_send)

    mage.login()
    received = events_in_direction(mage, TelnetDirection.RECEIVED)
    sent = events_in_direction(mage, TelnetDirection.SENT)
    received_ttype_payloads = subnegotiation_payloads(received, OPTION_TTYPE)
    ttype_requests = [
        payload for payload in received_ttype_payloads if payload == TTYPE_SEND_PAYLOAD
    ]
    assert len(ttype_requests) == MSDP_CLIENT_TTYPE_REQUESTS, wire_listing(mage)

    sent_ttype_payloads = subnegotiation_payloads(sent, OPTION_TTYPE)
    assert sent_ttype_payloads == MSDP_CLIENT_TTYPE_REPLIES, wire_listing(mage)

    sent_charset_payloads = subnegotiation_payloads(sent, OPTION_CHARSET)
    assert sent_charset_payloads == MSDP_CLIENT_CHARSET_REPLIES, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_lists_commands_at_the_login_prompt(server) -> None:
    """Pins the server's answer to MSDP LIST COMMANDS sent before the client logs in."""
    mage = server.connect(MAGE.name, client=MSDP_CLIENT)
    mage.expect_subnegotiation(OPTION_CHARSET)
    mage.send_msdp("LIST", "COMMANDS")
    reply = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_msdp_commands)
    variables = decode_msdp(reply.event.payload)
    assert variables == MSDP_COMMANDS_REPLY, wire_listing(mage)


@pytest.mark.characters(MAGE)
# Only the account-menu login reaches the password prompt that sends WILL ECHO.
@pytest.mark.real_login
def test_an_msdp_client_hides_the_password_and_gets_its_room_vnum_in_game(server) -> None:
    """Pins WILL ECHO at the password prompt and, on REPORT, an MSDP frame of the room's vnum."""
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    # The password prompt's WILL ECHO; the wait fails the test when it never arrived.
    mage.expect_negotiation(WILL, OPTION_ECHO)
    report(mage, ROOM_VNUM_VARIABLE)

    room_frame = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room_vnum)
    room_variables = decode_msdp(room_frame.event.payload)
    room_vnum = room_variables[ROOM_VNUM_VARIABLE]
    assert room_vnum == str(world.ROOM_ARENA_CENTRE), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_gets_its_rooms_exits_as_directions_with_room_numbers(server) -> None:
    """Fix pin (#611): ROOM's EXITS gives each exit's letter the vnum of a room the mage can see.

    #611 made an exit into a room too dark to see carry an empty vnum; before it, every exit's did.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    report(mage, ROOM_VARIABLE)

    room_frame = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room)
    room = decode_msdp(room_frame.event.payload)[ROOM_VARIABLE]
    assert room["EXITS"] == ARENA_CENTRE_EXITS, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_legacy_exits_sends_the_rooms_exits_as_a_list_of_room_numbers(server) -> None:
    """Pins ROOM's EXITS under set legacyexits on: the vnums alone, in ROOM_EXITS' order.

    A room the mage cannot see into is an empty entry, keeping the list in step with ROOM_EXITS.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    report(mage, ROOM_VARIABLE)
    mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room)

    reply = mage.command(LEGACY_EXITS_ON_COMMAND)
    assert LEGACY_EXITS_ON_REPLY in reply.text, reply.text

    room_frame = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room)
    room = decode_msdp(room_frame.event.payload)[ROOM_VARIABLE]
    assert room["EXITS"] == list(ARENA_CENTRE_EXITS.values()), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_an_msdp_client_in_a_dark_room_gets_its_exits_but_not_which_room_it_is(server) -> None:
    """Fix pin (#611): in the Dark Cell ROOM holds only EXITS, and ROOM_VNUM is the unseen -1.

    #611 made a dark room send its exits and hide which room it is; before it, the room's name and
    number were sent with no exits.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    report(mage, ROOM_VARIABLE, ROOM_VNUM_VARIABLE)
    # The arena centre's own frames, claimed so the waits below take the Dark Cell's.
    mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room)
    mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room_vnum)

    mage.command(NORTH_COMMAND)

    room_frame = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room)
    room = decode_msdp(room_frame.event.payload)[ROOM_VARIABLE]
    assert room == DARK_CELL_ROOM, wire_listing(mage)
    vnum_frame = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_room_vnum)
    room_vnum = decode_msdp(vnum_frame.event.payload)[ROOM_VNUM_VARIABLE]
    assert room_vnum == UNSEEN_ROOM_VNUM, wire_listing(mage)


@pytest.mark.characters(IMPLEMENTOR)
@pytest.mark.xfail(strict=True, raises=AssertionError, reason="MSDP values are sent as they are")
def test_a_room_name_with_a_quote_reaches_an_msdp_client_escaped(server) -> None:
    """Legacy pin: a room name holding quote marks reaches an MSDP client with each one escaped.

    The implementor names its room in the room editor, and ROOM_NAME carries a backslash before
    each quote mark. This becomes a strict xfail when MSDP values are sent as they are.
    """
    room_name = room_name_after_renaming(server, QUOTED_ROOM_NAME)
    assert room_name == QUOTED_ROOM_NAME_ESCAPED


@pytest.mark.characters(IMPLEMENTOR)
def test_a_room_name_with_a_quote_reaches_an_msdp_client_as_it_is(server) -> None:
    """Fix pin (#619): a room name holding quote marks reaches an MSDP client as it was written.

    The implementor names its room in the room editor, and ROOM_NAME carries the quote marks with
    no backslash before them.
    """
    room_name = room_name_after_renaming(server, QUOTED_ROOM_NAME)
    assert room_name == QUOTED_ROOM_NAME


@pytest.mark.characters(MAGE)
def test_a_full_client_receives_mssp_and_the_mxp_acknowledgement(server) -> None:
    """Pins the MSSP status and the MXP acknowledgement a client accepting every option receives.

    The acknowledgement is an empty SB MXP followed, as text, by the sequence opening a secure MXP
    channel.
    """
    mage = server.connect(MAGE.name, client=FULL_CLIENT)
    status = mage.expect_subnegotiation(OPTION_MSSP)
    fields = decode_mssp(status.event.payload)
    assert fields == SERVER_STATUS, wire_listing(mage)

    # The empty SB MXP that acknowledges WILL MXP; the wait fails the test when it never arrived.
    mage.expect_subnegotiation(OPTION_MXP, matching=is_empty)
    mage.login()
    assert MXP_SECURE_CHANNEL in mage.everything_raw, wire_listing(mage)


def connect_at_the_email_prompt_with_mxp(server) -> GameSession:
    """Connect MAGE as FULL_CLIENT and read up to the email prompt, MXP switched on.

    Asserts the server asked for the client's MXP version.
    """
    mage = server.connect(MAGE.name, client=FULL_CLIENT)
    mage.expect_subnegotiation(OPTION_MXP, matching=is_empty)
    # The prompt and the request may arrive in either order, and expect reads all unread text.
    seen = mage.expect([LOGIN_EMAIL_PROMPT, MXP_VERSION_REQUEST_TEXT])
    for marker in (LOGIN_EMAIL_PROMPT, MXP_VERSION_REQUEST_TEXT):
        if marker not in seen:
            seen += mage.expect([marker])
    assert MXP_VERSION_REQUEST in mage.everything_raw, wire_listing(mage)
    return mage


@pytest.mark.characters(MAGE)
def test_a_mudlet_version_reply_at_the_email_prompt_keeps_the_connection(server) -> None:
    """Fix pin (#636): Mudlet's MXP version reply at the email prompt is read, not typed.

    #636 made the server ask for the MXP version and drop the line ends around the reply; before
    it, a reply's line end at the email prompt was a blank line, which closes the connection.
    """
    mage = connect_at_the_email_prompt_with_mxp(server)

    mage.send_bytes(MUDLET_VERSION_REPLY)

    mage.expect([MXP_VERSION_ANNOUNCEMENT])
    assert not closes_within(mage, BLANK_LINE_CLOSE_SECONDS), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_mudlet_version_reply_split_after_its_first_line_end_keeps_the_connection(server) -> None:
    """Pins that a reply whose leading line end arrives alone is still read, not typed.

    The line end is sent, the server given time to read it by itself, then the rest is sent.
    """
    mage = connect_at_the_email_prompt_with_mxp(server)

    mage.send_bytes(MUDLET_VERSION_REPLY[:1])
    assert not closes_within(mage, BLANK_LINE_CLOSE_SECONDS), wire_listing(mage)
    mage.send_bytes(MUDLET_VERSION_REPLY[1:])

    mage.expect([MXP_VERSION_ANNOUNCEMENT])
    assert not closes_within(mage, BLANK_LINE_CLOSE_SECONDS), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_tintin_client_is_identified_from_its_terminal_types(server) -> None:
    """Legacy pin: the client variables the server takes from TinTin++'s terminal types.

    CLIENT_VERSION stays Unknown. This becomes a strict xfail when the server reads more of MTTS.
    """
    mage = server.connect(MAGE.name, client=TINTIN_CLIENT)
    wait_for_ttype_cycle(mage, TINTIN_CLIENT_TTYPE_REQUESTS)
    mage.login()

    reported: dict[str, object] = {}
    for variable in TINTIN_CLIENT_VARIABLES:
        mage.send_msdp("SEND", variable)
        start = frame_start(variable)
        frame = mage.expect_subnegotiation(
            OPTION_MSDP, matching=lambda payload, start=start: payload.startswith(start)
        )
        decoded = decode_msdp(frame.event.payload)
        reported.update(decoded)

    assert reported == TINTIN_CLIENT_VARIABLES, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_tintin_client_rejects_the_servers_only_character_set(server) -> None:
    """Legacy pin: the server offers only ISO-8859-1, and TinTin++ rejects it.

    This becomes a strict xfail when the server offers UTF-8.
    """
    mage = server.connect(MAGE.name, client=TINTIN_CLIENT)
    request = mage.expect_subnegotiation(OPTION_CHARSET)
    charsets = decode_charset_request(request.event.payload)
    assert charsets == SERVER_CHARSETS, wire_listing(mage)

    mage.login()
    sent = events_in_direction(mage, TelnetDirection.SENT)
    sent_charset_payloads = subnegotiation_payloads(sent, OPTION_CHARSET)
    assert sent_charset_payloads == TINTIN_CLIENT_CHARSET_REPLIES, wire_listing(mage)


@pytest.mark.characters(MAGE)
@pytest.mark.xfail(
    strict=True,
    raises=AssertionError,
    reason="the server offers EOR and ends each prompt with EOR or GA",
)
def test_a_tintin_client_gets_no_end_of_prompt_marker(server) -> None:
    """Legacy pin: the server neither offers EOR nor ends any prompt with GA or EOR.

    Checked through login and the prompt after an in-game command. This becomes a strict xfail
    when the server marks its prompts.
    """
    mage = server.connect(MAGE.name, client=TINTIN_CLIENT)
    mage.login()
    reply = mage.command(LOOK_COMMAND)
    assert reply.text, wire_listing(mage)

    received = events_in_direction(mage, TelnetDirection.RECEIVED)
    eor_offers = [
        event
        for event in received
        if isinstance(event, TelnetNegotiation) and event.option == OPTION_EOR
    ]
    assert not eor_offers, wire_listing(mage)

    prompt_markers = [
        event
        for event in received
        if isinstance(event, TelnetCommand) and event.command in PROMPT_MARKER_COMMANDS
    ]
    assert not prompt_markers, wire_listing(mage)


@pytest.mark.characters(MAGE)
@pytest.mark.xfail(
    strict=True,
    raises=AssertionError,
    reason="the reportable-variables list holds only real names, CHARACTER_NAME first",
)
def test_a_tintin_clients_reportable_variables_list_starts_with_an_empty_name(server) -> None:
    """Legacy pin: MSDP LIST REPORTABLE_VARIABLES answers an array whose first name is empty.

    This becomes a strict xfail when the list holds only real names.
    """
    mage = server.connect(MAGE.name, client=TINTIN_CLIENT)
    mage.expect_subnegotiation(OPTION_CHARSET)
    mage.send_msdp("LIST", MSDP_REPORTABLE_VARIABLE)
    reply = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_reportable_variables)
    variables = decode_msdp(reply.event.payload)
    names = variables[MSDP_REPORTABLE_VARIABLE]
    leading_names = names[: len(LEADING_REPORTABLE_VARIABLES)]
    assert leading_names == LEADING_REPORTABLE_VARIABLES, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_tintin_clients_reportable_variables_list_holds_only_real_names(server) -> None:
    """Pins MSDP LIST REPORTABLE_VARIABLES answering an array of real names, CHARACTER_NAME first."""
    mage = server.connect(MAGE.name, client=TINTIN_CLIENT)
    mage.expect_subnegotiation(OPTION_CHARSET)
    mage.send_msdp("LIST", MSDP_REPORTABLE_VARIABLE)
    reply = mage.expect_subnegotiation(OPTION_MSDP, matching=sets_reportable_variables)
    variables = decode_msdp(reply.event.payload)
    names = variables[MSDP_REPORTABLE_VARIABLE]
    assert names[0] == FIRST_REPORTABLE_VARIABLE, wire_listing(mage)
    assert "" not in names, wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_client_that_agrees_to_eor_gets_eor_after_each_prompt(server) -> None:
    """Pins IAC EOR, offered and agreed, after every prompt a TinTin++ client receives."""
    mage = server.connect(MAGE.name, client=TINTIN_CLIENT)
    mage.expect_negotiation(WILL, OPTION_EOR)
    log_in_and_look(mage)
    markers = received_prompt_markers(mage)
    assert markers, wire_listing(mage)
    assert all(command == COMMAND_EOR for _, command in markers), wire_listing(mage)
    assert all(follows_a_prompt(marker) for marker in markers), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_client_that_refuses_eor_gets_ga_after_each_prompt(server) -> None:
    """Pins IAC GA after every prompt a client that refused EOR receives."""
    mage = server.connect(MAGE.name, client=MSDP_CLIENT)
    log_in_and_look(mage)
    markers = received_prompt_markers(mage)
    assert markers, wire_listing(mage)
    assert all(command == COMMAND_GA for _, command in markers), wire_listing(mage)
    assert all(follows_a_prompt(marker) for marker in markers), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_silent_client_gets_ga_after_each_prompt(server) -> None:
    """Pins IAC GA after every prompt a client that never answers negotiation receives."""
    mage = server.connect(MAGE.name)
    log_in_and_look(mage)
    markers = received_prompt_markers(mage)
    assert markers, wire_listing(mage)
    assert all(command == COMMAND_GA for _, command in markers), wire_listing(mage)
    assert all(follows_a_prompt(marker) for marker in markers), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_client_that_suppresses_go_ahead_gets_no_prompt_marker(server) -> None:
    """Pins WILL SGA in answer to DO SGA, and no GA or EOR after any prompt from then on."""
    mage = server.connect(MAGE.name, client=GO_AHEAD_SUPPRESSING_CLIENT)
    mage.send_negotiation(DO, OPTION_SGA)
    mage.expect_negotiation(WILL, OPTION_SGA)
    log_in_and_look(mage)
    assert not received_prompt_markers(mage), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_client_that_turns_eor_off_gets_ga_again(server) -> None:
    """Pins WONT EOR in answer to DONT EOR, and IAC GA after the prompts that follow."""
    mage = server.connect(MAGE.name, client=TINTIN_CLIENT)
    log_in_and_look(mage)
    mage.send_negotiation(DONT, OPTION_EOR)
    mage.expect_negotiation(WONT, OPTION_EOR)
    reply = mage.command(LOOK_COMMAND)
    assert reply.text, wire_listing(mage)

    mage.drain()
    markers = received_prompt_markers(mage)
    assert markers, wire_listing(mage)
    assert markers[-1][1] == COMMAND_GA, wire_listing(mage)
    assert follows_a_prompt(markers[-1]), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_a_client_that_stops_suppressing_go_ahead_gets_ga_again(server) -> None:
    """Pins WONT SGA in answer to DONT SGA, and IAC GA after the prompts that follow."""
    mage = server.connect(MAGE.name, client=GO_AHEAD_SUPPRESSING_CLIENT)
    mage.send_negotiation(DO, OPTION_SGA)
    mage.expect_negotiation(WILL, OPTION_SGA)
    log_in_and_look(mage)
    mage.send_negotiation(DONT, OPTION_SGA)
    mage.expect_negotiation(WONT, OPTION_SGA)
    reply = mage.command(LOOK_COMMAND)
    assert reply.text, wire_listing(mage)

    mage.drain()
    markers = received_prompt_markers(mage)
    assert markers, wire_listing(mage)
    assert markers[-1][1] == COMMAND_GA, wire_listing(mage)
    assert follows_a_prompt(markers[-1]), wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_the_text_editor_prompt_is_followed_by_ga(server) -> None:
    """Pins IAC GA after the text editor's prompt, which `set description` opens."""
    mage = server.connect(MAGE.name, client=MSDP_CLIENT)
    mage.login()
    reply_to(mage, TEXT_EDITOR_OPEN_COMMAND, [TEXT_EDITOR_PROMPT])
    editor_prompt = TEXT_EDITOR_PROMPT.rstrip()
    markers = received_prompt_markers(mage)
    editor_markers = [marker for marker in markers if marker[0].endswith(editor_prompt)]
    # Leave the editor first, so the test ends at the game prompt whatever the assertions find.
    mage.command(TEXT_EDITOR_ABORT_COMMAND)
    assert editor_markers, wire_listing(mage)
    assert all(command == COMMAND_GA for _, command in editor_markers), wire_listing(mage)


@pytest.mark.characters(MAGE)
@pytest.mark.xfail(strict=True, raises=AssertionError, reason="the Score button sends score")
def test_the_score_button_sends_help(server) -> None:
    """Legacy pin: MSDP SEND BUTTON_3 answers the Score button with help as its command.

    This becomes a strict xfail when the button sends score.
    """
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    mage.send_msdp("SEND", SCORE_BUTTON_VARIABLE)
    button = next_msdp_value(mage, SCORE_BUTTON_VARIABLE)
    assert button == SCORE_BUTTON_SENDING_HELP, wire_listing(mage)


@pytest.mark.characters(IMPLEMENTOR, MAGE)
@pytest.mark.schedule("affect-hours")
@pytest.mark.xfail(
    strict=True, raises=AssertionError, reason="OPPONENT_HEALTH_MAX is 100 in a fight"
)
def test_the_opponent_gauge_has_no_maximum_in_a_fight(server) -> None:
    """Legacy pin: OPPONENT_HEALTH_MAX stays at the 0 it reported with while the mage fights.

    This becomes a strict xfail when the maximum is 100 in a fight.
    """
    implementor, mage = start_fight_reporting_opponent_gauge(server)
    # A maximum set in the fight would come in the same update as OPPONENT_HEALTH; read on through
    # a few more updates.
    mage.drain()
    maximums = received_msdp_values(mage, OPPONENT_HEALTH_MAX_VARIABLE)
    end_fight(server, implementor)
    assert maximums == [NO_OPPONENT_VALUE], wire_listing(mage)


@pytest.mark.characters(MAGE)
def test_the_score_button_sends_score(server) -> None:
    """Fix pin (#590): MSDP SEND BUTTON_3 answers the Score button with score as its command."""
    mage = server.login(MAGE.name, client=MSDP_CLIENT)
    mage.send_msdp("SEND", SCORE_BUTTON_VARIABLE)
    button = next_msdp_value(mage, SCORE_BUTTON_VARIABLE)
    assert button == SCORE_BUTTON_SENDING_SCORE, wire_listing(mage)


@pytest.mark.characters(IMPLEMENTOR, MAGE)
@pytest.mark.schedule("affect-hours")
def test_the_opponent_gauge_maximum_is_100_in_a_fight_and_0_after(server) -> None:
    """Fix pin (#590): OPPONENT_HEALTH_MAX is 100 while the mage fights and 0 once the fight ends.

    The end of the fight sends both opponent gauge variables as 0.
    """
    implementor, mage = start_fight_reporting_opponent_gauge(server)
    # The maximum comes in the same update as OPPONENT_HEALTH; read on through a few more updates.
    mage.drain()
    fighting_maximums = received_msdp_values(mage, OPPONENT_HEALTH_MAX_VARIABLE)
    end_fight(server, implementor)
    mage.drain()
    expected_maximums = [NO_OPPONENT_VALUE, FIGHTING_OPPONENT_HEALTH_MAX]
    assert fighting_maximums == expected_maximums, wire_listing(mage)

    maximums = received_msdp_values(mage, OPPONENT_HEALTH_MAX_VARIABLE)
    assert maximums == [*fighting_maximums, NO_OPPONENT_VALUE], wire_listing(mage)
    healths = received_msdp_values(mage, OPPONENT_HEALTH_VARIABLE)
    assert healths[-1] == NO_OPPONENT_VALUE, wire_listing(mage)
