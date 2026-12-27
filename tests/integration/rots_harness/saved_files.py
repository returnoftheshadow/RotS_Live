"""Reads what the test server saved under its lib's accounts folder.

The account layer keeps one folder per account, accounts/<letter range>/<email>, holding the
account's record and each linked character's files (account_management_stored_paths.cpp). Each
reader takes the test's lib folder (server.lib_dir) and reads the file as the server last wrote it; nothing
waits for a save. Two saves of one character compare field by field with unexplained_differences.
"""

from __future__ import annotations

import json
from collections.abc import Iterable
from pathlib import Path
from typing import NamedTuple

from rots_harness.characters import HARNESS_EMAIL

# The harness account's folder in the lib, as rotstool writes it for the account layer
# (account_file_path_from_email, account_management_stored_paths.cpp).
HARNESS_ACCOUNT_FOLDER = f"accounts/F-J/{HARNESS_EMAIL}"
# The harness account's record in that folder.
HARNESS_ACCOUNT_FILE = f"{HARNESS_ACCOUNT_FOLDER}/account.json"
# The kinds of file account storage keeps for each linked character, as account_file's kind
# (account_management_stored_paths.cpp).
CHARACTER_FILE_KINDS = ("character", "objects", "exploits")
# The wear position a saved object records for the head (WEAR_HEAD, src/structs.h).
HEAD_WEAR_POSITION = 6
# The wear position a saved object records when it is carried rather than worn (MAX_WEAR,
# src/structs.h).
CARRIED_WEAR_POSITION = 22


def stored_account(lib_dir: Path) -> dict:
    """Return the harness account's record, HARNESS_ACCOUNT_FILE, parsed.

    FileNotFoundError passes through when the record does not exist, and json.JSONDecodeError when
    it is not JSON.
    """
    record_text = (lib_dir / HARNESS_ACCOUNT_FILE).read_text(encoding="utf-8")
    return json.loads(record_text)


def folder_of_account(lib_dir: Path, email: str) -> Path:
    """Return the folder of the account registered as email, which is given in lower case.

    Looks under every letter range and asserts exactly one such folder exists.
    """
    matches = (lib_dir / "accounts").glob(f"*/{email}")
    folders = sorted(matches)
    assert len(folders) == 1, f"expected one folder for {email} under accounts: {folders}"
    return folders[0]


def record_of_account(lib_dir: Path, email: str) -> dict:
    """Return the account.json of the account registered as email, found as folder_of_account does.

    FileNotFoundError passes through when the folder has no record, and json.JSONDecodeError when
    it is not JSON.
    """
    record_path = folder_of_account(lib_dir, email) / "account.json"
    record_text = record_path.read_text(encoding="utf-8")
    return json.loads(record_text)


def account_file(lib_dir: Path, character_name: str, kind: str) -> Path:
    """Return the path of the character's <lowercased name>.<kind>.json.

    kind is one of CHARACTER_FILE_KINDS. Looks in every account folder and asserts exactly one
    such file exists.
    """
    file_name = f"{character_name.lower()}.{kind}.json"
    matches = (lib_dir / "accounts").glob(f"*/*/{file_name}")
    paths = sorted(matches)
    assert len(paths) == 1, f"expected one {file_name} under accounts: {paths}"
    return paths[0]


def saved_wear_positions(lib_dir: Path, character_name: str) -> dict[int, int]:
    """Return each object vnum in the character's saved objects file, with its saved wear position.

    The file is found as account_file finds it. An object saved twice keeps its last position.
    json.JSONDecodeError passes through when the file is not JSON, and KeyError when it lacks the
    objects list or an entry lacks item_number or wear_pos.
    """
    objects_path = account_file(lib_dir, character_name, "objects")
    saved_text = objects_path.read_text(encoding="utf-8")
    saved = json.loads(saved_text)
    return {entry["item_number"]: entry["wear_pos"] for entry in saved["objects"]}


def saved_load_room(lib_dir: Path, character_name: str) -> int:
    """Return the room number the character's saved file brings them back to.

    The file is found as account_file finds it.
    """
    saved_text = account_file(lib_dir, character_name, "character").read_text(encoding="latin-1")
    return json.loads(saved_text)["state"]["load_room"]


def saved_player_id(lib_dir: Path, character_name: str) -> int:
    """Return the player ID in the character's saved file, found as account_file finds it."""
    saved_text = account_file(lib_dir, character_name, "character").read_text(encoding="latin-1")
    return json.loads(saved_text)["identity"]["idnum"]


class SavedCharacter(NamedTuple):
    """One character's saved files and its account's preferences, parsed, as one save left them."""

    # <name>.character.json.
    character: dict
    # <name>.objects.json.
    objects: dict
    # <name>.exploits.json.
    exploits: dict
    # The preferences account.json holds for the account (ppc_read_from_character).
    preferences: dict


class AllowedDifference(NamedTuple):
    """A saved field that may differ between two saves of an unchanged character, and why."""

    # The SavedCharacter field, then the keys down to the value, such as ("character", "timers").
    path: tuple[str, ...]
    # The code that changes it, so a reader can check the allowance.
    reason: str


# Fields every save writes from the clock, so two saves of an unchanged character differ in them.
ALLOWED_ON_EVERY_PATH = (
    AllowedDifference(("character", "timers", "last_logon"), "char_to_store (db.cpp) stamps every save"),
    AllowedDifference(("character", "timers", "played_seconds"), "char_to_store adds the time since login"),
    AllowedDifference(("objects", "rent", "time"), "Crash_crashsave and Crash_rentsave (objsave.cpp) stamp it"),
)


def read_saved_character(lib_dir: Path, name: str) -> SavedCharacter:
    """Return the character's three saved files and its account's preferences, parsed."""
    files = {}
    for kind in ("character", "objects", "exploits"):
        # The game writes an accented letter as the one Latin-1 byte the player typed
        # (escape_json_string, json_utils.cpp), which is not valid UTF-8.
        saved_text = account_file(lib_dir, name, kind).read_text(encoding="latin-1")
        files[kind] = json.loads(saved_text)

    account_text = (lib_dir / HARNESS_ACCOUNT_FILE).read_text(encoding="utf-8")
    preferences = json.loads(account_text)["preferences"]
    # Each login adds the saved followers in file order at the head of the list (add_follower,
    # handler.cpp), so the next save lists them reversed: only which followers there are counts.
    files["objects"]["followers"].sort(key=json.dumps)
    return SavedCharacter(files["character"], files["objects"], files["exploits"], preferences)


def flattened(value: object, path: tuple[str, ...] = ()) -> dict[tuple[str, ...], object]:
    """Return every leaf of a parsed JSON value keyed by its path; list positions become keys."""
    if isinstance(value, dict):
        children = value.items()
    elif isinstance(value, (list, tuple)):
        children = ((str(index), child) for index, child in enumerate(value))
    else:
        return {path: value}

    leaves: dict[tuple[str, ...], object] = {}
    for key, child in children:
        child_leaves = flattened(child, (*path, key))
        leaves.update(child_leaves)

    return leaves


def unexplained_differences(
    first: SavedCharacter, second: SavedCharacter, allowed: Iterable[AllowedDifference]
) -> list[str]:
    """Return 'path: first -> second' for each leaf that differs and no allowance covers."""
    allowed_paths = {difference.path for difference in allowed}
    first_fields = first._asdict()
    second_fields = second._asdict()
    first_leaves = flattened(first_fields)
    second_leaves = flattened(second_fields)
    differing = sorted(
        path
        for path in first_leaves.keys() | second_leaves.keys()
        if first_leaves.get(path) != second_leaves.get(path)
    )
    return [
        f"{'.'.join(path)}: {first_leaves.get(path)!r} -> {second_leaves.get(path)!r}"
        for path in differing
        if path not in allowed_paths
    ]
