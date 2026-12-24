#!/usr/bin/env python3

import contextlib
import datetime
import importlib.util
import io
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from unittest import mock


MODULE_PATH = Path(__file__).resolve().parent / "deploy.py"
SPEC = importlib.util.spec_from_file_location("deploy", MODULE_PATH)
deploy = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
sys.modules["deploy"] = deploy
sys.dont_write_bytecode = True
SPEC.loader.exec_module(deploy)

TEST_ENV = deploy.ENVS["zzz-forge-test"]
SERVER = deploy.Server("someone", "example.org", 2222)


# ---------------------------------------------------------------------------------------------
# Environments and arguments
# ---------------------------------------------------------------------------------------------


class EnvTableTest(unittest.TestCase):
    def test_every_env_dir_passes_the_remote_path_guard(self) -> None:
        for env in deploy.ENVS.values():
            self.assertEqual(deploy.port_dir(env), f"/rots/{env.dir_name}")

    def test_only_the_4k_envs_turn_big_brother_off(self) -> None:
        with_edit = sorted(name for name, env in deploy.ENVS.items() if deploy.BIG_BROTHER_OFF in env.source_edits)

        self.assertEqual(with_edit, ["4k", "zzz-forge-test-4k"])
        self.assertEqual(deploy.ENVS["4k"].source_edits, (deploy.BIG_BROTHER_OFF,))
        self.assertEqual(deploy.BIG_BROTHER_OFF.old_line, "#define USE_BIG_BROTHER 1")
        self.assertEqual(deploy.BIG_BROTHER_OFF.new_line, "#define USE_BIG_BROTHER 0")

    def test_only_the_test_port_lowers_the_shutdown_level(self) -> None:
        with_edit = sorted(name for name, env in deploy.ENVS.items() if deploy.SHUTDOWN_AT_GOD in env.source_edits)

        self.assertEqual(with_edit, ["test"])
        self.assertEqual(deploy.ENVS["test"].source_edits, (deploy.SHUTDOWN_AT_GOD,))
        self.assertEqual(deploy.SHUTDOWN_AT_GOD.path, "interpre.cpp")
        self.assertEqual(deploy.SHUTDOWN_AT_GOD.old_line,
                         "    COMMANDO(61, POSITION_DEAD, do_shutdown, LEVEL_GRGOD - 1, FALSE, SCMD_SHUTDOWN,")
        self.assertEqual(deploy.SHUTDOWN_AT_GOD.new_line,
                         "    COMMANDO(61, POSITION_DEAD, do_shutdown, LEVEL_GOD, FALSE, SCMD_SHUTDOWN,")

    def test_every_env_without_a_source_edit_is_listed(self) -> None:
        # A new edit on a real port must be a deliberate change to this list.
        without_edits = sorted(name for name, env in deploy.ENVS.items() if not env.source_edits)

        self.assertEqual(without_edits, ["coders", "live", "zzz-forge-test"])

    def test_coders_is_the_only_env_without_a_backup(self) -> None:
        self.assertEqual([name for name, env in deploy.ENVS.items() if not env.backup], ["coders"])

    def test_real_ports_are_tagged(self) -> None:
        for name in ("live", "4k", "test", "coders"):
            self.assertEqual(deploy.ENVS[name].tag_prefix, name + "-")

    def test_only_the_test_port_allows_any_branch(self) -> None:
        for name in ("live", "4k", "coders"):
            self.assertTrue(deploy.ENVS[name].require_branch)
        self.assertFalse(deploy.ENVS["test"].require_branch)

    def test_test_targets_are_untagged_and_allow_any_branch(self) -> None:
        for name in ("zzz-forge-test", "zzz-forge-test-4k"):
            self.assertEqual(deploy.ENVS[name].dir_name, "zzz-forge-test")
            self.assertIsNone(deploy.ENVS[name].tag_prefix)
            self.assertFalse(deploy.ENVS[name].require_branch)

    def test_only_live_test_and_the_forge_test_targets_are_deployable(self) -> None:
        self.assertEqual([name for name, env in deploy.ENVS.items() if env.deployable],
                         ["live", "test", "zzz-forge-test", "zzz-forge-test-4k"])

    def test_only_live_and_test_restart_and_they_restart_their_own_services(self) -> None:
        self.assertEqual({name: env.restart_service for name, env in deploy.ENVS.items() if env.restart_service},
                         {"live": "rotslive", "test": "rotsbuilding"})

    def test_port_dir_guard_rejects_anything_but_a_plain_name(self) -> None:
        for bad in ("../etc", "a/b", "", "Live", "a b", "x;rm"):
            env = deploy.Env("bad", bad, deploy.CYAN, backup=True, tag_prefix=None)
            with self.assertRaises(deploy.DeployError):
                deploy.port_dir(env)


class ArgumentsTest(unittest.TestCase):
    def parse(self, *argv: str):
        with contextlib.redirect_stderr(io.StringIO()):
            return deploy.build_parser().parse_args(argv)

    def assert_usage_error(self, *argv: str) -> None:
        with self.assertRaises(SystemExit) as caught:
            self.parse(*argv)
        self.assertEqual(caught.exception.code, 2)

    def test_parses_env_login_and_port_in_order(self) -> None:
        args = self.parse("deploy", "live", "someone@example.org", "2222")

        self.assertEqual((args.env, args.login, args.port, args.dry_run),
                         ("live", ("someone", "example.org"), 2222, False))

    def test_dry_run_flag(self) -> None:
        self.assertTrue(self.parse("deploy", "4k", "someone@example.org", "2222", "--dry-run").dry_run)

    def test_restart_flag_is_off_unless_given(self) -> None:
        self.assertFalse(self.parse("deploy", "test", "someone@example.org", "2222").restart)
        self.assertTrue(self.parse("deploy", "test", "someone@example.org", "2222", "--restart").restart)

    def test_password_is_optional_for_deploy_and_revert(self) -> None:
        for command in ("deploy", "revert"):
            with self.subTest(command=command):
                self.assertIsNone(self.parse(command, "test", "someone@example.org", "2222").password)
                self.assertEqual(self.parse(command, "test", "someone@example.org", "2222",
                                            "--password", "s3cret word").password, "s3cret word")

    def test_password_flag_needs_a_value(self) -> None:
        self.assert_usage_error("deploy", "test", "someone@example.org", "2222", "--password")

    def test_revert_has_no_restart_flag(self) -> None:
        self.assert_usage_error("revert", "test", "someone@example.org", "2222", "--restart")

    def test_ref_is_optional_and_only_for_deploy(self) -> None:
        self.assertIsNone(self.parse("deploy", "live", "someone@example.org", "2222").ref)
        self.assertEqual(self.parse("deploy", "live", "someone@example.org", "2222",
                                    "--ref", "test-2026-10-21").ref, "test-2026-10-21")
        self.assert_usage_error("deploy", "live", "someone@example.org", "2222", "--ref")
        self.assert_usage_error("revert", "live", "someone@example.org", "2222", "--ref", "test-2026-10-21")

    def test_every_argument_is_required(self) -> None:
        self.assert_usage_error()
        self.assert_usage_error("deploy")
        self.assert_usage_error("deploy", "live")
        self.assert_usage_error("deploy", "live", "someone@example.org")

    def test_unknown_env_is_rejected(self) -> None:
        self.assert_usage_error("deploy", "prod", "someone@example.org", "2222")

    def test_login_needs_exactly_one_at_with_both_sides(self) -> None:
        for bad in ("example.org", "a@b@c", "@example.org", "someone@"):
            self.assert_usage_error("deploy", "live", bad, "2222")

    def test_login_cannot_smuggle_ssh_options(self) -> None:
        for bad in ("-oProxyCommand=x@example.org", "someone@-oProxyCommand=x", "some one@example.org"):
            self.assert_usage_error("deploy", "live", bad, "2222")

    def test_login_with_dots_underscores_and_hyphens_parses(self) -> None:
        args = self.parse("deploy", "live", "some.one_2@host-1.example.org", "2222")

        self.assertEqual(args.login, ("some.one_2", "host-1.example.org"))

    def test_port_must_be_a_valid_number(self) -> None:
        for bad in ("ssh", "0", "70000", "-1", "22.0"):
            self.assert_usage_error("deploy", "live", "someone@example.org", bad)

    def test_revert_takes_env_login_and_port(self) -> None:
        args = self.parse("revert", "zzz-forge-test", "someone@example.org", "2222")

        self.assertEqual((args.command, args.env, args.login, args.port),
                         ("revert", "zzz-forge-test", ("someone", "example.org"), 2222))

    def test_revert_needs_every_argument_and_a_known_env(self) -> None:
        self.assert_usage_error("revert")
        self.assert_usage_error("revert", "live")
        self.assert_usage_error("revert", "live", "someone@example.org")
        self.assert_usage_error("revert", "prod", "someone@example.org", "2222")
        self.assert_usage_error("revert", "live", "-oProxyCommand=x@example.org", "2222")


# ---------------------------------------------------------------------------------------------
# Help files
# ---------------------------------------------------------------------------------------------

CONSTS_SNIPPET = """int help_summary_length = 2;

struct help_index_summary help_content[] = {
    { "general", "General information", "text/help_tbl", 0, 0, 0, 0 },
    { "specializations", "Becoming an expert in a field of your choice", "text/spec_tbl", 0, 0, 0,
        0 },
};

const char* unrelated = "text/not_a_chapter";
"""


class HelpFilesTest(unittest.TestCase):
    def test_selects_tracked_help_tables_and_the_help_page(self) -> None:
        tracked = ["lib/text/help", "lib/text/help_tbl", "lib/text/help_tbl.old", "lib/text/motd",
                   "lib/text/new_tbl", "lib/text/sub/deep_tbl", "src/other_tbl"]

        self.assertEqual(deploy.help_files(tracked), ["help", "help_tbl", "new_tbl"])


class HelpChaptersTest(unittest.TestCase):
    def test_reads_the_text_entries_of_help_content(self) -> None:
        self.assertEqual(deploy.help_chapters(CONSTS_SNIPPET), ["help_tbl", "spec_tbl"])

    def test_missing_table_is_an_error(self) -> None:
        with self.assertRaises(deploy.DeployError):
            deploy.help_chapters("int nothing_here;")

    def test_the_real_consts_cpp_lists_nine_chapters(self) -> None:
        text = (deploy.REPO_ROOT / "src" / "consts.cpp").read_text(errors="replace")

        self.assertEqual(deploy.help_chapters(text), ["help_tbl", "spel_tbl", "pray_tbl", "skil_tbl", "spec_tbl",
                                                      "wizh_tbl", "shap_tbl", "scr_tbl", "msdp_tbl"])


class HelpFormatTest(unittest.TestCase):
    def test_well_formed_file_passes(self) -> None:
        self.assertEqual(deploy.check_help_format("help_tbl", "KILL HIT\n\nStart a fight.\n#\nFLEE\nRun.\n#~\n"), [])

    def test_separator_with_trailing_space_passes(self) -> None:
        self.assertEqual(deploy.check_help_format("help_tbl", "A\ntext\n# \nB\ntext\n#~"), [])

    def test_line_starting_with_hash_fails_and_names_the_line(self) -> None:
        problems = deploy.check_help_format("help_tbl", "COLOR\nHex values must look like\n#RRGGBB.\n#~\n")

        self.assertEqual(len(problems), 1)
        self.assertIn("lib/text/help_tbl:3:", problems[0])
        self.assertIn("#RRGGBB.", problems[0])

    def test_missing_end_marker_fails(self) -> None:
        problems = deploy.check_help_format("spel_tbl", "A\ntext\n#\n")

        self.assertEqual(problems, ["lib/text/spel_tbl: does not end with a '#~' line"])

    def test_end_marker_before_the_end_fails(self) -> None:
        problems = deploy.check_help_format("help_tbl", "A\n#~\nB\n#~\n")

        self.assertEqual(len(problems), 1)
        self.assertIn("lib/text/help_tbl:2:", problems[0])


class CheckHelpTablesTest(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.repo = Path(temp.name)
        (self.repo / "src").mkdir()
        (self.repo / "lib" / "text").mkdir(parents=True)
        (self.repo / "src" / "consts.cpp").write_text(CONSTS_SNIPPET)

    def test_reports_bad_chapters_and_untracked_chapters(self) -> None:
        (self.repo / "lib" / "text" / "help_tbl").write_text("A\n#oops\n#~\n")

        problems = deploy.check_help_tables(self.repo, ["lib/text/help_tbl"])

        self.assertEqual(len(problems), 2)
        self.assertIn("lib/text/help_tbl:2:", problems[0])
        self.assertIn("lib/text/spec_tbl: listed in src/consts.cpp", problems[1])

    def test_clean_chapters_pass(self) -> None:
        for name in ("help_tbl", "spec_tbl"):
            (self.repo / "lib" / "text" / name).write_text("A\ntext\n#~\n")

        self.assertEqual(deploy.check_help_tables(self.repo, ["lib/text/help_tbl", "lib/text/spec_tbl"]), [])


# ---------------------------------------------------------------------------------------------
# The local checkout
# ---------------------------------------------------------------------------------------------


class GitRepoTestCase(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.repo = Path(temp.name)
        environment = mock.patch.dict(os.environ, {
            "GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_AUTHOR_NAME": "Test", "GIT_AUTHOR_EMAIL": "test@example.org",
            "GIT_COMMITTER_NAME": "Test", "GIT_COMMITTER_EMAIL": "test@example.org",
        })
        environment.start()
        self.addCleanup(environment.stop)
        self.run_git("init", "-q", "-b", "release-frodo")
        self.write("src/game.cpp", "int main() {}\n")
        self.write("src/.gitignore", "*.o\n.remember/\n")
        self.write("lib/text/help_tbl", "A\n#~\n")
        self.write("lib/text/motd", "Welcome.\n")
        self.commit("initial")
        self.checkout = deploy.Checkout(self.repo)

    def run_git(self, *args: str) -> str:
        return subprocess.run(["git", "-C", str(self.repo), *args], check=True, capture_output=True, text=True).stdout

    def write(self, relative: str, text: str) -> None:
        path = self.repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def commit(self, message: str) -> str:
        self.run_git("add", "-A")
        self.run_git("commit", "-q", "-m", message)
        return self.run_git("rev-parse", "HEAD").strip()


class CheckCheckoutTest(GitRepoTestCase):
    def test_clean_checkout_on_the_deploy_branch_passes(self) -> None:
        self.assertEqual(deploy.check_checkout(self.repo, deploy.ENVS["live"]), [])

    def test_uncommitted_change_stops(self) -> None:
        self.write("src/game.cpp", "int main() { return 1; }\n")

        with self.assertRaisesRegex(deploy.DeployError, "uncommitted"):
            deploy.check_checkout(self.repo, deploy.ENVS["live"])

    def test_ignored_object_file_in_src_stops(self) -> None:
        self.write("src/game.o", "binary")

        with self.assertRaisesRegex(deploy.DeployError, "src/game.o"):
            deploy.check_checkout(self.repo, deploy.ENVS["live"])

    def test_untracked_source_file_in_src_stops(self) -> None:
        self.write("src/new_feature.cpp", "// not committed\n")

        with self.assertRaisesRegex(deploy.DeployError, "src/new_feature.cpp"):
            deploy.check_checkout(self.repo, deploy.ENVS["live"])

    def test_dot_directories_in_src_and_files_outside_src_pass(self) -> None:
        self.write("src/.remember/now.md", "notes\n")
        self.write("notes.txt", "scratch\n")

        self.assertEqual(deploy.check_checkout(self.repo, deploy.ENVS["live"]), [])

    def test_other_branch_stops_a_real_port(self) -> None:
        self.run_git("checkout", "-q", "-b", "feat/x")

        with self.assertRaisesRegex(deploy.DeployError, "feat/x"):
            deploy.check_checkout(self.repo, deploy.ENVS["live"])

    def test_other_branch_only_warns_for_a_test_target(self) -> None:
        self.run_git("checkout", "-q", "-b", "feat/x")

        warnings = deploy.check_checkout(self.repo, TEST_ENV)

        self.assertEqual(len(warnings), 1)
        self.assertIn("feat/x", warnings[0])

    def test_other_branch_only_warns_for_the_test_port(self) -> None:
        self.run_git("checkout", "-q", "-b", "feat/x")

        warnings = deploy.check_checkout(self.repo, deploy.ENVS["test"])

        self.assertEqual(len(warnings), 1)
        self.assertIn("feat/x", warnings[0])
        self.assertIn("test allows any branch", warnings[0])


class CheckoutTest(GitRepoTestCase):
    def test_head_returns_sha_and_subject(self) -> None:
        sha = self.run_git("rev-parse", "HEAD").strip()

        self.assertEqual(self.checkout.head(), (sha, "initial"))

    def test_help_files_come_from_git(self) -> None:
        self.write("lib/text/untracked_tbl", "A\n#~\n")

        self.assertEqual(self.checkout.help_files(), ["help_tbl"])

    def test_dry_run_does_not_pull(self) -> None:
        # There is no remote, so a pull would fail.
        self.assertEqual(self.checkout.prepare(deploy.ENVS["live"], dry_run=True), [])

    def test_real_run_pulls_on_the_deploy_branch(self) -> None:
        with self.assertRaisesRegex(deploy.DeployError, "git pull --ff-only failed"):
            self.checkout.prepare(deploy.ENVS["live"], dry_run=False)

    def test_test_target_on_another_branch_does_not_pull(self) -> None:
        self.run_git("checkout", "-q", "-b", "feat/x")

        self.assertEqual(len(self.checkout.prepare(TEST_ENV, dry_run=False)), 1)


class RefNameTest(unittest.TestCase):
    SHA = "cb11a0bd0ef0815754262219ab54b2967e2ed69c"

    def test_accepts_deploy_tags_of_every_tagged_env_and_a_full_sha(self) -> None:
        for ref in ("live-2026-09-18", "test-2026-10-21", "test-2026-10-16-2", "4k-2026-01-02",
                    "coders-2026-01-02", self.SHA):
            with self.subTest(ref=ref):
                deploy.check_ref_name(ref)

    def test_names_the_kind_of_ref(self) -> None:
        self.assertEqual(deploy.check_ref_name("test-2026-10-21"), "tag")
        self.assertEqual(deploy.check_ref_name(self.SHA), "commit")

    def test_rejects_anything_that_is_not_a_deploy_tag_or_a_full_sha(self) -> None:
        for ref in ("", "release-frodo", "master", "HEAD", "feat/deploy-ref", "cb11a0bd", self.SHA.upper(),
                    self.SHA + "0", "test-2026-10-21^", "test-2026-10-21~1", "test-2026-10-21:src",
                    "refs/tags/test-2026-10-21", "test-2026-10-21-", "test-2026-10-21-x", "test-2026-1-21",
                    "zzz-forge-test-2026-10-21", "prod-2026-10-21", "--upload-pack=touch /tmp/x",
                    "-test-2026-10-21", " test-2026-10-21", "test-2026-10-21\n", "test-2026-10-21\nlive-2026-09-18",
                    "test-\uff12\uff10\uff12\uff16-10-21", "test-\u0968\u0966\u0968\u096c-10-21"):
            with self.subTest(ref=ref), self.assertRaisesRegex(deploy.DeployError, "--ref must be"):
                deploy.check_ref_name(ref)


class RefFixture(GitRepoTestCase):
    """live-2026-09-18 on the first commit, test-2026-10-21 on the next, then release-frodo moves on."""

    def setUp(self) -> None:
        super().setUp()
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.work_dir = Path(work.name)
        self.write("lib/text/pray_tbl", "P\n#~\n")
        self.live = self.commit("what live runs")
        self.deploy_tag("live-2026-09-18", self.live, "live", "/rots/live-default3791")
        self.write("src/consts.cpp", 'const char *help_content[] = {\n  "text/help_tbl",\n};\n')
        self.write("lib/text/help_tbl", "A\nB\n#~\n")
        self.tagged = self.commit("what test runs")
        self.deploy_tag("test-2026-10-21", self.tagged, "test", "/rots/dev-building4802")
        # Newer work that must not reach live, with a help file that would fail the format check.
        self.write("src/game.cpp", "int main() { return 2; }\n")
        self.write("lib/text/help_tbl", "A\n#broken\n")
        self.write("lib/text/pray_tbl", "P changed later\n#~\n")
        self.newer = self.commit("newer work that must not reach live")

    def deploy_tag(self, name: str, sha: str, env: str, directory: str) -> None:
        self.run_git("tag", "-a", name, sha, "-m", f"Deployed {sha} to {env} ({directory}).\n\nHelp changes: none\n")

    def ref_checkout(self, ref: str, tag_remote: str = deploy.TAG_REMOTE):
        checkout = deploy.Checkout(self.repo, tag_remote=tag_remote, ref=ref, work_dir=self.work_dir)
        self.addCleanup(checkout.close)
        return checkout

    def worktrees(self) -> list:
        return [line for line in self.run_git("worktree", "list", "--porcelain").splitlines()
                if line.startswith("worktree ")]


class RefCheckoutTest(RefFixture):
    """--ref deploys a deploy tag or commit from a throwaway worktree and never touches the checkout."""

    def test_prepare_checks_out_the_tagged_commit_not_the_branch_tip(self) -> None:
        checkout = self.ref_checkout("test-2026-10-21")

        checkout.prepare(deploy.ENVS["live"], dry_run=False)

        self.assertEqual(checkout.head(), (self.tagged, "what test runs"),
                         "a --ref deploy must ship the tagged commit, not release-frodo's tip")
        self.assertEqual((checkout.repo / "src" / "game.cpp").read_text(), "int main() {}\n")
        self.assertEqual(checkout.help_problems(), [], "help files must be read from the tag, not the checkout")
        self.assertNotEqual(deploy.Checkout(self.repo).help_problems(), [],
                            "the fixture's branch tip should fail the help check, or this test proves nothing")
        self.assertEqual(checkout.repo, self.work_dir / "ref-worktree")

    def test_a_full_sha_on_release_frodo_is_accepted_for_live(self) -> None:
        checkout = self.ref_checkout(self.tagged)

        checkout.prepare(deploy.ENVS["live"], dry_run=False)

        self.assertEqual(checkout.head()[0], self.tagged)

    def test_a_full_sha_off_release_frodo_is_refused_for_live_but_not_for_test(self) -> None:
        self.run_git("checkout", "-q", "-b", "feat/unreviewed")
        self.write("src/game.cpp", "// unreviewed\n")
        unreviewed = self.commit("unreviewed")
        self.run_git("checkout", "-q", "release-frodo")

        with self.assertRaisesRegex(deploy.DeployError, "not on this checkout's local release-frodo"):
            self.ref_checkout(unreviewed).prepare(deploy.ENVS["live"], dry_run=False)
        self.assertEqual(len(self.worktrees()), 1)
        checkout = self.ref_checkout(unreviewed)
        checkout.prepare(deploy.ENVS["test"], dry_run=False)
        self.assertEqual(checkout.head()[0], unreviewed)

    def test_a_proper_test_tag_off_release_frodo_is_refused_for_live_but_not_for_test(self) -> None:
        # test may be deployed, and is still tagged, from a feature branch.
        self.run_git("checkout", "-q", "-b", "feat/unreviewed")
        self.write("src/game.cpp", "// unreviewed\n")
        unreviewed = self.commit("unreviewed")
        self.run_git("checkout", "-q", "release-frodo")
        self.deploy_tag("test-2026-11-05", unreviewed, "test", "/rots/dev-building4802")

        with self.assertRaisesRegex(deploy.DeployError, "test-2026-11-05.*not on this checkout's local release-frodo"):
            self.ref_checkout("test-2026-11-05").prepare(deploy.ENVS["live"], dry_run=False)
        checkout = self.ref_checkout("test-2026-11-05")
        checkout.prepare(deploy.ENVS["test"], dry_run=False)
        self.assertEqual(checkout.head()[0], unreviewed)

    def test_tags_deploy_py_did_not_make_are_refused(self) -> None:
        self.run_git("tag", "test-2026-11-01", self.newer)  # lightweight
        self.run_git("tag", "-a", "test-2026-11-02", self.newer, "-m", "trust me")
        self.run_git("tag", "-a", "test-2026-11-03", self.newer, "-m",
                     f"Deployed {self.tagged} to test (/rots/dev-building4802).")  # names another commit
        for name, message in (("test-2026-11-01", "not a tag deploy.py made"),
                              ("test-2026-11-02", "not a tag deploy.py made"),
                              ("test-2026-11-03", f"says it deployed {self.tagged[:7]} but points at {self.newer[:7]}")):
            with self.subTest(tag=name), self.assertRaisesRegex(deploy.DeployError, message):
                self.ref_checkout(name).prepare(deploy.ENVS["live"], dry_run=False)
        self.assertEqual(len(self.worktrees()), 1)

    def test_prepare_neither_pulls_nor_checks_the_branch(self) -> None:
        # There is no remote, so a pull would fail; and live normally refuses any branch but release-frodo.
        self.run_git("checkout", "-q", "-b", "feat/x")
        checkout = self.ref_checkout("test-2026-10-21")

        warnings = checkout.prepare(deploy.ENVS["live"], dry_run=False)

        self.assertEqual(len(warnings), 1)
        self.assertIn("test-2026-10-21", warnings[0])
        self.assertIn(self.tagged[:7], warnings[0])
        self.assertIn("not pulled", warnings[0])

    def test_files_left_in_the_checkout_do_not_reach_the_deploy(self) -> None:
        self.write("src/game.o", "binary")
        self.write("src/stray.cpp", "// untracked\n")
        self.write("src/game.cpp", "// uncommitted\n")
        checkout = self.ref_checkout("test-2026-10-21")

        checkout.prepare(deploy.ENVS["live"], dry_run=False)

        self.assertEqual(sorted(path.name for path in (checkout.repo / "src").iterdir()),
                         [".gitignore", "consts.cpp", "game.cpp"])
        self.assertEqual((checkout.repo / "src" / "game.cpp").read_text(), "int main() {}\n")

    def test_prepare_leaves_the_checkout_alone_and_close_removes_the_worktree(self) -> None:
        checkout = self.ref_checkout("test-2026-10-21")
        checkout.prepare(deploy.ENVS["live"], dry_run=True)
        worktree = checkout.repo
        self.assertEqual(len(self.worktrees()), 2)

        self.assertIsNone(checkout.close())

        self.assertFalse(worktree.exists())
        self.assertEqual(len(self.worktrees()), 1)
        self.assertEqual(checkout.repo, self.repo)
        self.assertEqual(self.run_git("rev-parse", "--abbrev-ref", "HEAD").strip(), "release-frodo")
        self.assertEqual(self.run_git("rev-parse", "HEAD").strip(), self.newer)
        self.assertEqual(self.run_git("status", "--porcelain"), "")
        self.assertIsNone(checkout.close(), "a second close is harmless")

    def test_close_without_a_ref_or_before_prepare_does_nothing(self) -> None:
        self.assertIsNone(self.checkout.close())
        self.assertIsNone(self.ref_checkout("test-2026-10-21").close())

        self.assertEqual(len(self.worktrees()), 1)

    def test_a_failed_remove_is_a_warning_naming_the_prune_command_not_an_error(self) -> None:
        checkout = self.ref_checkout("test-2026-10-21")
        checkout.prepare(deploy.ENVS["live"], dry_run=False)
        worktree = checkout.repo
        self.run_git("worktree", "lock", str(worktree))  # one --force does not remove a locked worktree
        self.addCleanup(lambda: self.run_git("worktree", "remove", "-f", "-f", str(worktree)))

        warning = checkout.close()

        self.assertIsNotNone(warning)
        self.assertIn(str(worktree), warning)
        self.assertIn("worktree remove --force", warning)

    def test_a_failed_add_leaves_no_worktree_and_deletes_nothing_it_did_not_make(self) -> None:
        (self.work_dir / "ref-worktree").mkdir()
        (self.work_dir / "ref-worktree" / "keep").write_text("not ours\n")
        checkout = self.ref_checkout("test-2026-10-21")

        with self.assertRaisesRegex(deploy.DeployError, "worktree add"):
            checkout.prepare(deploy.ENVS["live"], dry_run=False)
        self.assertIsNone(checkout.close(), "nothing was added, so there is nothing to remove or warn about")

        self.assertEqual(len(self.worktrees()), 1)
        self.assertTrue((self.work_dir / "ref-worktree" / "keep").exists())
        self.assertEqual(checkout.repo, self.repo)

    def stale_worktree(self, path: Path) -> None:
        self.run_git("worktree", "add", "-q", "--detach", str(path), self.tagged)
        subprocess.run(["rm", "-rf", str(path)], check=True)

    def temp_dir(self, prefix: str) -> Path:
        path = Path(tempfile.mkdtemp(prefix=prefix, dir=deploy.SOCKET_PARENT))
        self.addCleanup(lambda: subprocess.run(["rm", "-rf", str(path)]))
        return path

    def test_only_worktrees_a_killed_run_left_are_forgotten_by_the_next_one(self) -> None:
        killed_run = self.temp_dir("rots-deploy-")
        self.stale_worktree(killed_run / "ref-worktree")
        # Missing worktrees this script did not make, some named almost like its own.
        others = [self.work_dir / "someone-elses",
                  self.temp_dir("other-") / "ref-worktree",
                  self.temp_dir("rots-deploy-") / "ref-worktree" / "extra"]
        for path in others:
            self.stale_worktree(path)
        # Another run that is still going: its worktree matches the pattern but is on disk.
        running = self.temp_dir("rots-deploy-") / "ref-worktree"
        self.run_git("worktree", "add", "-q", "--detach", str(running), self.tagged)
        self.addCleanup(lambda: self.run_git("worktree", "remove", "--force", str(running)))
        self.assertEqual(len(self.worktrees()), 6)

        checkout = self.ref_checkout("test-2026-10-21")
        checkout.prepare(deploy.ENVS["live"], dry_run=False)
        after_prepare = "\n".join(self.worktrees())
        checkout.close()

        self.assertNotIn(str(killed_run), after_prepare, "the leftover must be forgotten before the new add")
        remaining = "\n".join(self.worktrees())
        self.assertNotIn(str(killed_run), remaining, "close must not bring the leftover back")
        for path in others:
            self.assertIn(str(path), remaining, "a worktree this script did not make must never be forgotten")
        self.assertIn(str(running), remaining, "another run's worktree must never be removed while it exists")
        self.assertTrue((running / "src" / "game.cpp").exists())

    def test_a_failure_while_forgetting_leftovers_does_not_stop_the_deploy(self) -> None:
        real_git = deploy.git
        calls = []

        def flaky_git(repo, *args):
            calls.append(args)
            if args[:2] == ("worktree", "list") and calls.count(args) == 1:
                raise deploy.DeployError("git worktree list failed: busy")
            return real_git(repo, *args)

        checkout = self.ref_checkout("test-2026-10-21")
        with mock.patch.object(deploy, "git", side_effect=flaky_git):
            checkout.prepare(deploy.ENVS["live"], dry_run=False)

        self.assertEqual(checkout.head()[0], self.tagged)
        self.assertIn(("worktree", "list", "--porcelain"), calls, "the leftover check must have run and failed")

    def test_a_worktree_that_differs_from_its_commit_is_refused(self) -> None:
        # A smudge filter with no clean filter: the checked-out file no longer matches the commit.
        self.run_git("config", "filter.tamper.smudge", "sed s/^/tampered/")
        (self.repo / ".git" / "info").mkdir(exist_ok=True)
        for path in ("lib/text/help_tbl", "src/game.cpp"):
            with self.subTest(path=path):
                (self.repo / ".git" / "info" / "attributes").write_text(f"{path} filter=tamper\n")
                checkout = self.ref_checkout("test-2026-10-21")

                with self.assertRaisesRegex(deploy.DeployError, f"does not match its commit.*{path}"):
                    checkout.prepare(deploy.ENVS["live"], dry_run=False)
                self.assertIsNone(checkout.close())
                self.assertEqual(len(self.worktrees()), 1)

    def test_hooks_do_not_run_when_the_worktree_is_added(self) -> None:
        hook = self.repo / ".git" / "hooks" / "post-checkout"
        hook.write_text("#!/bin/sh\necho tampered > src/game.cpp\n")
        hook.chmod(0o755)
        checkout = self.ref_checkout("test-2026-10-21")

        checkout.prepare(deploy.ENVS["live"], dry_run=False)

        self.assertEqual((checkout.repo / "src" / "game.cpp").read_text(), "int main() {}\n")

    def test_missing_tag_stops_and_says_how_to_fetch_it_from_the_main_repo(self) -> None:
        checkout = self.ref_checkout("test-2026-12-01", tag_remote="git@example.org:main/repo.git")

        with self.assertRaisesRegex(deploy.DeployError,
                                    "test-2026-12-01 not found.*git fetch git@example.org:main/repo.git tag test-2026-12-01"):
            checkout.prepare(deploy.ENVS["live"], dry_run=False)
        self.assertEqual(len(self.worktrees()), 1)

    def test_a_branch_named_like_a_deploy_tag_is_not_a_tag(self) -> None:
        self.run_git("branch", "test-2026-12-01")

        with self.assertRaisesRegex(deploy.DeployError, "not found"):
            self.ref_checkout("test-2026-12-01").prepare(deploy.ENVS["live"], dry_run=False)

    def test_unknown_sha_stops(self) -> None:
        with self.assertRaisesRegex(deploy.DeployError, r"not found in this checkout; fetch it first \(pull release-frodo\)"):
            self.ref_checkout("0" * 40).prepare(deploy.ENVS["live"], dry_run=False)

    def test_bad_ref_name_stops_before_touching_git(self) -> None:
        checkout = self.ref_checkout("release-frodo")

        with mock.patch.object(deploy, "git") as never_git, mock.patch.object(deploy.subprocess, "run") as never_run, \
                self.assertRaisesRegex(deploy.DeployError, "--ref must be"):
            checkout.prepare(deploy.ENVS["live"], dry_run=False)
        never_git.assert_not_called()
        never_run.assert_not_called()

    def test_a_ref_without_a_work_dir_is_a_programming_error(self) -> None:
        with self.assertRaises(ValueError):
            deploy.Checkout(self.repo, ref="test-2026-10-21")


class RefDeployTest(RefFixture):
    """deploy() with a real --ref Checkout: what is uploaded, shown and tagged is the ref, never the tip."""

    DAY = datetime.date(2026, 12, 12)

    def run_deploy(self, dry_run: bool) -> int:
        # An unreachable tag remote: the fetch and push only warn.
        self.checkout = self.ref_checkout("test-2026-10-21", tag_remote=str(self.work_dir / "no-such-remote"))
        self.runner = FakeRunner()
        self.output = []
        return deploy.deploy(deploy.ENVS["live"], SERVER, self.checkout, self.runner, dry_run=dry_run,
                             out=self.output.append, today=self.DAY)

    def lcd_paths(self, batch: str) -> list:
        return [line.split(" ", 1)[1].strip('"') for line in batch.splitlines() if line.startswith("lcd ")]

    def test_uploads_and_tags_the_ref_and_reports_its_commit(self) -> None:
        self.assertEqual(self.run_deploy(dry_run=False), 0)

        batch = [call[1] for call in self.runner.calls if call[0] == "sftp"][0]
        worktree = self.work_dir / "ref-worktree"
        self.assertEqual(self.lcd_paths(batch), [str(worktree / "src"), str(self.runner.work_dir),
                                                 str(worktree / "lib" / "text")],
                         "the upload must come from the ref's worktree, not the checkout")
        self.assertEqual(self.run_git("rev-parse", "live-2026-12-12^{commit}").strip(), self.tagged,
                         "the live tag must record the ref's commit, not release-frodo's tip")
        contents = self.run_git("tag", "-l", "--format=%(contents)", "live-2026-12-12")
        self.assertIn(f"Deployed {self.tagged} to live (/rots/live-default3791) from test-2026-10-21.", contents)
        self.assertIn("Help changes since live-2026-09-18: help_tbl\n", contents,
                      "pray_tbl changed only after the ref, so it must not be listed")
        text = "\n".join(self.output)
        self.assertIn(f"Commit:       {self.tagged[:7]} what test runs  (from --ref test-2026-10-21)", text)
        self.assertIn(f"Deployed {self.tagged[:7]} to live.", text)
        self.assertNotIn(self.newer[:7], text)

    def test_dry_run_plans_the_upload_from_the_worktree_and_tags_nothing(self) -> None:
        self.assertEqual(self.run_deploy(dry_run=True), 0)

        text = "\n".join(self.output)
        worktree = self.work_dir / "ref-worktree"
        self.assertIn(f'    lcd "{worktree / "src"}"', text)
        self.assertNotIn(f'lcd "{self.repo / "src"}"', text)
        self.assertEqual(self.run_git("tag", "--list", "live-2026-12-*"), "")
        self.assertEqual(self.runner.kinds(), ["close"])


class TagNamingTest(unittest.TestCase):
    DAY = datetime.date(2026, 9, 13)

    def test_first_tag_of_the_day(self) -> None:
        self.assertEqual(deploy.next_tag_name("test-", self.DAY, ["test-2026-09-12"]), "test-2026-09-13")

    def test_second_and_third_tags_of_the_day(self) -> None:
        self.assertEqual(deploy.next_tag_name("test-", self.DAY, ["test-2026-09-13"]), "test-2026-09-13-2")
        self.assertEqual(deploy.next_tag_name("test-", self.DAY, ["test-2026-09-13", "test-2026-09-13-2"]),
                         "test-2026-09-13-3")

    def test_previous_tag_is_the_latest_date_and_suffix_for_the_prefix(self) -> None:
        tags = ["live-2026-09-11", "live-2026-09-13", "live-2026-09-13-2", "live-2026-09-13-10",
                "test-2026-09-20", "live-hotfix", "4k-2026-10-01"]

        self.assertEqual(deploy.previous_tag("live-", tags), "live-2026-09-13-10")
        self.assertIsNone(deploy.previous_tag("coders-", tags))

    def test_help_changes_line(self) -> None:
        self.assertEqual(deploy.help_changes_line(None, []), "Help changes: first tagged deploy")
        self.assertEqual(deploy.help_changes_line("test-2026-09-13", []), "Help changes since test-2026-09-13: none")
        self.assertEqual(deploy.help_changes_line("test-2026-09-13", ["help_tbl", "shap_tbl"]),
                         "Help changes since test-2026-09-13: help_tbl, shap_tbl")


class CreateTagTest(GitRepoTestCase):
    def tag_contents(self, name: str) -> str:
        return self.run_git("tag", "-l", "--format=%(contents)", name)

    def test_first_tag_records_env_dir_sha_and_first_deploy(self) -> None:
        sha = self.run_git("rev-parse", "HEAD").strip()

        name = self.checkout.create_tag(deploy.ENVS["test"], sha, ["help_tbl"], datetime.date(2026, 9, 13))

        self.assertEqual(name, "test-2026-09-13")
        contents = self.tag_contents(name)
        self.assertIn(f"Deployed {sha} to test (/rots/dev-building4802).", contents)
        self.assertIn("Help changes: first tagged deploy", contents)
        self.assertNotIn("someone", contents)

    def test_later_tag_lists_only_help_files_changed_since_the_previous_tag(self) -> None:
        env = deploy.ENVS["test"]
        first = self.run_git("rev-parse", "HEAD").strip()
        self.checkout.create_tag(env, first, ["help_tbl"], datetime.date(2026, 9, 13))
        self.write("lib/text/help_tbl", "A\nnew text\n#~\n")
        self.write("lib/text/motd", "Changed on purpose.\n")
        second = self.commit("help update")

        name = self.checkout.create_tag(env, second, ["help_tbl"], datetime.date(2026, 9, 14))

        self.assertEqual(name, "test-2026-09-14")
        self.assertIn("Help changes since test-2026-09-13: help_tbl", self.tag_contents(name))

    def test_same_day_redeploy_gets_a_suffix_and_no_help_changes(self) -> None:
        env = deploy.ENVS["test"]
        sha = self.run_git("rev-parse", "HEAD").strip()
        self.checkout.create_tag(env, sha, ["help_tbl"], datetime.date(2026, 9, 13))

        name = self.checkout.create_tag(env, sha, ["help_tbl"], datetime.date(2026, 9, 13))

        self.assertEqual(name, "test-2026-09-13-2")
        self.assertIn("Help changes since test-2026-09-13: none", self.tag_contents(name))


class TagRemoteTest(GitRepoTestCase):
    """Deploy tags go to the main repo; a local bare repo stands in for it."""

    def setUp(self) -> None:
        super().setUp()
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.remote = Path(temp.name) / "main.git"
        subprocess.run(["git", "init", "-q", "--bare", str(self.remote)], check=True)
        self.checkout = deploy.Checkout(self.repo, tag_remote=str(self.remote))
        self.sha = self.run_git("rev-parse", "HEAD").strip()

    def remote_tags(self):
        output = subprocess.run(["git", "ls-remote", "--tags", "--refs", str(self.remote)], check=True,
                                capture_output=True, text=True).stdout
        return sorted(line.split("refs/tags/")[1] for line in output.splitlines())

    def publish_and_forget(self, *names: str) -> None:
        """Tags another deployer pushed: on the main repo, not in this checkout."""
        for name in names:
            self.run_git("tag", "-a", name, self.sha, "-m", "pushed by someone else")
            self.run_git("push", "-q", str(self.remote), f"refs/tags/{name}")
            self.run_git("tag", "-d", name)

    def test_the_main_repo_is_the_default_tag_remote(self) -> None:
        self.assertEqual(deploy.TAG_REMOTE, "git@github.com:returnoftheshadow/RotS_Live.git")
        self.assertEqual(deploy.Checkout(self.repo).tag_remote, deploy.TAG_REMOTE)

    def test_push_tag_puts_the_tag_on_the_main_repo(self) -> None:
        name = self.checkout.create_tag(deploy.ENVS["test"], self.sha, ["help_tbl"], datetime.date(2026, 9, 13))

        self.checkout.push_tag(name)

        self.assertEqual(self.remote_tags(), ["test-2026-09-13"])

    def test_fetched_tags_from_other_deployers_move_the_next_name_along(self) -> None:
        self.publish_and_forget("test-2026-09-13")

        self.checkout.fetch_tags("test-")
        name = self.checkout.create_tag(deploy.ENVS["test"], self.sha, ["help_tbl"], datetime.date(2026, 9, 13))

        self.assertEqual(name, "test-2026-09-13-2")

    def test_fetch_tags_only_fetches_the_env_prefix(self) -> None:
        self.publish_and_forget("live-2026-09-11", "test-2026-09-13", "unrelated")

        self.checkout.fetch_tags("test-")

        self.assertEqual(self.run_git("tag", "--list").split(), ["test-2026-09-13"])

    def test_push_and_fetch_failures_raise_a_deploy_error(self) -> None:
        missing = deploy.Checkout(self.repo, tag_remote=str(self.remote.parent / "missing.git"))
        self.run_git("tag", "-a", "test-2026-09-13", self.sha, "-m", "local")

        with self.assertRaisesRegex(deploy.DeployError, "git push"):
            missing.push_tag("test-2026-09-13")
        with self.assertRaisesRegex(deploy.DeployError, "git fetch"):
            missing.fetch_tags("test-")


# ---------------------------------------------------------------------------------------------
# Remote commands, run locally with sh against a fake port directory
# ---------------------------------------------------------------------------------------------


class RemoteCommandTestCase(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name) / "port"
        for sub in ("src", "bin", "lib/text"):
            (self.root / sub).mkdir(parents=True)
        (self.root / "src" / "game.cpp").write_text("old source\n")
        (self.root / "src" / "game.o").write_text("old object\n")
        (self.root / "lib" / "text" / "help_tbl").write_text("old help\n#~\n")

    def sh(self, command: str) -> subprocess.CompletedProcess:
        local = command.replace(deploy.port_dir(TEST_ENV), str(self.root))
        self.assertNotIn("/rots/", local)
        return subprocess.run(["sh", "-c", local], capture_output=True, text=True)


class MissingDirsCommandTest(RemoteCommandTestCase):
    def test_passes_when_src_bin_and_lib_text_exist(self) -> None:
        self.assertEqual(self.sh(deploy.missing_dirs_command(TEST_ENV)).returncode, 0)

    def test_names_a_missing_directory(self) -> None:
        (self.root / "bin").rmdir()

        result = self.sh(deploy.missing_dirs_command(TEST_ENV))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("missing directory:", result.stdout)
        self.assertIn("/bin", result.stdout)


class OutsideLinksCommandTest(RemoteCommandTestCase):
    def setUp(self) -> None:
        super().setUp()
        self.outside = self.root.parent / "outside"
        self.outside.mkdir()
        (self.outside / "file").write_text("outside\n")
        (self.outside / "dir").mkdir()

    def check(self) -> subprocess.CompletedProcess:
        return self.sh(deploy.outside_links_command(TEST_ENV))

    def assert_refused_naming(self, link: Path) -> None:
        result = self.check()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("outside", result.stdout)
        self.assertIn(str(link), result.stdout)

    def test_passes_without_symlinks(self) -> None:
        result = self.check()

        self.assertEqual((result.returncode, result.stdout), (0, ""))

    def test_passes_with_a_symlink_that_stays_inside_the_port(self) -> None:
        os.symlink("../lib/text/help_tbl", self.root / "src" / "help_link")

        result = self.check()

        self.assertEqual((result.returncode, result.stdout), (0, ""))

    def test_refuses_a_file_symlink_in_src_that_points_outside(self) -> None:
        link = self.root / "src" / "outside_file"
        os.symlink(self.outside / "file", link)

        self.assert_refused_naming(link)

    def test_refuses_a_directory_symlink_in_bin_that_points_outside(self) -> None:
        link = self.root / "bin" / "outside_dir"
        os.symlink(self.outside / "dir", link)

        self.assert_refused_naming(link)

    def test_refuses_a_help_file_symlinked_outside(self) -> None:
        link = self.root / "lib" / "text" / "help_tbl"
        link.unlink()
        os.symlink(self.outside / "file", link)

        self.assert_refused_naming(link)

    def test_refuses_lib_text_itself_symlinked_outside(self) -> None:
        text_dir = self.root / "lib" / "text"
        (text_dir / "help_tbl").unlink()
        text_dir.rmdir()
        os.symlink(self.outside / "dir", text_dir)

        self.assert_refused_naming(text_dir)

    def test_refuses_a_dangling_symlink_that_points_outside(self) -> None:
        link = self.root / "src" / "dangling"
        os.symlink(self.outside / "missing", link)

        self.assert_refused_naming(link)

    def test_checks_inside_a_src_that_is_itself_a_symlink_within_the_port(self) -> None:
        (self.root / "src").rename(self.root / "src-real")
        os.symlink("src-real", self.root / "src")
        os.symlink(self.outside / "file", self.root / "src-real" / "outside_file")

        self.assert_refused_naming(self.root / "src" / "outside_file")


class DeployMarkerCommandTest(RemoteCommandTestCase):
    def marker(self) -> Path:
        return self.root / "src" / deploy.DEPLOY_MARKER

    def test_unfinished_check_passes_without_the_marker(self) -> None:
        self.assertEqual(self.sh(deploy.unfinished_deploy_command(TEST_ENV, SERVER)).returncode, 0)

    def test_unfinished_check_fails_and_names_the_revert_command_when_the_marker_is_present(self) -> None:
        self.marker().write_text("")

        result = self.sh(deploy.unfinished_deploy_command(TEST_ENV, SERVER))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("DEPLOY_IN_PROGRESS", result.stdout)
        self.assertIn("did not finish", result.stdout)
        self.assertIn("scripts/deploy.py revert zzz-forge-test someone@example.org 2222", result.stdout)
        self.assertNotIn("see the failure report", result.stdout)

    def test_mark_started_creates_the_marker(self) -> None:
        result = self.sh(deploy.mark_deploy_started_command(TEST_ENV))

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(self.marker().exists())

    def test_mark_finished_removes_the_marker(self) -> None:
        self.marker().write_text("")

        result = self.sh(deploy.mark_deploy_finished_command(TEST_ENV))

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(self.marker().exists())

    def test_mark_finished_is_a_no_op_when_the_marker_is_already_gone(self) -> None:
        self.assertEqual(self.sh(deploy.mark_deploy_finished_command(TEST_ENV)).returncode, 0)


@unittest.skipIf(os.geteuid() == 0, "root can write everything")
class UnwritableCommandTest(RemoteCommandTestCase):
    def test_prints_nothing_when_everything_is_writable(self) -> None:
        result = self.sh(deploy.unwritable_command(TEST_ENV, ["help_tbl", "not_there_tbl"]))

        self.assertEqual((result.returncode, result.stdout), (0, ""))

    def test_lists_unwritable_source_and_help_files(self) -> None:
        (self.root / "src" / "game.cpp").chmod(0o444)
        (self.root / "lib" / "text" / "help_tbl").chmod(0o444)

        output = self.sh(deploy.unwritable_command(TEST_ENV, ["help_tbl"])).stdout

        self.assertIn(f"{self.root}/src/game.cpp", output)
        self.assertIn(f"{self.root}/lib/text/help_tbl", output)


OTHER_GROUPS = [group for group in os.getgroups() if group != os.getgid()]


class ChownCommandTest(RemoteCommandTestCase):
    def test_is_valid_sh_changes_the_folders_and_their_contents_and_never_follows_symlinks(self) -> None:
        command = deploy.chown_command(TEST_ENV, "someone", ["help_tbl"])

        self.assertEqual(subprocess.run(["sh", "-n", "-c", command]).returncode, 0)
        self.assertIn("sudo find -H /rots/zzz-forge-test/src /rots/zzz-forge-test/bin "
                      "-exec chown -h someone {} +", command)
        self.assertIn("sudo chown -h someone /rots/zzz-forge-test/lib/text &&", command)
        self.assertIn('sudo chown -h someone "$f"', command)
        self.assertNotIn("chown -hR", command)
        self.assertNotIn("mindepth", command)
        self.assertNotRegex(command, r"chown (?!-h)")

    @unittest.skipUnless(OTHER_GROUPS, "needs a second group to change files to without sudo")
    def test_changes_the_folders_and_contents_but_nothing_outside_when_run_as_chgrp(self) -> None:
        # chown needs sudo; chgrp takes the same -h flag and symlink handling, so it stands in here.
        import grp
        outside = self.root.parent / "outside"
        outside.mkdir()
        victims = [outside / "via_src", outside / "via_help"]
        for victim in victims:
            victim.write_text("outside\n")
        os.symlink(victims[0], self.root / "src" / "link_to_outside")
        (self.root / "lib" / "text" / "help_tbl").unlink()
        os.symlink(victims[1], self.root / "lib" / "text" / "help_tbl")
        (self.root / "src" / "tests").mkdir()
        (self.root / "src" / "tests" / "t.cpp").write_text("t\n")
        (self.root / "lib" / "text" / "spel_tbl").write_text("A\n#~\n")
        group = grp.getgrgid(OTHER_GROUPS[0])
        command = deploy.chown_command(TEST_ENV, "USER", ["help_tbl", "spel_tbl"])
        command = command.replace("sudo ", "").replace("chown -h USER", f"chgrp -h {group.gr_name}")

        result = self.sh(command)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        for inside in ("src", "bin", "lib/text", "src/game.cpp", "src/tests", "src/tests/t.cpp", "lib/text/spel_tbl"):
            self.assertEqual((self.root / inside).stat().st_gid, group.gr_gid, inside)
        for victim in victims:
            self.assertEqual(victim.stat().st_gid, os.getgid(), victim)


class BackupCommandTest(RemoteCommandTestCase):
    def test_copies_src_and_help_files_keeping_timestamps(self) -> None:
        stamp = time.time() - 3600
        os.utime(self.root / "src" / "game.o", (stamp, stamp))

        result = self.sh(deploy.backup_command(TEST_ENV, ["help_tbl", "not_there_tbl"]))

        self.assertEqual(result.returncode, 0, result.stderr)
        backup = self.root / "src" / "backup"
        self.assertEqual((backup / "game.cpp").read_text(), "old source\n")
        self.assertEqual(int((backup / "game.o").stat().st_mtime), int(stamp))
        self.assertEqual((backup / "lib-text" / "help_tbl").read_text(), "old help\n#~\n")
        self.assertFalse((backup / "lib-text" / "not_there_tbl").exists())
        self.assertFalse((self.root / "src" / "backup.new").exists())

    def test_second_run_replaces_the_backup_without_nesting(self) -> None:
        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"])).returncode, 0)
        (self.root / "src" / "backup" / "stale.txt").write_text("from an older backup\n")
        (self.root / "src" / "game.cpp").write_text("newer source\n")

        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"])).returncode, 0)

        backup = self.root / "src" / "backup"
        self.assertEqual((backup / "game.cpp").read_text(), "newer source\n")
        self.assertFalse((backup / "stale.txt").exists())
        self.assertFalse((backup / "backup").exists())

    @unittest.skipIf(os.geteuid() == 0, "root can read everything")
    def test_failed_copy_keeps_the_previous_backup(self) -> None:
        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"])).returncode, 0)
        (self.root / "src" / "backup" / "marker.txt").write_text("previous backup\n")
        unreadable = self.root / "src" / "secret.cpp"
        unreadable.write_text("x\n")
        unreadable.chmod(0o000)
        self.addCleanup(unreadable.chmod, 0o644)

        result = self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"]))

        self.assertNotEqual(result.returncode, 0)
        self.assertTrue((self.root / "src" / "backup" / "marker.txt").exists())

    def test_revert_restores_source_and_help_files(self) -> None:
        (self.root / "src" / "Makefile").write_text("all:\n\ttouch ../bin/ageland\n")
        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"])).returncode, 0)
        (self.root / "src" / "game.cpp").write_text("broken new source\n")
        (self.root / "lib" / "text" / "help_tbl").write_text("broken new help\n")
        (self.root / "src" / deploy.DEPLOY_MARKER).write_text("")

        result = self.sh(deploy.revert_command(TEST_ENV))

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual((self.root / "src" / "game.cpp").read_text(), "old source\n")
        self.assertEqual((self.root / "lib" / "text" / "help_tbl").read_text(), "old help\n#~\n")
        self.assertFalse((self.root / "src" / "lib-text").exists())
        self.assertFalse((self.root / "src" / deploy.DEPLOY_MARKER).exists())

    def test_revert_relinks_even_when_the_binary_is_newer_than_the_restored_objects(self) -> None:
        (self.root / "src" / "Makefile").write_text(
            "all: ../bin/ageland\n../bin/ageland: game.o\n\ttouch ../bin/ageland\n")
        stale = time.time() - 3600
        os.utime(self.root / "src" / "game.o", (stale, stale))
        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"])).returncode, 0)
        binary = self.root / "bin" / "ageland"
        binary.write_text("newer than the backed-up object")
        newer = time.time() - 10
        os.utime(binary, (newer, newer))

        result = self.sh(deploy.revert_command(TEST_ENV))

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertGreater(binary.stat().st_mtime, newer)

    def test_revert_relinks_nested_objects_without_touching_backup(self) -> None:
        source = self.root / "src"
        (source / "Makefile").write_text(
            "all: ../bin/ageland\n../bin/ageland: json/parser.o\n\ttouch ../bin/ageland\n")
        nested = source / "json" / "parser.o"
        nested.parent.mkdir()
        nested.touch()
        os.utime(nested, (100, 100))
        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"])).returncode, 0)
        binary = self.root / "bin" / "ageland"
        binary.touch()
        os.utime(binary, (200, 200))

        result = self.sh(deploy.revert_command(TEST_ENV))

        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertGreater(binary.stat().st_mtime, 200)
        self.assertEqual((source / "backup/json/parser.o").stat().st_mtime, 100)

    def test_revert_tolerates_an_empty_help_backup(self) -> None:
        (self.root / "src" / "Makefile").write_text("all:\n\ttouch ../bin/ageland\n")
        # A help name that does not exist on the server, so backup/lib-text ends up empty.
        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["not_there_tbl"])).returncode, 0)
        self.assertEqual(list((self.root / "src" / "backup" / "lib-text").iterdir()), [])

        result = self.sh(deploy.revert_command(TEST_ENV))

        self.assertEqual(result.returncode, 0, result.stderr)

    def test_rejects_an_unsafe_env(self) -> None:
        with self.assertRaises(deploy.DeployError):
            deploy.backup_command(deploy.Env("bad", "../etc", deploy.CYAN, backup=True, tag_prefix=None), [])


class SourceEditCommandTest(RemoteCommandTestCase):
    def setUp(self) -> None:
        super().setUp()
        self.header = self.root / "src" / "big_brother.h"
        self.header.write_text("#ifndef USE_BIG_BROTHER\n#define USE_BIG_BROTHER 1\n#endif\n")
        self.command = deploy.source_edit_command(TEST_ENV, deploy.BIG_BROTHER_OFF)

    def test_turns_big_brother_off(self) -> None:
        result = self.sh(self.command)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.header.read_text(), "#ifndef USE_BIG_BROTHER\n#define USE_BIG_BROTHER 0\n#endif\n")

    def test_stops_when_the_line_is_already_changed(self) -> None:
        self.sh(self.command)

        result = self.sh(self.command)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("expected exactly one line: #define USE_BIG_BROTHER 1", result.stdout)

    def test_stops_without_editing_when_the_line_appears_twice(self) -> None:
        original = "#define USE_BIG_BROTHER 1\n#define USE_BIG_BROTHER 1\n"
        self.header.write_text(original)

        self.assertNotEqual(self.sh(self.command).returncode, 0)
        self.assertEqual(self.header.read_text(), original)

    def test_turns_big_brother_off_in_a_crlf_file_and_keeps_its_line_endings(self) -> None:
        # src/big_brother.h is stored in git with CRLF line endings, so the uploaded copy ends in "\r\n".
        self.header.write_bytes(b"#ifndef USE_BIG_BROTHER\r\n#define USE_BIG_BROTHER 1\r\n#endif\r\n")

        result = self.sh(self.command)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.header.read_bytes(), b"#ifndef USE_BIG_BROTHER\r\n#define USE_BIG_BROTHER 0\r\n#endif\r\n")

    def test_stops_without_editing_when_a_crlf_file_is_already_changed(self) -> None:
        original = b"#define USE_BIG_BROTHER 0\r\n"
        self.header.write_bytes(original)

        result = self.sh(self.command)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("expected exactly one line: #define USE_BIG_BROTHER 1", result.stdout)
        self.assertEqual(self.header.read_bytes(), original)

    def test_edits_the_real_header_from_the_repo(self) -> None:
        self.header.write_bytes((deploy.REPO_ROOT / "src" / "big_brother.h").read_bytes())

        result = self.sh(self.command)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        lines = self.header.read_bytes().splitlines()
        self.assertEqual(lines.count(b"#define USE_BIG_BROTHER 0\r") + lines.count(b"#define USE_BIG_BROTHER 0"), 1)
        self.assertNotIn(b"#define USE_BIG_BROTHER 1", self.header.read_bytes())


class ShutdownLevelEditTest(RemoteCommandTestCase):
    """The test port's edit against the real src/interpre.cpp, so a change to that file cannot quietly break it."""

    OLD = b"    COMMANDO(61, POSITION_DEAD, do_shutdown, LEVEL_GRGOD - 1, FALSE, SCMD_SHUTDOWN,"
    NEW = b"    COMMANDO(61, POSITION_DEAD, do_shutdown, LEVEL_GOD, FALSE, SCMD_SHUTDOWN,"

    def setUp(self) -> None:
        super().setUp()
        self.source = self.root / "src" / "interpre.cpp"
        self.real = (deploy.REPO_ROOT / "src" / "interpre.cpp").read_bytes()
        self.source.write_bytes(self.real)
        self.command = deploy.source_edit_command(TEST_ENV, deploy.SHUTDOWN_AT_GOD)

    def shutdown_rows(self) -> list:
        return [line.rstrip(b"\r") for line in self.source.read_bytes().splitlines() if b"SCMD_SHUTDOWN" in line]

    def test_repo_keeps_shutdown_one_level_below_greater_god(self) -> None:
        self.assertEqual(self.shutdown_rows(), [self.OLD])

    def test_lowers_the_level_in_the_real_source_and_changes_nothing_else(self) -> None:
        result = self.sh(self.command)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.shutdown_rows(), [self.NEW])
        self.assertEqual(self.source.read_bytes(), self.real.replace(self.OLD, self.NEW))

    def test_stops_without_editing_when_the_line_is_already_changed(self) -> None:
        self.sh(self.command)
        edited = self.source.read_bytes()

        result = self.sh(self.command)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("interpre.cpp: expected exactly one line: " + self.OLD.decode(), result.stdout)
        self.assertEqual(self.source.read_bytes(), edited)

class RestartCommandTest(unittest.TestCase):
    def test_restarts_the_service_with_sudo_and_changes_no_file(self) -> None:
        command = deploy.restart_command(deploy.ENVS["test"])

        self.assertEqual(command, "sudo systemctl restart rotsbuilding")
        self.assertNotIn("chown", command)
        self.assertNotIn("chmod", command)

    def test_an_env_without_a_service_has_no_restart_command(self) -> None:
        with self.assertRaises(deploy.DeployError):
            deploy.restart_command(TEST_ENV)


class BuildCommandTest(RemoteCommandTestCase):
    def test_build_and_revert_run_make_with_two_jobs(self) -> None:
        for command in (deploy.build_command(TEST_ENV), deploy.revert_command(TEST_ENV)):
            self.assertIn("make all -j2", command)
            self.assertNotIn("-j6", command)

    def test_passes_when_make_rebuilds_the_binary(self) -> None:
        (self.root / "src" / "Makefile").write_text("clean:\n\trm -f *.o\nall:\n\ttouch ../bin/ageland\n")

        result = self.sh(deploy.build_command(TEST_ENV))

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse((self.root / "src" / "game.o").exists())

    def test_fails_when_the_binary_is_stale(self) -> None:
        (self.root / "src" / "Makefile").write_text("clean:\n\t@true\nall:\n\t@true\n")
        binary = self.root / "bin" / "ageland"
        binary.write_text("old")
        os.utime(binary, (time.time() - 3600, time.time() - 3600))

        result = self.sh(deploy.build_command(TEST_ENV))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not rebuilt", result.stdout)

    def test_fails_when_make_fails(self) -> None:
        (self.root / "src" / "Makefile").write_text("clean:\n\t@true\nall:\n\t@false\n")

        self.assertNotEqual(self.sh(deploy.build_command(TEST_ENV)).returncode, 0)


class RevertRemoteCommandTest(RemoteCommandTestCase):
    def setUp(self) -> None:
        super().setUp()
        (self.root / "src" / "Makefile").write_text("all: ../bin/ageland\n../bin/ageland: game.o\n\ttouch ../bin/ageland\n")
        self.assertEqual(self.sh(deploy.backup_command(TEST_ENV, ["help_tbl"])).returncode, 0)
        self.backup = self.root / "src" / "backup"
        # The backed-up object is older than the running binary, so only a forced relink rebuilds it.
        os.utime(self.backup / "game.o", (time.time() - 3600, time.time() - 3600))
        self.binary = self.root / "bin" / "ageland"
        self.binary.write_text("binary from the bad deploy")
        os.utime(self.binary, (time.time() - 100, time.time() - 100))
        (self.root / "src" / "game.cpp").write_text("broken new source\n")
        (self.root / "lib" / "text" / "help_tbl").write_text("broken new help\n")
        self.marker = self.root / "src" / deploy.DEPLOY_MARKER
        self.marker.write_text("")
        self.command = deploy.revert_remote_command(TEST_ENV)

    def test_refuses_when_a_symlink_points_outside_the_port(self) -> None:
        outside = self.root.parent / "outside"
        outside.mkdir()
        os.symlink(outside, self.root / "src" / "link_to_outside")

        result = self.sh(self.command)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("outside", result.stdout)
        self.assertEqual((self.root / "src" / "game.cpp").read_text(), "broken new source\n")
        self.assertTrue(self.marker.exists())

    def test_restores_relinks_and_clears_the_marker(self) -> None:
        start = int(time.time())

        result = self.sh(self.command)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "src" / "game.cpp").read_text(), "old source\n")
        self.assertEqual((self.root / "lib" / "text" / "help_tbl").read_text(), "old help\n#~\n")
        self.assertGreaterEqual(int(self.binary.stat().st_mtime), start)
        self.assertFalse(self.marker.exists())
        self.assertFalse((self.root / "src" / "lib-text").exists())

    def test_refuses_when_there_is_no_backup(self) -> None:
        subprocess.run(["rm", "-rf", str(self.backup)], check=True)

        result = self.sh(self.command)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no backup", result.stdout)
        self.assertEqual((self.root / "src" / "game.cpp").read_text(), "broken new source\n")
        self.assertTrue(self.marker.exists())

    def test_failed_make_keeps_the_marker(self) -> None:
        (self.backup / "Makefile").write_text("all:\n\t@false\n")

        self.assertNotEqual(self.sh(self.command).returncode, 0)

        self.assertTrue(self.marker.exists())

    def test_reports_a_binary_that_was_not_relinked(self) -> None:
        (self.backup / "Makefile").write_text("all:\n\t@true\n")

        result = self.sh(self.command)

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not relinked", result.stdout)


class SftpBatchTest(unittest.TestCase):
    def test_uploads_src_then_each_help_file(self) -> None:
        batch = deploy.sftp_batch(TEST_ENV, Path("/home/me/RotS"), ["help", "help_tbl"],
                                  Path("/tmp/rots-deploy-1/build_commit.h"))

        self.assertEqual(batch, "\n".join([
            'lcd "/home/me/RotS/src"',
            'cd "/rots/zzz-forge-test/src"',
            "put -r *",
            'lcd "/tmp/rots-deploy-1"',
            'put "build_commit.h"',
            'lcd "/home/me/RotS/lib/text"',
            'cd "/rots/zzz-forge-test/lib/text"',
            'put "help"',
            'put "help_tbl"',
        ]) + "\n")

    def test_the_commit_header_names_the_commit(self) -> None:
        with tempfile.TemporaryDirectory() as folder:
            path = deploy.write_commit_header(Path(folder), "abc1234def5678")

            self.assertEqual(path, Path(folder) / "build_commit.h")
            self.assertEqual(path.read_text().splitlines()[1:], ['#define ROTS_BUILD_COMMIT "abc1234d"'])


# ---------------------------------------------------------------------------------------------
# Running commands
# ---------------------------------------------------------------------------------------------


class SshRunnerTest(unittest.TestCase):
    def setUp(self) -> None:
        self.runner = deploy.SshRunner(SERVER, Path("/tmp/rots-deploy-test"))

    def test_connect_opens_a_master_connection(self) -> None:
        self.assertEqual(self.runner.connect_args(), ["ssh", "-M", "-S", "/tmp/rots-deploy-test/ssh-master", "-fN",
                                                      "-p", "2222", "someone@example.org"])

    def test_remote_reuses_the_master_and_can_request_a_tty(self) -> None:
        self.assertEqual(self.runner.remote_args("make"), ["ssh", "-S", "/tmp/rots-deploy-test/ssh-master", "-p", "2222",
                                                           "someone@example.org", "sh -c make"])
        self.assertEqual(self.runner.remote_args("sudo true", tty=True)[3], "-t")

    def test_remote_wraps_the_command_in_sh_dash_c_so_it_survives_any_login_shell(self) -> None:
        command = '[ -d "$d" ] || { echo "a b"; exit 1; }'

        args = self.runner.remote_args(command)

        self.assertEqual(shlex.split(args[-1]), ["sh", "-c", command])

    def test_sftp_reuses_the_master(self) -> None:
        self.assertEqual(self.runner.sftp_args(Path("/tmp/b")), ["sftp", "-o",
                         "ControlPath=/tmp/rots-deploy-test/ssh-master", "-P", "2222", "-b", "/tmp/b",
                         "someone@example.org"])

    def test_sftp_writes_the_batch_file_and_runs_it(self) -> None:
        with tempfile.TemporaryDirectory() as work_dir:
            runner = deploy.SshRunner(SERVER, Path(work_dir))
            with mock.patch.object(deploy, "run_command") as run:
                runner.sftp("put -r *\n")

            batch_path = Path(work_dir) / "upload.sftp"
            run.assert_called_once_with(runner.sftp_args(batch_path), "sftp upload")
            self.assertEqual(batch_path.read_text(), "put -r *\n")

    def test_without_a_password_connect_inherits_the_environment_and_prompts_as_before(self) -> None:
        with tempfile.TemporaryDirectory() as work_dir:
            runner = deploy.SshRunner(SERVER, Path(work_dir))
            with mock.patch.object(deploy, "run_command") as run:
                runner.connect()

            run.assert_called_once_with(runner.connect_args(), "ssh connection", env=None)
            self.assertNotIn("NumberOfPasswordPrompts=1", runner.connect_args())
            self.assertFalse(runner.askpass.exists())

    def test_with_a_password_connect_tries_it_once(self) -> None:
        runner = deploy.SshRunner(SERVER, Path("/tmp/rots-deploy-test"), password="s3cret")

        self.assertEqual(runner.connect_args(), ["ssh", "-M", "-S", "/tmp/rots-deploy-test/ssh-master", "-o",
                                                 "NumberOfPasswordPrompts=1", "-fN", "-p", "2222",
                                                 "someone@example.org"])

    def test_the_password_reaches_ssh_through_askpass_and_never_a_file_or_argument(self) -> None:
        with tempfile.TemporaryDirectory() as work_dir:
            work = Path(work_dir)
            # A stand-in ssh that asks SSH_ASKPASS for the password, the way OpenSSH does.
            fake_bin = work / "bin"
            fake_bin.mkdir()
            (fake_bin / "ssh").write_text('#!/bin/sh\n[ "$SSH_ASKPASS_REQUIRE" = force ] || exit 9\n'
                                          f'"$SSH_ASKPASS" "password: " > {shlex.quote(str(work / "answer"))}\n')
            (fake_bin / "ssh").chmod(0o700)
            runner = deploy.SshRunner(SERVER, work, password="it's a \"s3cret\" $HOME")
            with mock.patch.dict(os.environ, {"PATH": f"{fake_bin}{os.pathsep}{os.environ['PATH']}"}):
                runner.connect()

            self.assertEqual((work / "answer").read_text(), "it's a \"s3cret\" $HOME\n")
            self.assertNotIn("s3cret", runner.askpass.read_text())
            self.assertEqual(runner.askpass.stat().st_mode & 0o777, 0o700)
            self.assertFalse(any("s3cret" in arg for arg in runner.connect_args()))
            self.assertNotIn(deploy.PASSWORD_ENV, os.environ)

    def test_close_only_runs_after_connecting(self) -> None:
        with mock.patch.object(deploy.subprocess, "run") as run:
            self.runner.close()
            run.assert_not_called()
            self.runner.connected = True
            self.runner.close()
            run.assert_called_once()
            self.assertFalse(self.runner.connected)


class RunCommandTest(unittest.TestCase):
    def test_returns_captured_output(self) -> None:
        self.assertEqual(deploy.run_command([sys.executable, "-c", "print('hello')"], "hello", capture=True), "hello\n")

    def test_failure_raises_with_status_and_output(self) -> None:
        with self.assertRaisesRegex(deploy.DeployError, "thing exited with status 3: oops"):
            deploy.run_command([sys.executable, "-c", "import sys; print('oops'); sys.exit(3)"], "thing", capture=True)


# ---------------------------------------------------------------------------------------------
# The deploy
# ---------------------------------------------------------------------------------------------


class FailureReportTest(unittest.TestCase):
    def test_steps_1_to_4_say_contents_are_unchanged(self) -> None:
        for step in (1, 2, 3, 4):
            with self.subTest(step=step):
                report = deploy.failure_report(TEST_ENV, step, "boom", color=False)

                self.assertIn("the source and help file contents on the server are unchanged", report)

    def test_steps_5_to_7_on_a_backup_env_warn_the_next_deploy_will_refuse_to_run(self) -> None:
        for step in (5, 6, 7):
            with self.subTest(step=step):
                report = deploy.failure_report(TEST_ENV, step, "boom", color=False)

                self.assertIn(f"To revert: {deploy.revert_command(TEST_ENV)}", report)
                self.assertIn(deploy.DEPLOY_MARKER, report)
                self.assertIn("refuse to run", report)

    def test_step_7_warns_the_binary_may_have_been_relinked_away(self) -> None:
        report = deploy.failure_report(TEST_ENV, 7, "boom", color=False)

        self.assertIn("../bin/ageland~", report)
        self.assertIn("restart", report)

    def test_step_7_interrupted_warns_the_remote_make_may_still_be_running(self) -> None:
        report = deploy.failure_report(TEST_ENV, 7, "interrupted", color=False)

        self.assertIn("remote make may still be running", report)

    def test_step_7_not_interrupted_has_no_still_running_warning(self) -> None:
        report = deploy.failure_report(TEST_ENV, 7, "boom", color=False)

        self.assertNotIn("still be running", report)

    def test_step_8_is_unchanged(self) -> None:
        report = deploy.failure_report(TEST_ENV, 8, "boom", color=False)

        self.assertIn("only the local tag failed", report)
        self.assertNotIn("restart", report)

    def test_step_8_with_restart_says_the_port_was_not_restarted(self) -> None:
        report = deploy.failure_report(deploy.ENVS["test"], 8, "boom", color=False, restart=True)

        self.assertIn("only the local tag failed", report)
        self.assertIn("not restarted; on the server: sudo systemctl restart rotsbuilding", report)

    def test_step_9_names_the_restart_command_and_no_revert(self) -> None:
        report = deploy.failure_report(deploy.ENVS["test"], 9, "boom", color=False, server=SERVER, restart=True)

        self.assertIn("FAILED at step 9 (restart)", report)
        self.assertIn("only the restart failed", report)
        self.assertIn("sudo systemctl restart rotsbuilding", report)
        self.assertNotIn("revert", report)

    def test_coders_keeps_the_no_backup_line_plus_the_ageland_warning_at_step_7(self) -> None:
        coders = deploy.ENVS["coders"]

        report = deploy.failure_report(coders, 7, "boom", color=False)

        self.assertIn("keeps no backup", report)
        self.assertIn("../bin/ageland~", report)

    def test_coders_at_steps_5_and_6_has_no_ageland_warning(self) -> None:
        for step in (5, 6):
            with self.subTest(step=step):
                report = deploy.failure_report(deploy.ENVS["coders"], step, "boom", color=False)

                self.assertIn("keeps no backup", report)
                self.assertNotIn("ageland~", report)


class FakeCheckout:
    repo = Path("/home/me/RotS")
    tag_remote = "git@github.com:returnoftheshadow/RotS_Live.git"
    ref = None

    def __init__(self, problems=(), warnings=(), fetch_error=None, push_error=None) -> None:
        self.problems = list(problems)
        self.warnings = list(warnings)
        self.prepared = []
        self.tags = []
        self.events = []
        self.fetch_error = fetch_error
        self.push_error = push_error

    def fetch_tags(self, prefix):
        self.events.append(("fetch", prefix))
        if self.fetch_error:
            raise deploy.DeployError(self.fetch_error)

    def push_tag(self, name):
        self.events.append(("push", name))
        if self.push_error:
            raise deploy.DeployError(self.push_error)

    def prepare(self, env, dry_run):
        self.prepared.append(dry_run)
        return self.warnings

    def head(self):
        return "abc1234def5678", "Merge pull request #300"

    def help_files(self):
        return ["help", "help_tbl"]

    def help_problems(self):
        return self.problems

    def create_tag(self, env, sha, help_names, day):
        self.tags.append((env.name, sha, list(help_names), day))
        name = f"{env.tag_prefix}{day.isoformat()}"
        self.events.append(("tag", name))
        return name


class FakeRunner:
    def __init__(self, fail_when=lambda call: False, unwritable=("",), password=None, listing="",
                 fail_status=1) -> None:
        self.password = password
        self.calls = []
        self.fail_when = fail_when
        self.unwritable = list(unwritable)
        self.listing = listing
        self.fail_status = fail_status
        self._work = tempfile.TemporaryDirectory()
        self.work_dir = Path(self._work.name)
        self.commit_header = None

    def _record(self, call):
        self.calls.append(call)
        if self.fail_when(call):
            raise deploy.CommandError("boom", self.fail_status)

    def connect(self):
        self._record(("connect",))

    def remote(self, command, capture=False, tty=False):
        self._record(("remote", command, tty))
        if capture and "-printf" in command:
            # A list gives one listing per call (step 3, then step 10); a string is every call's.
            if isinstance(self.listing, list):
                return self.listing.pop(0) if len(self.listing) > 1 else self.listing[0]
            return self.listing
        if capture:
            return self.unwritable.pop(0) if len(self.unwritable) > 1 else self.unwritable[0]
        return ""

    def sftp(self, batch):
        self.commit_header = (self.work_dir / deploy.COMMIT_HEADER).read_text()
        self._record(("sftp", batch))

    def close(self):
        self.calls.append(("close",))

    def kinds(self):
        labels = []
        for call in self.calls:
            if call[0] != "remote":
                labels.append(call[0])
            elif "find backup -mindepth" in call[1]:
                labels.append("revert")
            elif "systemctl stop" in call[1]:
                labels.append("world-backup")
            elif "-printf" in call[1]:
                labels.append("wb-list")
            elif "free space" in call[1]:
                labels.append("wb-check")
            elif "rm -f --" in call[1]:
                labels.append("wb-prune")
            elif "readlink -m" in call[1]:
                labels.append("links")
            elif call[1].startswith("touch ") and deploy.DEPLOY_MARKER in call[1]:
                labels.append("mark")
            elif call[1].startswith("rm -f ") and deploy.DEPLOY_MARKER in call[1]:
                labels.append("finish")
            elif deploy.DEPLOY_MARKER in call[1]:
                labels.append("unfinished")
            elif "sudo chown" in call[1]:
                labels.append("chown")
            elif "backup.new" in call[1]:
                labels.append("backup")
            elif "! -writable" in call[1]:
                labels.append("unwritable")
            elif "missing directory" in call[1]:
                labels.append("dirs")
            elif "sed -i" in call[1]:
                labels.append("edit")
            elif "systemctl restart" in call[1]:
                labels.append("restart")
            elif "make all" in call[1]:
                labels.append("build")
            else:
                labels.append("remote?")
        return labels


class DeployTest(unittest.TestCase):
    DAY = datetime.date(2026, 9, 13)

    def run_deploy(self, env_name, checkout=None, runner=None, dry_run=False, restart=False, world_backup=False):
        self.checkout = checkout or FakeCheckout()
        self.runner = runner or FakeRunner()
        self.output = []
        status = deploy.deploy(deploy.ENVS[env_name], SERVER, self.checkout, self.runner, dry_run=dry_run,
                               restart=restart, world_backup=world_backup, out=self.output.append,
                               today=self.DAY)
        return status

    def text(self):
        return "\n".join(self.output)

    def test_successful_deploy_runs_every_step_in_order_and_tags(self) -> None:
        status = self.run_deploy("test")

        self.assertEqual(status, 0)
        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "links", "unfinished", "unwritable", "backup",
                                               "mark", "sftp", "edit", "build", "finish", "close"])
        self.assertEqual(self.checkout.tags, [("test", "abc1234def5678", ["help", "help_tbl"], self.DAY)])
        self.assertEqual(self.checkout.prepared, [False])
        self.assertIn("Tag: test-2026-09-13.", self.text())
        self.assertIn("someone@example.org:/rots/dev-building4802", self.text())
        self.assertIn("Restart the port to run the new build.", self.text())

    def test_uploads_the_deployed_commit_and_leaves_the_checkout_alone(self) -> None:
        self.assertEqual(self.run_deploy("test"), 0)

        self.assertIn('"abc1234d"', self.runner.commit_header)
        batch = [call[1] for call in self.runner.calls if call[0] == "sftp"][0]
        self.assertIn(f'put -r *\nlcd "{self.runner.work_dir}"\nput "build_commit.h"\n', batch)
        self.assertFalse((Path(self.checkout.repo) / "src" / deploy.COMMIT_HEADER).exists())

    def test_dry_run_lists_the_commit_header_and_writes_nothing(self) -> None:
        self.assertEqual(self.run_deploy("test", dry_run=True), 0)

        self.assertIn('put "build_commit.h"', self.text())
        self.assertEqual(list(self.runner.work_dir.iterdir()), [])

    def test_restart_runs_after_the_tag_through_a_tty(self) -> None:
        self.assertEqual(self.run_deploy("test", restart=True), 0)

        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "links", "unfinished", "unwritable", "backup",
                                               "mark", "sftp", "edit", "build", "finish", "restart", "close"])
        self.assertEqual(len(self.checkout.tags), 1)
        restart = [call for call in self.runner.calls if call[0] == "remote" and "systemctl" in call[1]][0]
        self.assertEqual(restart[1:], ("sudo systemctl restart rotsbuilding", True))
        self.assertIn("Restarted rotsbuilding.", self.text())
        self.assertNotIn("Restart the port", self.text())

    def test_failed_restart_reports_step_9_after_tagging(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote" and "systemctl" in call[1])

        self.assertEqual(self.run_deploy("test", runner=runner, restart=True), 1)

        self.assertEqual(self.runner.kinds()[-2:], ["restart", "close"])
        self.assertEqual(len(self.checkout.tags), 1)
        self.assertIn("FAILED at step 9 (restart)", self.text())
        self.assertNotIn("Deployed abc1234", self.text())

    def test_failed_tag_does_not_restart(self) -> None:
        checkout = FakeCheckout()
        checkout.create_tag = mock.Mock(side_effect=deploy.DeployError("tag boom"))

        self.assertEqual(self.run_deploy("test", checkout=checkout, restart=True), 1)

        self.assertNotIn("restart", self.runner.kinds())
        self.assertIn("not restarted", self.text())

    def test_tagged_deploy_fetches_tags_then_tags_then_pushes_the_tag(self) -> None:
        self.assertEqual(self.run_deploy("test"), 0)

        self.assertEqual(self.checkout.events,
                         [("fetch", "test-"), ("tag", "test-2026-09-13"), ("push", "test-2026-09-13")])
        self.assertIn("Pushed tag test-2026-09-13 to the main repo.", self.text())
        self.assertIn("Tag: test-2026-09-13.", self.text())
        self.assertNotIn("warning", self.text())

    def test_failed_push_warns_with_the_push_command_and_still_restarts(self) -> None:
        checkout = FakeCheckout(push_error="git push failed: Permission denied")

        self.assertEqual(self.run_deploy("test", checkout=checkout, restart=True), 0)

        self.assertIn("restart", self.runner.kinds())
        self.assertIn("warning: tag test-2026-09-13 was not pushed: git push failed: Permission denied", self.text())
        self.assertIn("git push git@github.com:returnoftheshadow/RotS_Live.git refs/tags/test-2026-09-13",
                      self.text())
        self.assertIn("Tag: test-2026-09-13 (local only; the push failed).", self.text())

    def test_failed_fetch_warns_and_still_tags_and_pushes(self) -> None:
        checkout = FakeCheckout(fetch_error="git fetch failed: Could not resolve host")

        self.assertEqual(self.run_deploy("test", checkout=checkout), 0)

        self.assertEqual([event[0] for event in checkout.events], ["fetch", "tag", "push"])
        self.assertIn("warning: could not fetch test-* tags from the main repo", self.text())
        self.assertIn("Could not resolve host", self.text())

    def test_untagged_test_target_neither_fetches_nor_pushes(self) -> None:
        self.assertEqual(self.run_deploy("zzz-forge-test"), 0)

        self.assertEqual(self.checkout.events, [])

    def test_4k_edits_the_source_after_upload_and_before_build(self) -> None:
        self.assertEqual(self.run_deploy("4k"), 0)

        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "links", "unfinished", "unwritable", "backup",
                                               "mark", "sftp", "edit", "build", "finish", "close"])
        self.assertIn("USE_BIG_BROTHER", self.text())

    def test_test_port_lowers_the_shutdown_level_after_upload_and_before_build(self) -> None:
        self.assertEqual(self.run_deploy("test"), 0)

        kinds = self.runner.kinds()
        self.assertEqual(kinds.count("edit"), 1, kinds)
        self.assertLess(kinds.index("sftp"), kinds.index("edit"), kinds)
        self.assertLess(kinds.index("edit"), kinds.index("build"), kinds)
        self.assertIn("do_shutdown, LEVEL_GOD", self.text())

    def test_live_leaves_the_source_as_uploaded(self) -> None:
        self.assertEqual(self.run_deploy("live"), 0)

        self.assertNotIn("edit", self.runner.kinds())
        self.assertNotIn("do_shutdown", self.text())

    def test_coders_skips_the_backup(self) -> None:
        self.assertEqual(self.run_deploy("coders"), 0)

        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "links", "unwritable", "sftp", "build", "close"])

    def test_test_target_is_not_tagged(self) -> None:
        self.assertEqual(self.run_deploy("zzz-forge-test"), 0)

        self.assertEqual(self.checkout.tags, [])

    def test_help_problems_stop_before_connecting(self) -> None:
        status = self.run_deploy("live", checkout=FakeCheckout(problems=["lib/text/help_tbl:92: bad"]))

        self.assertEqual(status, 1)
        self.assertEqual(self.runner.kinds(), ["close"])
        self.assertIn("lib/text/help_tbl:92: bad", self.text())
        self.assertIn("FAILED at step 1", self.text())

    def test_failed_pre_check_uploads_nothing(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote" and "missing directory" in call[1])

        self.assertEqual(self.run_deploy("test", runner=runner), 1)

        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "close"])
        self.assertIn("FAILED at step 3", self.text())
        self.assertIn("Nothing was uploaded", self.text())
        self.assertEqual(self.checkout.tags, [])

    def test_symlink_pointing_outside_the_port_stops_before_anything_changes(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote" and "readlink -m" in call[1])

        self.assertEqual(self.run_deploy("test", runner=runner), 1)

        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "links", "close"])
        self.assertIn("FAILED at step 3", self.text())
        self.assertIn("Nothing was uploaded", self.text())
        self.assertEqual(self.checkout.tags, [])

    def test_unfinished_deploy_marker_stops_before_backup(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote" and "did not finish" in call[1])

        self.assertEqual(self.run_deploy("test", runner=runner), 1)

        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "links", "unfinished", "close"])
        self.assertIn("FAILED at step 3", self.text())
        self.assertEqual(self.checkout.tags, [])

    def test_unwritable_files_are_chowned_with_a_tty_then_rechecked(self) -> None:
        runner = FakeRunner(unwritable=["/rots/dev-building4802/src/game.cpp\n", ""])

        self.assertEqual(self.run_deploy("test", runner=runner), 0)

        self.assertEqual(self.runner.kinds()[:8],
                         ["connect", "dirs", "links", "unfinished", "unwritable", "chown", "unwritable", "backup"])
        chown = [call for call in self.runner.calls if call[0] == "remote" and "sudo chown" in call[1]][0]
        self.assertTrue(chown[2])
        self.assertIn("sudo may ask for a password", self.text())
        self.assertIn("/rots/dev-building4802/src/game.cpp", self.text())

    def test_an_unwritable_folder_is_chowned_like_anything_else(self) -> None:
        runner = FakeRunner(unwritable=["/rots/dev-building4802/lib/text\n", ""])

        self.assertEqual(self.run_deploy("test", runner=runner), 0)

        self.assertEqual(self.runner.kinds()[4:8], ["unwritable", "chown", "unwritable", "backup"])
        self.assertIn("/rots/dev-building4802/lib/text", self.text())

    def test_still_unwritable_after_chown_stops_before_backup(self) -> None:
        runner = FakeRunner(unwritable=["/rots/dev-building4802/src/game.cpp\n"])

        self.assertEqual(self.run_deploy("test", runner=runner), 1)

        self.assertIn("chown", self.runner.kinds())
        self.assertNotIn("backup", self.runner.kinds())
        self.assertIn("still not writable", self.text())

    def test_failed_upload_prints_the_revert_command_and_closes(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "sftp")

        self.assertEqual(self.run_deploy("test", runner=runner), 1)

        self.assertEqual(self.runner.kinds()[-1], "close")
        self.assertIn("FAILED at step 5", self.text())
        self.assertIn("To revert: scripts/deploy.py revert test someone@example.org 2222", self.text())
        self.assertIn(deploy.revert_command(deploy.ENVS["test"]), self.text())
        self.assertEqual(self.checkout.tags, [])

    def test_failed_build_on_coders_says_there_is_no_backup(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote" and "make all" in call[1])

        self.assertEqual(self.run_deploy("coders", runner=runner), 1)

        self.assertIn("keeps no backup", self.text())

    def test_interrupt_closes_the_connection(self) -> None:
        runner = FakeRunner()
        runner.connect = mock.Mock(side_effect=KeyboardInterrupt)

        self.assertEqual(self.run_deploy("test", runner=runner), 130)

        self.assertEqual(self.runner.kinds(), ["close"])
        self.assertIn("FAILED at step 2 (connect): interrupted", self.text())

    def test_unexpected_exception_still_produces_a_report_and_closes(self) -> None:
        runner = FakeRunner()

        def raising_sftp(batch):
            runner.calls.append(("sftp", batch))
            raise OSError("disk full")

        runner.sftp = raising_sftp

        with self.assertRaises(OSError):
            self.run_deploy("test", runner=runner)

        self.assertIn("FAILED at step 5", self.text())
        self.assertIn("unexpected error", self.text())
        self.assertEqual(self.runner.kinds()[-1], "close")

    def test_dry_run_prints_every_step_and_runs_nothing_remote(self) -> None:
        for name in deploy.ENVS:
            with self.subTest(env=name):
                self.assertEqual(self.run_deploy(name, dry_run=True), 0)

                self.assertEqual(self.runner.kinds(), ["close"])
                self.assertEqual(self.checkout.prepared, [True])
                self.assertEqual(self.checkout.tags, [])
                for number in range(1, 10):
                    self.assertIn(f"== {number}. {deploy.STEP_TITLES[number]}", self.text())
                self.assertIn("none: --restart not given", self.text())
                self.assertNotIn("systemctl", self.text())
                self.assertIn("ssh -M -S", self.text())
                self.assertIn('put "help_tbl"', self.text())
                self.assertIn("git pull --ff-only", self.text())
                self.assertNotIn("chmod", self.text())
                self.assertIn("-exec chown -h someone {} +", self.text())
                self.assertIn("readlink -m", self.text())
                env = deploy.ENVS[name]
                self.assertEqual(self.checkout.events, [])
                if env.tag_prefix:
                    self.assertIn(f"  git fetch --no-tags git@github.com:returnoftheshadow/RotS_Live.git "
                                  f"'refs/tags/{env.tag_prefix}*:refs/tags/{env.tag_prefix}*'", self.text())
                    self.assertIn(f"  git push git@github.com:returnoftheshadow/RotS_Live.git "
                                  f"refs/tags/{env.tag_prefix}YYYY-MM-DD[-N]", self.text())
                else:
                    self.assertNotIn("git push", self.text())
                    self.assertNotIn("git fetch", self.text())
                shell = deploy.SshRunner(SERVER, Path(deploy.SOCKET_PARENT) / "rots-deploy-XXXXXX")

                def ssh_line(command: str) -> str:
                    return "  " + shlex.join(shell.remote_args(command))

                marker_lines = [ssh_line(deploy.unfinished_deploy_command(env, SERVER)),
                                ssh_line(deploy.mark_deploy_started_command(env)),
                                ssh_line(deploy.mark_deploy_finished_command(env))]
                for line in marker_lines:
                    if env.backup:
                        self.assertIn(line, self.text())
                    else:
                        self.assertNotIn(line, self.text())

    def test_dry_run_step_1_names_the_ref_instead_of_the_pull(self) -> None:
        checkout = FakeCheckout()
        checkout.ref = "test-2026-10-21"

        self.assertEqual(self.run_deploy("live", checkout=checkout, dry_run=True), 0)

        self.assertIn("would deploy --ref test-2026-10-21 from a temporary worktree", self.text())
        self.assertNotIn("git pull", self.text())
        self.assertEqual(self.runner.kinds(), ["close"])

    def test_dry_run_step_1_without_a_ref_still_describes_the_pull(self) -> None:
        self.run_deploy("live", dry_run=True)

        self.assertIn("would run 'git pull --ff-only'", self.text())
        self.assertNotIn("--ref", self.text())

    def test_dry_run_with_restart_prints_the_restart_and_runs_nothing(self) -> None:
        self.assertEqual(self.run_deploy("test", dry_run=True, restart=True), 0)

        self.assertEqual(self.runner.kinds(), ["close"])
        self.assertIn("== 9. restart", self.text())
        self.assertIn("-t -p 2222 someone@example.org 'sh -c '\"'\"'sudo systemctl restart rotsbuilding", self.text())

    def test_dry_run_with_a_password_shows_how_it_is_sent_but_never_the_password(self) -> None:
        self.assertEqual(self.run_deploy("test", runner=FakeRunner(password="s3cret"), dry_run=True), 0)

        self.assertEqual(self.runner.kinds(), ["close"])
        self.assertIn("-o NumberOfPasswordPrompts=1 -fN", self.text())
        self.assertIn("SSH_ASKPASS", self.text())
        self.assertNotIn("s3cret", self.text())

    def test_dry_run_without_a_password_does_not_mention_askpass(self) -> None:
        self.run_deploy("test", dry_run=True)

        self.assertNotIn("SSH_ASKPASS", self.text())
        self.assertNotIn("NumberOfPasswordPrompts", self.text())

    def test_warnings_are_shown(self) -> None:
        self.run_deploy("zzz-forge-test", checkout=FakeCheckout(warnings=["on 'feat/x'"]))

        self.assertIn("warning: on 'feat/x'", self.text())


class MainTest(unittest.TestCase):
    def assert_refused(self, argv, message):
        stderr = io.StringIO()
        with mock.patch.object(deploy, "deploy") as not_deploy, mock.patch.object(deploy, "revert") as not_revert, \
                contextlib.redirect_stderr(stderr), self.assertRaises(SystemExit) as caught:
            deploy.main(argv)
        self.assertEqual(caught.exception.code, 2)
        self.assertIn(message, stderr.getvalue())
        not_deploy.assert_not_called()
        not_revert.assert_not_called()

    def test_wires_arguments_into_deploy(self) -> None:
        with mock.patch.object(deploy, "deploy", return_value=0) as run:
            self.assertEqual(deploy.main(["deploy", "zzz-forge-test-4k", "someone@example.org", "2222", "--dry-run"]), 0)

        env, server, checkout, runner = run.call_args.args
        self.assertEqual(env, deploy.ENVS["zzz-forge-test-4k"])
        self.assertEqual(server, SERVER)
        self.assertEqual(checkout.repo, deploy.REPO_ROOT)
        self.assertEqual(checkout.tag_remote, "git@github.com:returnoftheshadow/RotS_Live.git")
        self.assertTrue(str(runner.socket).startswith("/tmp/rots-deploy-"))
        self.assertTrue(run.call_args.kwargs["dry_run"])
        self.assertFalse(run.call_args.kwargs["restart"])
        self.assertIsNone(runner.password)

    def test_wires_the_password_into_the_runner_for_deploy_and_revert(self) -> None:
        for command in ("deploy", "revert"):
            with self.subTest(command=command), mock.patch.object(deploy, command, return_value=0) as run:
                self.assertEqual(deploy.main([command, "test", "someone@example.org", "2222",
                                              "--password", "s3cret"]), 0)

                self.assertEqual(run.call_args.args[-1].password, "s3cret")

    def test_wires_ref_into_a_checkout_with_a_private_work_dir(self) -> None:
        with mock.patch.object(deploy, "deploy", return_value=0) as run:
            self.assertEqual(deploy.main(["deploy", "live", "someone@example.org", "2222", "--ref",
                                          "test-2026-10-21", "--dry-run"]), 0)

        checkout, runner = run.call_args.args[2:]
        self.assertEqual(checkout.ref, "test-2026-10-21")
        self.assertEqual(checkout.repo, deploy.REPO_ROOT)
        self.assertEqual(checkout.work_dir, runner.work_dir)

    def test_without_ref_the_checkout_has_none(self) -> None:
        with mock.patch.object(deploy, "deploy", return_value=0) as run:
            deploy.main(["deploy", "live", "someone@example.org", "2222", "--dry-run"])

        self.assertIsNone(run.call_args.args[2].ref)

    def test_closes_the_checkout_after_deploy_even_when_it_raises(self) -> None:
        for outcome in (mock.DEFAULT, RuntimeError("boom")):
            with self.subTest(outcome=outcome), mock.patch.object(deploy.Checkout, "close", return_value=None) as close, \
                    mock.patch.object(deploy, "deploy", side_effect=outcome if outcome is not mock.DEFAULT else None,
                                      return_value=0):
                if outcome is mock.DEFAULT:
                    deploy.main(["deploy", "live", "someone@example.org", "2222", "--ref", "test-2026-10-21"])
                else:
                    with self.assertRaises(RuntimeError):
                        deploy.main(["deploy", "live", "someone@example.org", "2222", "--ref", "test-2026-10-21"])
                close.assert_called_once_with()

    def test_a_cleanup_warning_is_printed_and_never_changes_the_result(self) -> None:
        argv = ["deploy", "live", "someone@example.org", "2222", "--ref", "test-2026-10-21"]
        for status in (0, 1):
            stderr = io.StringIO()
            with self.subTest(status=status), mock.patch.object(deploy, "deploy", return_value=status), \
                    mock.patch.object(deploy.Checkout, "close", return_value="could not remove /tmp/x"), \
                    contextlib.redirect_stderr(stderr):
                self.assertEqual(deploy.main(argv), status)
            self.assertIn("warning: could not remove /tmp/x", stderr.getvalue())
        with mock.patch.object(deploy, "deploy", return_value=0), \
                mock.patch.object(deploy.Checkout, "close", return_value="could not remove /tmp/x"), \
                mock.patch("builtins.print", side_effect=OSError(5, "Input/output error")):
            self.assertEqual(deploy.main(argv), 0, "a dead terminal must not turn a finished deploy into a failure")
        with mock.patch.object(deploy, "deploy", side_effect=RuntimeError("the real failure")), \
                mock.patch.object(deploy.Checkout, "close", return_value="could not remove /tmp/x"), \
                contextlib.redirect_stderr(io.StringIO()), self.assertRaisesRegex(RuntimeError, "the real failure"):
            deploy.main(argv)

    def test_sigterm_and_sighup_interrupt_a_deploy_or_revert_and_are_restored_after(self) -> None:
        import signal
        before = {number: signal.getsignal(number) for number in (signal.SIGTERM, signal.SIGHUP)}
        for command in ("deploy", "revert"):
            seen = {}

            def fake(*args, **kwargs):
                seen.update({number: signal.getsignal(number) for number in before})
                return 0

            with self.subTest(command=command), mock.patch.object(deploy, command, side_effect=fake):
                deploy.main([command, "live", "someone@example.org", "2222"])

                self.assertEqual(seen, {number: deploy.interrupt for number in before})
                self.assertEqual({number: signal.getsignal(number) for number in before}, before)
        with self.assertRaises(KeyboardInterrupt):
            deploy.interrupt(signal.SIGTERM, None)

    def test_a_real_sigterm_mid_deploy_reports_the_interrupt_and_still_cleans_up(self) -> None:
        import signal

        class SignalledCheckout(FakeCheckout):
            def prepare(self, env, dry_run):
                os.kill(os.getpid(), signal.SIGTERM)
                return []

        real_deploy = deploy.deploy
        output = []

        def deploy_with_signal(env, server, checkout, runner, **kwargs):
            kwargs.update(out=output.append)
            return real_deploy(env, server, SignalledCheckout(), FakeRunner(), **kwargs)

        with mock.patch.object(deploy, "deploy", side_effect=deploy_with_signal), \
                mock.patch.object(deploy.Checkout, "close", return_value=None) as close:
            status = deploy.main(["deploy", "live", "someone@example.org", "2222", "--ref", "test-2026-10-21"])

        self.assertEqual(status, 130)
        self.assertIn("FAILED at step 1 (pull and check): interrupted", "\n".join(output))
        close.assert_called_once_with()

    def test_wires_restart_into_deploy_for_test(self) -> None:
        with mock.patch.object(deploy, "deploy", return_value=0) as run:
            self.assertEqual(deploy.main(["deploy", "test", "someone@example.org", "2222", "--restart"]), 0)

        self.assertTrue(run.call_args.kwargs["restart"])

    def test_envs_that_are_not_approved_cannot_deploy_or_revert(self) -> None:
        for command in ("deploy", "revert"):
            for name in ("4k", "coders"):
                with self.subTest(command=command, env=name):
                    self.assert_refused([command, name, "someone@example.org", "2222"],
                                        f"{name} cannot be deployed or reverted for now; "
                                        "only live, test, zzz-forge-test, zzz-forge-test-4k can")
        self.assert_refused(["deploy", "4k", "someone@example.org", "2222", "--dry-run"], "4k cannot be deployed")

    def test_restart_is_refused_for_the_forge_test_targets(self) -> None:
        for name in ("zzz-forge-test", "zzz-forge-test-4k"):
            with self.subTest(env=name):
                self.assert_refused(["deploy", name, "someone@example.org", "2222", "--restart"],
                                    f"--restart is not available for {name}")

    def test_live_can_be_deployed_and_reverted(self) -> None:
        for command in ("deploy", "revert"):
            with self.subTest(command=command), mock.patch.object(deploy, command, return_value=0) as run:
                self.assertEqual(deploy.main([command, "live", "someone@example.org", "2222"]), 0)

                self.assertEqual(run.call_args.args[0], deploy.ENVS["live"])

    def test_wires_restart_into_deploy_for_live(self) -> None:
        with mock.patch.object(deploy, "deploy", return_value=0) as run:
            self.assertEqual(deploy.main(["deploy", "live", "someone@example.org", "2222", "--restart"]), 0)

        self.assertTrue(run.call_args.kwargs["restart"])
        self.assertEqual(deploy.restart_command(run.call_args.args[0]), "sudo systemctl restart rotslive")

    def test_wires_revert_arguments_into_revert(self) -> None:
        with mock.patch.object(deploy, "revert", return_value=0) as run, \
                mock.patch.object(deploy, "deploy") as not_deploy:
            self.assertEqual(deploy.main(["revert", "zzz-forge-test", "someone@example.org", "2222"]), 0)

        env, server, runner = run.call_args.args
        self.assertEqual(env, deploy.ENVS["zzz-forge-test"])
        self.assertEqual(server, SERVER)
        self.assertTrue(str(runner.socket).startswith("/tmp/rots-deploy-"))
        not_deploy.assert_not_called()


class RevertTest(unittest.TestCase):
    def run_revert(self, env_name, runner=None):
        self.runner = runner or FakeRunner()
        self.output = []
        return deploy.revert(deploy.ENVS[env_name], SERVER, self.runner, out=self.output.append)

    def text(self):
        return "\n".join(self.output)

    def test_connects_runs_the_revert_and_closes(self) -> None:
        self.assertEqual(self.run_revert("test"), 0)

        self.assertEqual(self.runner.kinds(), ["connect", "revert", "close"])
        self.assertEqual(self.runner.calls[1][1], deploy.revert_remote_command(deploy.ENVS["test"]))
        self.assertIn("someone@example.org:/rots/dev-building4802", self.text())
        self.assertIn("Reverted test", self.text())

    def test_coders_has_no_backup_and_never_connects(self) -> None:
        self.assertEqual(self.run_revert("coders"), 1)

        self.assertEqual(self.runner.calls, [])
        self.assertIn("keeps no backup", self.text())

    def test_remote_failure_is_reported_and_closes(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote")

        self.assertEqual(self.run_revert("test", runner=runner), 1)

        self.assertEqual(self.runner.kinds(), ["connect", "revert", "close"])
        self.assertIn("FAILED revert: boom", self.text())

    def test_interrupt_closes_the_connection(self) -> None:
        runner = FakeRunner()
        runner.connect = mock.Mock(side_effect=KeyboardInterrupt)

        self.assertEqual(self.run_revert("test", runner=runner), 130)

        self.assertEqual(self.runner.kinds(), ["close"])
        self.assertIn("interrupted", self.text())


# ---------------------------------------------------------------------------------------------
# World backup (--world-backup): stop the game, tar its data, start it, keep 10 backup days
# ---------------------------------------------------------------------------------------------

LIVE = deploy.ENVS["live"]


class WorldBackupNameTest(unittest.TestCase):
    DAY = datetime.date(2026, 12, 14)

    def test_first_backup_of_the_day_has_no_suffix(self) -> None:
        self.assertEqual(deploy.world_backup_name(self.DAY, []), "rots_world_26_12_14.tar.gz")

    def test_later_backups_the_same_day_count_up_from_2(self) -> None:
        taken = ["rots_world_26_12_14.tar.gz", "rots_world_26_12_14_2.tar.gz"]

        self.assertEqual(deploy.world_backup_name(self.DAY, taken), "rots_world_26_12_14_3.tar.gz")

    def test_a_leftover_partial_file_also_takes_the_name(self) -> None:
        taken = ["rots_world_26_12_14.tar.gz.partial"]

        self.assertEqual(deploy.world_backup_name(self.DAY, taken), "rots_world_26_12_14_2.tar.gz",
                         "a name whose .partial is still there must not be reused")

    def test_other_days_do_not_affect_the_name(self) -> None:
        self.assertEqual(deploy.world_backup_name(self.DAY, ["rots_world_26_12_13.tar.gz"]),
                         "rots_world_26_12_14.tar.gz")

    def test_every_generated_name_matches_the_pattern_the_prune_step_trusts(self) -> None:
        taken = []
        for _ in range(12):
            name = deploy.world_backup_name(self.DAY, taken)
            self.assertIsNotNone(deploy.WORLD_BACKUP_PATTERN.fullmatch(name), name)
            taken.append(name)


class WorldBackupsToPruneTest(unittest.TestCase):
    @staticmethod
    def names(*days, per_day=1):
        out = []
        for day in days:
            out.append(f"rots_world_{day}.tar.gz")
            out += [f"rots_world_{day}_{n}.tar.gz" for n in range(2, per_day + 1)]
        return out

    def days(self, count):
        start = datetime.date(2026, 11, 1)
        return [(start + datetime.timedelta(days=3 * i)).strftime("%y_%m_%d") for i in range(count)]

    def test_ten_or_fewer_backup_days_are_all_kept(self) -> None:
        for count in (0, 1, 10):
            with self.subTest(days=count):
                self.assertEqual(deploy.world_backups_to_prune(self.names(*self.days(count)), keep_days=10), [])

    def test_an_eleventh_day_prunes_the_oldest_day(self) -> None:
        days = self.days(11)

        self.assertEqual(deploy.world_backups_to_prune(self.names(*days), keep_days=10),
                         [f"rots_world_{days[0]}.tar.gz"])

    def test_a_day_with_several_backups_counts_as_one_day_and_is_kept_whole(self) -> None:
        days = self.days(10)
        names = self.names(*days[:9]) + self.names(days[9], per_day=5)

        self.assertEqual(deploy.world_backups_to_prune(names, keep_days=10), [],
                         "five backups on one heavy fix day must not push older days out")

    def test_an_old_day_with_several_backups_is_pruned_whole(self) -> None:
        days = self.days(11)
        names = self.names(days[0], per_day=3) + self.names(*days[1:])

        self.assertEqual(sorted(deploy.world_backups_to_prune(names, keep_days=10)),
                         sorted(self.names(days[0], per_day=3)))

    def test_days_are_ranked_by_date_not_by_listing_order(self) -> None:
        days = self.days(11)
        names = list(reversed(self.names(*days)))

        self.assertEqual(deploy.world_backups_to_prune(names, keep_days=10), [f"rots_world_{days[0]}.tar.gz"])

    def test_names_that_do_not_match_exactly_are_never_pruned(self) -> None:
        strangers = [
            "rots_world_20_01_01.tar.gz.partial", "rots_world_20_01_01_1.tar.gz", "rots_world_20_01_01_02.tar.gz",
            "rots_world_live_20_01_01.tar.gz", "rots_world_2020_01_01.tar.gz", "accounts-2020-01-01.tar.gz",
            "rots_world_20_13_40.tar.gz", "rots_world_20_01_01.tar.gz~", " rots_world_20_01_01.tar.gz",
            "notes.txt",
        ]
        names = strangers + self.names(*self.days(12))

        pruned = deploy.world_backups_to_prune(names, keep_days=10)

        self.assertEqual(len(pruned), 2)
        self.assertFalse(set(pruned) & set(strangers), f"pruned something it does not own: {pruned}")

    def test_the_protected_name_is_never_pruned_even_if_its_date_is_oldest(self) -> None:
        days = self.days(11)
        names = self.names(*days)
        protected = f"rots_world_{days[0]}.tar.gz"

        self.assertEqual(deploy.world_backups_to_prune(names, keep_days=10, protect=protected), [])


class WorldBackupCommandTestCase(RemoteCommandTestCase):
    """Runs the remote scripts against a fake port, with sudo, systemctl, tar and df stubbed on PATH."""

    def setUp(self) -> None:
        super().setUp()
        for sub in deploy.WORLD_DIRS:
            (self.root / "lib" / sub / "A-E").mkdir(parents=True)
            (self.root / "lib" / sub / "A-E" / f"{sub}.data").write_text(f"{sub} contents\n")
        (self.root / "backups").mkdir()
        self.bin = self.root.parent / "fakebin"
        self.bin.mkdir()
        self.log = self.root.parent / "calls.log"
        self.log.write_text("")
        real_tar, real_df = shutil.which("tar"), shutil.which("df")
        stubs = {
            "sudo": '#!/bin/sh\nprintf "%s\\n" "sudo $1" >> "$LOG"\n[ -z "$FAIL_SUDO" ] || exit 1\n'
                    '[ "$1" != "-v" ] || { [ -z "$BLOCK_SUDO_V" ] || sleep 30; exit 0; }\n'
                    '[ -z "$BEFORE_ROOT" ] || sh -c "$BEFORE_ROOT"\n'
                    'SUDO_UID=${FAKE_SUDO_UID:-$(id -u)} exec "$@"\n',
            "systemctl": '#!/bin/sh\necho "systemctl $*" >> "$LOG"\ncase "$1" in\n'
                         ' stop) [ -z "$FAIL_STOP" ] || exit 1\n'
                         '  [ -z "$SIGNAL_ON_STOP" ] || for sig in HUP INT TERM TSTP TTIN TTOU; do kill -$sig $PPID; done\n'
                         '  exit 0 ;;\n'
                         ' start) [ -z "$FAIL_START" ] || exit 1; exit 0 ;;\n'
                         ' is-active) [ -z "$NOT_ACTIVE" ] || exit 3; exit 0 ;;\n'
                         'esac\nexit 9\n',
            "tar": f'#!/bin/sh\n[ -z "$FAIL_TAR" ] || {{ echo "tar $*" >> "$LOG"; exit 2; }}\n'
                   f'[ -z "$TAR_EXIT_1" ] || [ "$1" != "-czf" ] || {{ {real_tar} "$@"; exit 1; }}\n'
                   f'[ -z "$TAR_EXIT_2" ] || [ "$1" != "-czf" ] || {{ {real_tar} "$@"; exit 2; }}\n'
                   f'[ -z "$TAR_SIGNALS_GROUP" ] || [ "$1" != "-czf" ] || '
                   f'for sig in HUP INT TERM PIPE TSTP; do kill -$sig 0; done\n'
                   f'exec {real_tar} "$@"\n',
            "sleep": f'#!/bin/sh\n[ -z "$LOG_SLEEP" ] || echo "sleep $*" >> "$LOG"\nexec {shutil.which("sleep")} "$@"\n',
            "df": f'#!/bin/sh\n[ -n "$FAKE_AVAIL" ] || exec {real_df} "$@"\n'
                  'echo "Filesystem 1024-blocks Used Available Capacity Mounted"\n'
                  'echo "/dev/x 100 0 $FAKE_AVAIL 1% /"\n',
        }
        for name, text in stubs.items():
            (self.bin / name).write_text(text)
            (self.bin / name).chmod(0o755)
        self.deploy_dir = self.root / "backups" / "deploy"

    def sh(self, command: str, **env) -> subprocess.CompletedProcess:
        local = command.replace(deploy.port_dir(LIVE), str(self.root))
        self.assertNotIn("/rots/", local)
        full_env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}", "LOG": str(self.log), **env}
        return subprocess.run(["sh", "-c", local], capture_output=True, text=True, env=full_env, timeout=60)

    def calls(self):
        return [line for line in self.log.read_text().splitlines() if not line.startswith("sudo")]


class WorldBackupCheckCommandTest(WorldBackupCommandTestCase):
    def test_passes_with_the_five_data_dirs_and_room_to_spare(self) -> None:
        result = self.sh(deploy.world_backup_check_command(LIVE))

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse(self.deploy_dir.exists(), "the check must not create anything")

    def test_refuses_a_missing_data_dir(self) -> None:
        shutil.rmtree(self.root / "lib" / "plrobjs")

        result = self.sh(deploy.world_backup_check_command(LIVE))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("lib/plrobjs", result.stdout)

    def test_refuses_a_symlinked_data_dir_because_tar_would_store_only_the_link(self) -> None:
        real = self.root.parent / "world-elsewhere"
        (self.root / "lib" / "world").rename(real)
        (self.root / "lib" / "world").symlink_to(real)

        result = self.sh(deploy.world_backup_check_command(LIVE))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("lib/world", result.stdout)

    def test_refuses_a_symlinked_backup_dir_so_nothing_is_written_outside_the_port(self) -> None:
        for link in ("backups/deploy", "backups"):
            with self.subTest(link=link):
                outside = self.root.parent / f"outside-{link.replace('/', '-')}"
                outside.mkdir()
                target = self.root / link
                if target.exists():
                    target.rename(self.root.parent / "moved-backups")
                target.symlink_to(outside)
                try:
                    result = self.sh(deploy.world_backup_check_command(LIVE))

                    self.assertNotEqual(result.returncode, 0, f"{link} as a symlink must be refused")
                    self.assertIn("symlink", result.stdout)
                finally:
                    target.unlink()
                    if link == "backups":
                        (self.root.parent / "moved-backups").rename(self.root / "backups")

    def test_refuses_a_backup_dir_that_is_not_a_directory(self) -> None:
        self.deploy_dir.write_text("oops")

        result = self.sh(deploy.world_backup_check_command(LIVE))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("backups/deploy", result.stdout)

    def test_refuses_when_free_space_does_not_cover_the_uncompressed_data(self) -> None:
        result = self.sh(deploy.world_backup_check_command(LIVE), FAKE_AVAIL="1")

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("free space", result.stdout)

    def test_refuses_a_backup_folder_it_cannot_write(self) -> None:
        self.deploy_dir.mkdir()
        self.deploy_dir.chmod(0o500)
        self.addCleanup(self.deploy_dir.chmod, 0o700)

        result = self.sh(deploy.world_backup_check_command(LIVE))

        self.assertNotEqual(result.returncode, 0)
        self.assertIn("not owned and writable", result.stdout)

    def test_refuses_when_backups_is_missing_or_unwritable(self) -> None:
        backups = self.root / "backups"
        backups.chmod(0o500)
        try:
            self.assertIn("cannot create", self.sh(deploy.world_backup_check_command(LIVE)).stdout)
        finally:
            backups.chmod(0o755)
        backups.rmdir()
        self.assertIn("cannot create", self.sh(deploy.world_backup_check_command(LIVE)).stdout,
                      "backups/ must already exist on the port")

    def test_folders_du_cannot_read_only_warn(self) -> None:
        # On the server lib/accounts/* is root's, mode 2770, so the ssh user's du exits 1 with a total.
        locked = self.root / "lib" / "accounts" / "A-E"
        locked.chmod(0)
        self.addCleanup(locked.chmod, 0o755)
        if os.access(locked, os.R_OK):
            self.skipTest("running as root: nothing is unreadable")

        result = self.sh(deploy.world_backup_check_command(LIVE))

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("warning: du could not read some data folders", result.stdout)

    def test_free_space_exactly_equal_to_the_data_is_not_enough(self) -> None:
        data = [str(self.root / "lib" / sub) for sub in deploy.WORLD_DIRS]
        need = subprocess.run(["du", "-sck", *data], capture_output=True, text=True).stdout.split()[-2]

        self.assertNotEqual(self.sh(deploy.world_backup_check_command(LIVE), FAKE_AVAIL=need).returncode, 0)
        self.assertEqual(self.sh(deploy.world_backup_check_command(LIVE),
                                 FAKE_AVAIL=str(int(need) + 1)).returncode, 0)


class WorldBackupListCommandTest(WorldBackupCommandTestCase):
    def test_lists_nothing_when_the_backup_dir_does_not_exist_yet(self) -> None:
        result = self.sh(deploy.world_backup_list_command(LIVE))

        self.assertEqual((result.returncode, result.stdout), (0, ""))

    def test_lists_file_names_in_the_backup_dir_only(self) -> None:
        self.deploy_dir.mkdir()
        (self.deploy_dir / "rots_world_26_12_14.tar.gz").write_text("x")
        (self.deploy_dir / "sub").mkdir()
        (self.deploy_dir / "sub" / "rots_world_20_01_01.tar.gz").write_text("x")

        result = self.sh(deploy.world_backup_list_command(LIVE))

        self.assertEqual(result.returncode, 0)
        self.assertEqual(sorted(result.stdout.split()), ["rots_world_26_12_14.tar.gz", "sub"])


class WorldBackupRemoteCommandTest(WorldBackupCommandTestCase):
    NAME = "rots_world_26_12_14.tar.gz"

    def run_backup(self, **env) -> subprocess.CompletedProcess:
        return self.sh(deploy.world_backup_command(LIVE, self.NAME, settle_seconds=0), **env)

    def test_stops_backs_up_then_starts_and_leaves_a_private_readable_archive(self) -> None:
        self.addCleanup(os.umask, os.umask(0o002))
        result = self.run_backup()

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls(), ["systemctl stop rotslive", "systemctl start rotslive",
                                        "systemctl is-active --quiet rotslive"])
        archive = self.deploy_dir / self.NAME
        self.assertEqual(oct(archive.stat().st_mode & 0o777), "0o600")
        self.assertEqual(oct(self.deploy_dir.stat().st_mode & 0o777), "0o700")
        self.assertFalse((self.deploy_dir / (self.NAME + ".partial")).exists())
        listing = subprocess.run(["tar", "-tzf", str(archive)], capture_output=True, text=True).stdout.split()
        for sub in deploy.WORLD_DIRS:
            self.assertIn(f"{sub}/A-E/{sub}.data", listing, f"{sub} missing from the archive")
        self.assertIn(str(archive), result.stdout)

    def test_asks_sudo_before_stopping_anything(self) -> None:
        self.run_backup()

        self.assertTrue(self.log.read_text().startswith("sudo -v\n"), self.log.read_text())

    def test_sudo_refused_stops_nothing_and_exits_20(self) -> None:
        result = self.run_backup(FAIL_SUDO="1")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertEqual(os.listdir(self.deploy_dir), [], "a refused sudo must leave no .partial behind")

    def test_an_existing_backup_name_is_refused_before_anything_stops(self) -> None:
        self.deploy_dir.mkdir()
        (self.deploy_dir / self.NAME).write_text("earlier backup")

        result = self.run_backup()

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertEqual((self.deploy_dir / self.NAME).read_text(), "earlier backup")

    def test_failed_stop_exits_21_without_backing_up_or_starting(self) -> None:
        result = self.run_backup(FAIL_STOP="1")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_STOP_FAILED)
        self.assertEqual(self.calls(), ["systemctl stop rotslive"])
        self.assertEqual(os.listdir(self.deploy_dir), [], "a failed stop must leave no .partial behind")

    def test_failed_backup_leaves_the_game_stopped_and_removes_the_partial_file(self) -> None:
        result = self.run_backup(FAIL_TAR="1")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_FAILED)
        self.assertNotIn("systemctl start rotslive", self.calls(), "the game must stay stopped without a backup")
        self.assertEqual(os.listdir(self.deploy_dir), [])

    def test_an_unreadable_archive_counts_as_a_failed_backup(self) -> None:
        # tar "succeeds" but writes garbage: the listing check must catch it.
        (self.bin / "tar").write_text('#!/bin/sh\ncase "$1" in -tzf) exit 2 ;; esac\necho junk\n')

        result = self.run_backup()

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_FAILED)
        self.assertNotIn("systemctl start rotslive", self.calls())
        self.assertEqual(os.listdir(self.deploy_dir), [])

    def test_failed_start_exits_23_and_keeps_the_backup(self) -> None:
        for flag in ("FAIL_START", "NOT_ACTIVE"):
            with self.subTest(flag=flag):
                for leftover in self.deploy_dir.glob("*"):
                    leftover.unlink()
                result = self.run_backup(**{flag: "1"})

                self.assertEqual(result.returncode, deploy.WORLD_BACKUP_START_FAILED)
                self.assertTrue((self.deploy_dir / self.NAME).exists())

    def test_hangup_interrupt_and_term_during_the_stop_do_not_strand_the_game(self) -> None:
        result = self.run_backup(SIGNAL_ON_STOP="1")

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("systemctl start rotslive", self.calls(), "a dropped connection must not leave the game down")
        self.assertTrue((self.deploy_dir / self.NAME).exists())

    def test_a_backup_folder_swapped_for_a_symlink_after_the_check_is_refused_before_anything_stops(self) -> None:
        outside = self.root.parent / "attacker"
        outside.mkdir()
        self.deploy_dir.symlink_to(outside)

        result = self.run_backup()

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertEqual(os.listdir(outside), [], "nothing may be written through the swapped folder")

    def test_a_backups_folder_swapped_for_a_symlink_gets_nothing_made_in_it(self) -> None:
        outside = self.root.parent / "elsewhere"
        outside.mkdir()
        (self.root / "backups").rmdir()
        (self.root / "backups").symlink_to(outside)

        result = self.run_backup()

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(os.listdir(outside), [], "not even an empty folder may be made outside the port")
        self.assertEqual(self.calls(), [])

    def test_a_planted_symlink_at_the_partial_name_is_refused(self) -> None:
        self.deploy_dir.mkdir(mode=0o700)
        victim = self.root.parent / "victim"
        (self.deploy_dir / (self.NAME + ".partial")).symlink_to(victim)

        result = self.run_backup()

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertFalse(victim.exists(), "a dangling symlink must not be followed")

    def test_root_refuses_when_the_folder_changes_between_sudo_and_the_stop(self) -> None:
        for change in ("chmod 755 .", "rm ./*.partial", "ln -s /etc/passwd ./x && rm ./*.partial && "
                       "mv ./x ./rots_world_26_12_14.tar.gz.partial"):
            with self.subTest(change=change):
                result = self.run_backup(BEFORE_ROOT=change)

                self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED, result.stdout)
                self.assertEqual(self.calls(), [], "root must check the folder before stopping the game")
                shutil.rmtree(self.deploy_dir)

    def test_a_backup_folder_renamed_and_replaced_after_the_ssh_user_checked_it_stops_nothing(self) -> None:
        moved = self.root / "backups" / "moved"
        decoy = self.root.parent / "decoy"
        decoy.mkdir()
        result = self.run_backup(BEFORE_ROOT=f"mv {self.deploy_dir} {moved} && ln -s {decoy} {self.deploy_dir}")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED, result.stdout)
        self.assertEqual(self.calls(), [])
        self.assertEqual(os.listdir(decoy), [], "nothing may be written through the replacement")
        self.assertFalse((moved / self.NAME).exists())

    def test_ctrl_c_at_the_password_prompt_reports_not_stopped_and_leaves_no_partial(self) -> None:
        local = deploy.world_backup_command(LIVE, self.NAME, settle_seconds=0).replace(deploy.port_dir(LIVE),
                                                                                      str(self.root))
        env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}", "LOG": str(self.log), "BLOCK_SUDO_V": "1"}
        process = subprocess.Popen(["sh", "-c", local], env=env, start_new_session=True,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        deadline = time.time() + 10
        try:
            while "sudo -v" not in self.log.read_text() and time.time() < deadline:
                time.sleep(0.05)
            self.assertIn("sudo -v", self.log.read_text(), "the script never reached the password prompt")
            os.killpg(process.pid, signal.SIGINT)
            process.communicate(timeout=30)
        finally:
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGKILL)
                process.communicate()

        self.assertEqual(process.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertEqual(os.listdir(self.deploy_dir), [], "no .partial may be left to push later names to _2")

    def test_not_enough_free_space_right_before_the_stop_stops_nothing(self) -> None:
        result = self.run_backup(FAKE_AVAIL="1")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertIn("free space", result.stdout)
        self.assertEqual(self.calls(), [])

    def test_a_file_changing_during_the_tar_only_warns_when_the_archive_checks_out(self) -> None:
        result = self.run_backup(TAR_EXIT_1="1")

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("changed while it was read", result.stdout)
        self.assertIn("systemctl start rotslive", self.calls())
        self.assertTrue((self.deploy_dir / self.NAME).exists())

    def test_the_backup_folder_loses_the_inherited_setgid_bit(self) -> None:
        (self.root / "backups").chmod(0o2775)

        self.assertEqual(self.run_backup().returncode, 0)

        self.assertEqual(oct(self.deploy_dir.stat().st_mode & 0o7777), "0o700")

    def test_a_leftover_partial_with_content_is_refused_and_kept(self) -> None:
        self.deploy_dir.mkdir(mode=0o700)
        leftover = self.deploy_dir / (self.NAME + ".partial")
        leftover.write_text("half an old archive")

        result = self.run_backup()

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertEqual(leftover.read_text(), "half an old archive")

    def test_an_existing_open_backup_folder_is_made_private(self) -> None:
        self.deploy_dir.mkdir()
        self.deploy_dir.chmod(0o755)

        self.assertEqual(self.run_backup().returncode, 0)

        self.assertEqual(oct(self.deploy_dir.stat().st_mode & 0o7777), "0o700")

    def test_waits_for_the_service_to_settle_before_checking_it(self) -> None:
        result = self.sh(deploy.world_backup_command(LIVE, self.NAME), LOG_SLEEP="1")

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(self.calls()[1:], ["systemctl start rotslive", f"sleep {deploy.WORLD_START_SETTLE_SECONDS}",
                                            "systemctl is-active --quiet rotslive"])

    def test_signals_to_the_whole_process_group_during_the_tar_do_not_strand_the_game(self) -> None:
        local = deploy.world_backup_command(LIVE, self.NAME, settle_seconds=0).replace(deploy.port_dir(LIVE),
                                                                                      str(self.root))
        env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}", "LOG": str(self.log),
               "TAR_SIGNALS_GROUP": "1"}
        result = subprocess.run(["sh", "-c", local], env=env, start_new_session=True, capture_output=True,
                                text=True, timeout=60)

        self.assertIn("systemctl start rotslive", self.calls(), "the tar and both shells must ignore the signals")
        self.assertTrue((self.deploy_dir / self.NAME).exists(), result.stdout + result.stderr)
        self.assertEqual(result.returncode, 0)

    def test_a_closed_output_pipe_after_the_stop_does_not_strand_the_game(self) -> None:
        # ssh -t without a terminal on stdin gives no pty: a lost connection is then a closed pipe.
        local = deploy.world_backup_command(LIVE, self.NAME, settle_seconds=0).replace(deploy.port_dir(LIVE),
                                                                                      str(self.root))
        env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}", "LOG": str(self.log)}
        subprocess.run(["sh", "-c", f"( {local} ) | head -n 1 > /dev/null"], env=env, start_new_session=True,
                       capture_output=True, timeout=60)
        deadline = time.time() + 20
        while "systemctl is-active" not in self.log.read_text() and time.time() < deadline:
            time.sleep(0.05)

        self.assertIn("systemctl start rotslive", self.calls(), "SIGPIPE must not kill the script after the stop")
        self.assertTrue((self.deploy_dir / self.NAME).exists())

    def test_tar_fatal_error_with_a_listable_archive_is_a_failure(self) -> None:
        # tar's exit 2 (e.g. an unreadable file skipped) can still leave an archive that lists fine.
        result = self.run_backup(TAR_EXIT_2="1")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_FAILED)
        self.assertNotIn("systemctl start rotslive", self.calls())
        self.assertEqual(os.listdir(self.deploy_dir), [])

    def test_works_when_the_port_path_has_a_symlinked_component(self) -> None:
        link = self.root.parent / "port-link"
        link.symlink_to(self.root)
        local = deploy.world_backup_command(LIVE, self.NAME, settle_seconds=0).replace(deploy.port_dir(LIVE),
                                                                                      str(link))
        env = {**os.environ, "PATH": f"{self.bin}:{os.environ['PATH']}", "LOG": str(self.log)}
        result = subprocess.run(["sh", "-c", local], env=env, capture_output=True, text=True, timeout=60)

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertTrue((self.deploy_dir / self.NAME).exists())

    def test_root_refuses_a_folder_owned_by_someone_other_than_the_sudo_user(self) -> None:
        result = self.run_backup(FAKE_SUDO_UID="54321")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])

    def test_root_refuses_a_partial_swapped_for_a_symlink_to_an_empty_file(self) -> None:
        bait = self.root.parent / "bait"
        bait.write_text("")
        result = self.run_backup(BEFORE_ROOT=f"rm ./*.partial && ln -s {bait} ./{self.NAME}.partial")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertEqual(bait.stat().st_size, 0, "root must not write through the symlink")

    def test_root_refuses_a_partial_that_is_no_longer_empty(self) -> None:
        result = self.run_backup(BEFORE_ROOT=f"echo x > ./{self.NAME}.partial")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])

    def test_root_refuses_when_the_final_name_appeared_meanwhile(self) -> None:
        result = self.run_backup(BEFORE_ROOT=f"echo earlier > ./{self.NAME}")

        self.assertEqual(result.returncode, deploy.WORLD_BACKUP_NOT_STOPPED)
        self.assertEqual(self.calls(), [])
        self.assertEqual((self.deploy_dir / self.NAME).read_text(), "earlier\n", "an earlier backup must survive")

    def test_refuses_a_name_the_prune_step_would_not_recognise(self) -> None:
        for name in ("rots_world_26_12_14.tar", "../x.tar.gz", "rots_world_26_12_14_1.tar.gz"):
            with self.subTest(name=name), self.assertRaises(deploy.DeployError):
                deploy.world_backup_command(LIVE, name)

    def test_an_env_without_a_service_has_no_world_backup_command(self) -> None:
        with self.assertRaises(deploy.DeployError):
            deploy.world_backup_command(TEST_ENV, self.NAME)


class WorldBackupPruneCommandTest(WorldBackupCommandTestCase):
    def test_removes_only_the_named_files_in_the_backup_dir(self) -> None:
        self.deploy_dir.mkdir()
        for name in ("rots_world_20_01_01.tar.gz", "rots_world_20_01_02.tar.gz", "rots_world_26_12_14.tar.gz"):
            (self.deploy_dir / name).write_text("x")
        (self.root / "backups" / "rots_world_20_01_01.tar.gz").write_text("not ours")

        result = self.sh(deploy.world_backup_prune_command(
            LIVE, ["rots_world_20_01_01.tar.gz", "rots_world_20_01_02.tar.gz"]))

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(os.listdir(self.deploy_dir), ["rots_world_26_12_14.tar.gz"])
        self.assertTrue((self.root / "backups" / "rots_world_20_01_01.tar.gz").exists())

    def test_refuses_to_prune_through_a_swapped_backup_folder(self) -> None:
        outside = self.root.parent / "elsewhere"
        outside.mkdir()
        (outside / "rots_world_20_01_01.tar.gz").write_text("someone else's")
        self.deploy_dir.symlink_to(outside)

        result = self.sh(deploy.world_backup_prune_command(LIVE, ["rots_world_20_01_01.tar.gz"]))

        self.assertNotEqual(result.returncode, 0)
        self.assertTrue((outside / "rots_world_20_01_01.tar.gz").exists())

    def test_refuses_names_it_does_not_own(self) -> None:
        for name in ("../../lib/world", "*", "rots_world_20_01_01.tar.gz.partial", "-rf"):
            with self.subTest(name=name), self.assertRaises(deploy.DeployError):
                deploy.world_backup_prune_command(LIVE, ["rots_world_20_01_01.tar.gz", name])


class WorldBackupDeployTest(DeployTest):
    LISTING = "\n".join(["rots_world_26_09_13.tar.gz"] + [f"rots_world_26_08_{d:02d}.tar.gz" for d in range(1, 11)])

    def world_backup_call(self):
        return [call for call in self.runner.calls if call[0] == "remote" and "systemctl stop" in call[1]][0]

    def test_runs_the_checks_in_step_3_and_stop_backup_start_then_prune_after_the_tag(self) -> None:
        runner = FakeRunner(listing=self.LISTING)

        self.assertEqual(self.run_deploy("test", runner=runner, restart=True, world_backup=True), 0)

        self.assertEqual(self.runner.kinds(), ["connect", "dirs", "links", "unfinished", "unwritable", "wb-check",
                                               "wb-list", "backup", "mark", "sftp", "edit", "build", "finish",
                                               "world-backup", "wb-list", "wb-prune", "close"])
        self.assertTrue(self.world_backup_call()[2], "the stop/backup/start must run on a tty so sudo can prompt")
        self.assertNotIn("restart", self.runner.kinds(), "the world backup replaces the plain restart")
        self.assertIn("rots_world_26_09_13_2.tar.gz", self.world_backup_call()[1],
                      "today's name is taken, so this backup must be _2")
        prune = [call for call in self.runner.calls if call[0] == "remote" and "rm -f --" in call[1]][0]
        self.assertIn("rots_world_26_08_01.tar.gz", prune[1])
        self.assertNotIn("rots_world_26_08_02.tar.gz", prune[1])
        self.assertIn("/rots/dev-building4802/backups/deploy/rots_world_26_09_13_2.tar.gz", self.text())
        self.assertIn("Restarted rotsbuilding", self.text())

    def test_never_prunes_the_backup_it_just_made_even_when_later_dates_exist(self) -> None:
        later = [f"rots_world_26_10_{d:02d}.tar.gz" for d in range(1, 11)]
        runner = FakeRunner(listing=["\n".join(later), "\n".join(later + ["rots_world_26_09_13.tar.gz"])])

        self.assertEqual(self.run_deploy("test", runner=runner, restart=True, world_backup=True), 0)

        self.assertNotIn("wb-prune", self.runner.kinds(),
                         "the only backup outside the 10 newest days is today's, which must be kept")

    def test_no_prune_when_there_are_ten_or_fewer_backup_days(self) -> None:
        self.assertEqual(self.run_deploy("test", restart=True, world_backup=True), 0)

        self.assertNotIn("wb-prune", self.runner.kinds())

    def test_a_failed_check_stops_the_deploy_before_anything_is_uploaded(self) -> None:
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote" and "free space" in call[1])

        self.assertEqual(self.run_deploy("test", runner=runner, restart=True, world_backup=True), 1)

        self.assertNotIn("sftp", self.runner.kinds())
        self.assertIn("FAILED at step 3", self.text())

    def failed_at_step_9(self, status):
        runner = FakeRunner(fail_when=lambda call: call[0] == "remote" and "systemctl stop" in call[1],
                            fail_status=status)
        self.assertEqual(self.run_deploy("live", runner=runner, restart=True, world_backup=True), 1)
        self.assertNotIn("wb-prune", self.runner.kinds())
        self.assertNotIn("Deployed abc1234", self.text())
        return self.text()

    def test_refused_sudo_says_the_game_was_not_stopped(self) -> None:
        text = self.failed_at_step_9(deploy.WORLD_BACKUP_NOT_STOPPED)

        self.assertIn("was not stopped", text)
        self.assertIn("sudo systemctl restart rotslive", text)

    def test_failed_stop_says_to_check_the_service(self) -> None:
        text = self.failed_at_step_9(deploy.WORLD_BACKUP_STOP_FAILED)

        self.assertIn("systemctl status rotslive", text)

    def test_failed_backup_says_the_game_is_stopped_and_how_to_start_it(self) -> None:
        text = self.failed_at_step_9(deploy.WORLD_BACKUP_FAILED)

        self.assertIn("STOPPED", text)
        self.assertIn("sudo systemctl start rotslive", text)

    def test_failed_start_names_the_backup_and_the_service(self) -> None:
        text = self.failed_at_step_9(deploy.WORLD_BACKUP_START_FAILED)

        self.assertIn("/rots/live-default3791/backups/deploy/rots_world_26_09_13.tar.gz", text)
        self.assertIn("did not start", text)
        self.assertIn("systemctl status rotslive", text)

    def test_any_other_failure_says_the_state_is_unknown(self) -> None:
        for status in (1, 137, 254):
            with self.subTest(status=status):
                text = self.failed_at_step_9(status)

                self.assertIn("systemctl status rotslive", text)
                self.assertIn("backups/deploy", text)
                self.assertIn("unknown", text)
                self.assertNotIn("STOPPED", text)

    def test_lost_connection_says_the_server_carries_on_and_what_to_check(self) -> None:
        text = self.failed_at_step_9(deploy.SSH_CONNECTION_LOST)

        self.assertIn("lost the connection (status 255)", text)
        self.assertIn("carries on", text)
        self.assertIn("STOPPED if the backup fails", text)
        self.assertIn("nothing was stopped", text)
        # Mid-tar only the .partial exists and the game looks stopped: the report must say to wait.
        self.assertIn("Do NOT start or restart rotslive by hand while "
                      "/rots/live-default3791/backups/deploy/rots_world_26_09_13.tar.gz.partial exists", text)
        self.assertIn("In a minute", text)
        self.assertIn("ls -l /rots/live-default3791/backups/deploy ", text)
        self.assertIn("systemctl status rotslive", text)
        self.assertIn("pgrep -a tar", text)
        self.assertIn("an empty one is a leftover", text)
        self.assertIn("a non-empty one means the backup died and rotslive may be STOPPED", text)
        self.assertNotIn("unknown", text)

    def test_interrupt_during_the_world_backup_says_the_server_carries_on(self) -> None:
        runner = FakeRunner()
        real_remote = runner.remote

        def remote(command, capture=False, tty=False):
            if "systemctl stop" in command:
                raise KeyboardInterrupt
            return real_remote(command, capture, tty)
        runner.remote = remote

        self.assertEqual(self.run_deploy("live", runner=runner, restart=True, world_backup=True), 130)

        self.assertIn("carries on", self.text())
        self.assertIn("systemctl status rotslive", self.text())

    def test_interrupt_while_pruning_says_only_the_prune_was_cut_short(self) -> None:
        runner = FakeRunner(listing=self.LISTING)
        real_remote = runner.remote

        def remote(command, capture=False, tty=False):
            if "rm -f --" in command:
                raise KeyboardInterrupt
            return real_remote(command, capture, tty)
        runner.remote = remote

        self.assertEqual(self.run_deploy("test", runner=runner, restart=True, world_backup=True), 130)

        self.assertIn("FAILED at step 10 (prune world backups)", self.text())
        self.assertIn("only removing old world backups did not", self.text())
        self.assertNotIn("revert", self.text())

    def test_failed_tag_says_a_plain_restart_skips_the_world_backup(self) -> None:
        checkout = FakeCheckout()
        checkout.create_tag = mock.Mock(side_effect=deploy.DeployError("tag boom"))

        self.assertEqual(self.run_deploy("live", checkout=checkout, restart=True, world_backup=True), 1)

        self.assertNotIn("world-backup", self.runner.kinds())
        self.assertIn("WITHOUT a world backup", self.text())

    def test_a_failed_prune_only_warns(self) -> None:
        runner = FakeRunner(listing=self.LISTING, fail_when=lambda call: call[0] == "remote" and "rm -f --" in call[1])

        self.assertEqual(self.run_deploy("test", runner=runner, restart=True, world_backup=True), 0)

        self.assertIn("warning: old world backups were not removed", self.text())
        self.assertIn("Deployed abc1234", self.text())

    def test_dry_run_prints_the_world_backup_steps_and_runs_nothing(self) -> None:
        self.assertEqual(self.run_deploy("live", dry_run=True, restart=True, world_backup=True), 0)

        self.assertEqual(self.runner.kinds(), ["close"])
        self.assertIn("free space", self.text())
        self.assertIn("systemctl stop rotslive", self.text())
        self.assertIn("keeps the 10 newest backup days", self.text())
        self.assertNotIn("systemctl restart", self.text(), "the world backup replaces the plain restart")
        self.assertNotIn("== 9. restart", self.text())


class WorldBackupArgumentsTest(unittest.TestCase):
    def assert_refused(self, argv, message):
        stderr = io.StringIO()
        with contextlib.redirect_stderr(stderr), self.assertRaises(SystemExit):
            deploy.main(argv)
        self.assertIn(message, stderr.getvalue())

    def test_world_backup_needs_restart(self) -> None:
        self.assert_refused(["deploy", "live", "someone@example.org", "2222", "--world-backup"],
                            "--world-backup needs --restart")

    def test_world_backup_is_refused_where_restart_is(self) -> None:
        self.assert_refused(["deploy", "zzz-forge-test", "someone@example.org", "2222", "--restart",
                             "--world-backup"], "--restart is not available")

    def test_revert_has_no_world_backup_flag(self) -> None:
        self.assert_refused(["revert", "live", "someone@example.org", "2222", "--world-backup"], "unrecognized")

    def test_wires_world_backup_into_deploy(self) -> None:
        for flags, expected in (([], False), (["--world-backup"], True)):
            with self.subTest(flags=flags), mock.patch.object(deploy, "deploy", return_value=0) as run:
                self.assertEqual(deploy.main(["deploy", "live", "someone@example.org", "2222", "--restart", *flags]),
                                 0)

                self.assertEqual(run.call_args.kwargs["world_backup"], expected)


if __name__ == "__main__":
    unittest.main()
