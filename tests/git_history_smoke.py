#!/usr/bin/env python3
"""Keep NoTaker open through a real identity-only Git checkout in a private library."""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

from formatting_smoke import body
from gui_smoke import Scenario, require, wait_for
from performance_smoke import events

OLD_ID = "11111111-1111-4111-8111-111111111111"
NEW_ID = "22222222-2222-4222-8222-222222222222"


def digest_tree(path):
    return {
        str(p.relative_to(path)): hashlib.sha256(p.read_bytes()).hexdigest()
        for p in path.rglob("*")
        if p.is_file()
    }


def run(args):
    args.notes = 0
    with tempfile.TemporaryDirectory(prefix="ntgit-") as runtime:
        os.chmod(runtime, 0o700)
        s = Scenario(args, runtime)
        try:
            journal = s.library / "Journal" / "identity.md"
            metadata = s.library / ".notaker" / "metadata"
            journal.parent.mkdir(parents=True)
            metadata.mkdir(parents=True)
            original = (
                "# Same note\n\nIdentical bytes, title and path across Git commits.\n"
            )
            journal.write_text(original)

            def sidecar(identity):
                (metadata / f"{identity}.json").write_text(
                    json.dumps(
                        {
                            "id": identity,
                            "title": "Same note",
                            "kind": "journal",
                            "created": "2026-01-01T00:00:00Z",
                            "modified": "2026-01-01T00:00:00Z",
                            "path": "Journal/identity.md",
                            "managed_front_matter": False,
                        },
                        indent=2,
                    )
                    + "\n"
                )

            def git(*argv):
                return (
                    s.run(
                        [
                            "git",
                            "-c",
                            "user.name=NoTaker GUI Test",
                            "-c",
                            "user.email=notaker-test@localhost",
                            "-c",
                            "commit.gpgsign=false",
                            "-c",
                            "core.hooksPath=/dev/null",
                            "-C",
                            s.library,
                            *argv,
                        ]
                    )
                    .stdout.decode()
                    .strip()
                )

            git("init", "--initial-branch=main")
            sidecar(OLD_ID)
            git("add", "Journal/identity.md", ".notaker/metadata")
            git("commit", "-m", "Original document identity")
            old_commit = git("rev-parse", "HEAD")
            (metadata / f"{OLD_ID}.json").unlink()
            sidecar(NEW_ID)
            git("add", ".notaker/metadata")
            git("commit", "-m", "Replace identity without changing note bytes")
            new_commit = git("rev-parse", "HEAD")
            require(
                git("diff", old_commit, new_commit, "--", "Journal/identity.md") == "",
                "Git fixture unexpectedly changes note bytes",
            )
            git("checkout", "--detach", old_commit)
            s.start()
            trace = s.root / "events.jsonl"
            s.env["NOTAKER_TRACE_PRESENTATION"] = str(trace)
            app = s.launch([args.binary.resolve(), "--library", s.library], "app")
            s.focus("notaker")
            s.copied_text(b"Identical bytes")

            # Leave a real undo entry and durable history for the old identity,
            # but restore exactly the tracked note bytes before checkout.
            marker = "Old identity edit that must never reappear.\n"
            s.clipboard("text/plain;charset=utf-8", marker.encode(), "old-edit")
            wait_for(
                "old fixture clipboard",
                lambda: s.run(["wl-paste", "--no-newline"]).stdout == marker.encode(),
            )
            s.key("End", ctrl=True)
            s.key("v", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "old identity edit saved", lambda: body(journal) == original + marker
            )
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "old undo restores tracked bytes", lambda: body(journal) == original
            )
            old_history = s.library / ".notaker" / "history" / OLD_ID
            wait_for(
                "old identity revision",
                lambda: any(
                    (data := json.loads(path.read_text())).get("sequence", 0) >= 3
                    and (old_history / data["path"]).read_text() == original
                    for path in old_history.glob("*.revision.json")
                ),
            )
            prior_history = digest_tree(old_history)
            prior_events = len(events(trace))

            # Force is limited to this disposable fixture: the old sidecar's
            # modified timestamp changed when the preceding edit was saved.
            git("checkout", "--force", "--detach", new_commit)
            updated = wait_for(
                "identity-only Git checkout observed",
                lambda: next(
                    (
                        e
                        for e in events(trace)[prior_events:]
                        if e.get("event") == "external_note_updated"
                        and e.get("id") == NEW_ID
                        and e.get("identity_changed") is True
                    ),
                    None,
                ),
                timeout=20,
            )
            require(
                body(journal) == original, "Identity replacement changed note bytes"
            )
            s.key("y", ctrl=True)
            s.key("s", ctrl=True)
            time.sleep(0.5)
            require(body(journal) == original, "Old identity redo survived replacement")
            s.key("z", ctrl=True)
            s.key("s", ctrl=True)
            time.sleep(0.5)
            require(body(journal) == original, "Old identity undo survived replacement")
            s.screenshot("01-identity-replaced")

            addition = "New identity edit saved after checkout.\n"
            s.clipboard("text/plain;charset=utf-8", addition.encode(), "new-edit")
            wait_for(
                "new fixture clipboard",
                lambda: s.run(["wl-paste", "--no-newline"]).stdout == addition.encode(),
            )
            s.key("End", ctrl=True)
            s.key("v", ctrl=True)
            s.key("s", ctrl=True)
            wait_for(
                "new identity edit saved", lambda: body(journal) == original + addition
            )
            new_history = s.library / ".notaker" / "history" / NEW_ID
            wait_for(
                "new identity history", lambda: any(new_history.glob("*.revision.json"))
            )
            require(
                not (metadata / f"{OLD_ID}.json").exists(),
                "Old sidecar was resurrected",
            )
            require(
                sorted(p.stem for p in metadata.glob("*.json")) == [NEW_ID],
                "Unexpected document identity after new save",
            )
            require(
                digest_tree(old_history) == prior_history,
                "New save modified old identity history",
            )
            revisions = [
                json.loads(p.read_text()) for p in new_history.glob("*.revision.json")
            ]
            require(
                all(r["document_id"] == NEW_ID for r in revisions),
                "New history contains a previous document identity",
            )
            require(
                any(addition in p.read_text() for p in new_history.glob("*.md")),
                "New revision does not contain saved edit",
            )
            s.key("h", ctrl=True)
            time.sleep(0.3)
            s.screenshot("02-new-identity-history")
            s.key("q", ctrl=True)
            require(app.wait(timeout=10) == 0, "Application failed clean close")
            require(
                not (metadata / f"{OLD_ID}.json").exists(),
                "Close resurrected old sidecar",
            )
            require(
                digest_tree(old_history) == prior_history,
                "Close modified old identity history",
            )
            (s.root / "result.json").write_text(
                json.dumps(
                    {
                        "old_commit": old_commit,
                        "new_commit": new_commit,
                        "old_id": OLD_ID,
                        "new_id": NEW_ID,
                        "identical_note_bytes_across_commits": True,
                        "identity_only_checkout_observed": updated,
                        "old_undo_discarded": True,
                        "old_redo_discarded": True,
                        "new_sidecar_only": True,
                        "old_history_unchanged": True,
                        "new_history_scoped": True,
                        "old_history_files": len(prior_history),
                        "new_revisions": len(revisions),
                    },
                    indent=2,
                )
                + "\n"
            )
            s.record(
                "Live Git identity-only checkout resets undo and scopes subsequent saves/history to the replacement identity"
            )
        except Exception:
            try:
                s.screenshot("99-failure")
            except (OSError, RuntimeError, subprocess.SubprocessError):
                pass
            raise
        finally:
            s.cleanup()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", type=Path, default=Path("build-release/notaker"))
    parser.add_argument("--artifacts", type=Path, required=True)
    parser.add_argument("--umbriel", default=shutil.which("umbriel"))
    run(parser.parse_args())
