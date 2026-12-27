"""Unit tests for rots_harness.saved_files, against account folders written to a temporary lib."""

from __future__ import annotations

import json
from pathlib import Path

import pytest

from rots_harness import world
from rots_harness.characters import HARNESS_EMAIL, Character
from rots_harness.saved_files import (
    ALLOWED_ON_EVERY_PATH,
    CARRIED_WEAR_POSITION,
    CHARACTER_FILE_KINDS,
    HARNESS_ACCOUNT_FILE,
    HARNESS_ACCOUNT_FOLDER,
    HEAD_WEAR_POSITION,
    account_file,
    flattened,
    folder_of_account,
    read_saved_character,
    record_of_account,
    saved_load_room,
    saved_player_id,
    saved_wear_positions,
    stored_account,
    unexplained_differences,
)

# The character whose saved files the tests write.
WEARER = Character(
    name="Testwearer", race="human", sex="male", level=20, load_room=world.ROOM_ARENA_CENTRE, class_name="warrior"
)
# Where the repository keeps the game's headers.
SOURCE_DIRECTORY = Path(__file__).resolve().parents[3] / "src"


def write_json(path: Path, record: dict) -> None:
    """Write record to path as JSON, making its folders."""
    path.parent.mkdir(parents=True, exist_ok=True)
    record_text = json.dumps(record)
    path.write_text(record_text, encoding="utf-8")


def test_the_harness_account_folder_is_the_harness_emails() -> None:
    assert HARNESS_ACCOUNT_FOLDER == f"accounts/F-J/{HARNESS_EMAIL}"
    assert HARNESS_ACCOUNT_FILE == f"accounts/F-J/{HARNESS_EMAIL}/account.json"


def test_stored_account_reads_the_harness_account_record(tmp_path: Path) -> None:
    write_json(tmp_path / HARNESS_ACCOUNT_FILE, {"roster_sort": "level"})
    assert stored_account(tmp_path) == {"roster_sort": "level"}


def test_account_record_reads_the_record_of_the_account_in_any_letter_range(tmp_path: Path) -> None:
    folder = tmp_path / "accounts" / "K-O" / "other@example.com"
    write_json(folder / "account.json", {"account_name": "other"})
    write_json(tmp_path / HARNESS_ACCOUNT_FILE, {"account_name": "harness"})
    assert folder_of_account(tmp_path, "other@example.com") == folder
    assert record_of_account(tmp_path, "other@example.com") == {"account_name": "other"}


def test_account_folder_fails_naming_the_email_when_there_is_none(tmp_path: Path) -> None:
    with pytest.raises(AssertionError, match="expected one folder for other@example.com"):
        folder_of_account(tmp_path, "other@example.com")


def test_account_file_finds_the_one_file_in_any_account_folder(tmp_path: Path) -> None:
    saved_path = tmp_path / "accounts" / "K-O" / "other@example.com" / "testwearer.objects.json"
    write_json(saved_path, {"objects": []})
    assert account_file(tmp_path, WEARER.name, "objects") == saved_path


def test_account_file_fails_naming_the_file_when_there_is_none_or_two(tmp_path: Path) -> None:
    with pytest.raises(AssertionError, match="expected one testwearer.character.json"):
        account_file(tmp_path, WEARER.name, "character")
    write_json(tmp_path / HARNESS_ACCOUNT_FOLDER / "testwearer.character.json", {})
    write_json(tmp_path / "accounts" / "K-O" / "other@example.com" / "testwearer.character.json", {})
    with pytest.raises(AssertionError, match="expected one testwearer.character.json"):
        account_file(tmp_path, WEARER.name, "character")


def test_saved_wear_positions_map_each_vnum_to_its_wear_position(tmp_path: Path) -> None:
    objects = [
        {"item_number": world.OBJECT_LEATHER_CAP, "wear_pos": HEAD_WEAR_POSITION},
        {"item_number": world.OBJECT_LEATHER_BAG, "wear_pos": CARRIED_WEAR_POSITION},
    ]
    write_json(tmp_path / HARNESS_ACCOUNT_FOLDER / "testwearer.objects.json", {"objects": objects})
    assert saved_wear_positions(tmp_path, WEARER.name) == {
        world.OBJECT_LEATHER_CAP: HEAD_WEAR_POSITION,
        world.OBJECT_LEATHER_BAG: CARRIED_WEAR_POSITION,
    }


def test_the_wear_positions_are_the_headers() -> None:
    structs_text = (SOURCE_DIRECTORY / "structs.h").read_text(encoding="latin-1")
    assert f"inline constexpr int WEAR_HEAD = {HEAD_WEAR_POSITION};" in structs_text
    assert f"inline constexpr int MAX_WEAR = {CARRIED_WEAR_POSITION};" in structs_text


@pytest.mark.parametrize("kind", CHARACTER_FILE_KINDS)
def test_each_character_file_kind_is_a_saved_file_ending(kind: str) -> None:
    endings_path = SOURCE_DIRECTORY / "storage_keys" / "include" / "rots" / "storage_keys" / "player_paths.h"
    endings_source = endings_path.read_text(encoding="utf-8")
    assert f'_SUFFIX[] = ".{kind}.json";' in endings_source, f"no .{kind}.json in {endings_path}"


def test_the_load_room_and_player_id_come_from_the_character_file(tmp_path: Path) -> None:
    record = {"state": {"load_room": 1130}, "identity": {"idnum": 42}}
    write_json(tmp_path / HARNESS_ACCOUNT_FOLDER / "testwearer.character.json", record)
    assert saved_load_room(tmp_path, WEARER.name) == 1130
    assert saved_player_id(tmp_path, WEARER.name) == 42


def write_saved_character(lib_dir: Path, gold: int, last_logon: int) -> None:
    """Write WEARER's three files and its account's record, saved with gold at last_logon."""
    folder = lib_dir / HARNESS_ACCOUNT_FOLDER
    write_json(folder / "testwearer.character.json", {"gold": gold, "timers": {"last_logon": last_logon}})
    followers = [{"fol_vnum": 2706}, {"fol_vnum": 2700}]
    write_json(folder / "testwearer.objects.json", {"objects": [], "followers": followers})
    write_json(folder / "testwearer.exploits.json", {"records": []})
    write_json(lib_dir / HARNESS_ACCOUNT_FILE, {"preferences": {"flags": ["echo"]}})


def test_read_saved_character_reads_each_file_and_the_accounts_preferences(tmp_path: Path) -> None:
    write_saved_character(tmp_path, gold=5, last_logon=1)
    saved = read_saved_character(tmp_path, WEARER.name)
    assert saved.character["gold"] == 5
    assert [follower["fol_vnum"] for follower in saved.objects["followers"]] == [2700, 2706], "sorted followers"
    assert (saved.exploits, saved.preferences) == ({"records": []}, {"flags": ["echo"]})


def test_flattened_keys_each_leaf_by_its_path() -> None:
    assert flattened({"points": {"gold": 5}, "items": [7, 8]}) == {
        ("points", "gold"): 5,
        ("items", "0"): 7,
        ("items", "1"): 8,
    }


def test_unexplained_differences_leave_out_only_the_allowed_paths(tmp_path: Path) -> None:
    write_saved_character(tmp_path / "first", gold=5, last_logon=1)
    write_saved_character(tmp_path / "second", gold=6, last_logon=2)
    first = read_saved_character(tmp_path / "first", WEARER.name)
    second = read_saved_character(tmp_path / "second", WEARER.name)
    assert unexplained_differences(first, second, ALLOWED_ON_EVERY_PATH) == ["character.gold: 5 -> 6"]
    assert len(unexplained_differences(first, second, ())) == 2
    assert unexplained_differences(first, first, ()) == []
