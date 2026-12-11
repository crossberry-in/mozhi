#!/usr/bin/env python3
"""Generate the public Mozhi site activity feed from GitHub commit history."""
from __future__ import annotations

import json
import os
import sys
import urllib.error
import urllib.request
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "public" / "api"
REPOSITORIES = ("crossberry-in/mozhi", "crossberry-in/mozhi-doc")
LIMIT_PER_REPO = 12


def github_commits(repository: str) -> list[dict]:
    url = f"https://api.github.com/repos/{repository}/commits?per_page={LIMIT_PER_REPO}"
    headers = {
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "Mozhi-Official-Site-Activity",
    }
    token = os.environ.get("GITHUB_TOKEN", "")
    if token:
        headers["Authorization"] = f"Bearer {token}"
    request = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(request, timeout=20) as response:
        payload = json.load(response)

    items = []
    for entry in payload:
        commit = entry.get("commit") or {}
        author = commit.get("author") or {}
        actor = entry.get("author") or {}
        items.append({
            "sha": entry.get("sha", ""),
            "short_sha": (entry.get("sha") or "")[:7],
            "message": (commit.get("message") or "").splitlines()[0][:240],
            "author": (actor.get("login") or author.get("name") or "Contributor")[:80],
            "avatar_url": actor.get("avatar_url"),
            "committed_at": author.get("date"),
            "url": entry.get("html_url"),
            "repository": repository,
        })
    return items


def write_if_changed(path: Path, payload: dict) -> bool:
    path.parent.mkdir(parents=True, exist_ok=True)
    content = json.dumps(payload, ensure_ascii=False, indent=2) + "\n"
    if path.exists() and path.read_text(encoding="utf-8") == content:
        return False
    path.write_text(content, encoding="utf-8")
    return True


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    items: list[dict] = []
    errors: list[str] = []
    for repository in REPOSITORIES:
        try:
            items.extend(github_commits(repository))
        except (urllib.error.URLError, urllib.error.HTTPError, TimeoutError, ValueError) as exc:
            errors.append(f"{repository}: {type(exc).__name__}")

    if errors and not items:
        print("Could not retrieve commit history: " + "; ".join(errors), file=sys.stderr)
        return 1

    items.sort(key=lambda item: item.get("committed_at") or "", reverse=True)
    items = items[:20]
    activity_path = OUT / "activity.json"
    previous = {}
    if activity_path.exists():
        try:
            previous = json.loads(activity_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            previous = {}
    same_items = previous.get("items") == items and previous.get("repositories") == list(REPOSITORIES)
    updated_at = previous.get("updated_at") if same_items else datetime.now(timezone.utc).isoformat()
    activity = {
        "ok": True,
        "updated_at": updated_at,
        "repositories": list(REPOSITORIES),
        "items": items,
        "partial": bool(errors),
        "warnings": errors,
    }
    health = {
        "ok": not errors,
        "service": "mozhi-site-activity",
        "runtime": "GitHub Actions / Python",
        "repositories": list(REPOSITORIES),
        "feed_updated_at": updated_at,
        "partial": bool(errors),
    }

    changed = write_if_changed(OUT / "activity.json", activity)
    # Keep the timestamp stable when commits are unchanged, avoiding needless site deploys.
    write_if_changed(OUT / "health.json", health)
    print(f"Activity entries: {len(items)}; feed changed: {changed}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
