from __future__ import annotations

import asyncio
import os
from contextlib import asynccontextmanager, suppress
from datetime import datetime, timezone
from typing import Any

import httpx
from fastapi import FastAPI, HTTPException, Request
from fastapi.middleware.cors import CORSMiddleware

REPOSITORY = os.getenv("GITHUB_REPOSITORY", "crossberry-in/mozhi")
BRANCH = os.getenv("GITHUB_BRANCH", "main")
GITHUB_TOKEN = os.getenv("GITHUB_TOKEN", "").strip()
POLL_SECONDS = max(30, int(os.getenv("POLL_SECONDS", "60")))
MAX_COMMITS = 20

cache: list[dict[str, Any]] = []
state: dict[str, Any] = {
    "last_poll_at": None,
    "last_success_at": None,
    "last_error": None,
    "configured": bool(GITHUB_TOKEN),
}
stop_event = asyncio.Event()


def github_headers() -> dict[str, str]:
    headers = {
        "Accept": "application/vnd.github+json",
        "X-GitHub-Api-Version": "2022-11-28",
        "User-Agent": "Mozhi-Official-Site-Activity",
    }
    if GITHUB_TOKEN:
        headers["Authorization"] = f"Bearer {GITHUB_TOKEN}"
    return headers


async def poll_commits() -> None:
    url = f"https://api.github.com/repos/{REPOSITORY}/commits"
    params = {"sha": BRANCH, "per_page": str(MAX_COMMITS)}
    async with httpx.AsyncClient(timeout=15.0, follow_redirects=True) as client:
        response = await client.get(url, params=params, headers=github_headers())
        if response.status_code == 404 and not GITHUB_TOKEN:
            raise RuntimeError("Private repository access requires GITHUB_TOKEN.")
        response.raise_for_status()
        payload = response.json()

    fresh: list[dict[str, Any]] = []
    for item in payload:
        commit = item.get("commit") or {}
        author = commit.get("author") or {}
        actor = item.get("author") or {}
        fresh.append({
            "sha": (item.get("sha") or "")[:40],
            "short_sha": (item.get("sha") or "")[:7],
            "message": (commit.get("message") or "").splitlines()[0][:240],
            "author": (actor.get("login") or author.get("name") or "Mozhi contributor")[:80],
            "avatar_url": actor.get("avatar_url"),
            "committed_at": author.get("date"),
            "url": item.get("html_url"),
            "repository": REPOSITORY,
            "branch": BRANCH,
        })

    cache[:] = fresh
    now = datetime.now(timezone.utc).isoformat()
    state.update({
        "last_poll_at": now,
        "last_success_at": now,
        "last_error": None,
        "configured": True,
    })


async def poll_loop() -> None:
    while not stop_event.is_set():
        try:
            await poll_commits()
        except Exception as exc:
            # Keep diagnostics useful without returning credentials or response bodies.
            state["last_poll_at"] = datetime.now(timezone.utc).isoformat()
            state["last_error"] = type(exc).__name__ + ": " + str(exc)[:180]
            state["configured"] = bool(GITHUB_TOKEN)
        try:
            await asyncio.wait_for(stop_event.wait(), timeout=POLL_SECONDS)
        except asyncio.TimeoutError:
            pass


@asynccontextmanager
async def lifespan(_: FastAPI):
    task = asyncio.create_task(poll_loop())
    yield
    stop_event.set()
    task.cancel()
    with suppress(asyncio.CancelledError):
        await task


app = FastAPI(
    title="Mozhi Background API",
    version="1.0.0",
    docs_url=None,
    redoc_url=None,
    lifespan=lifespan,
)

origins = [
    value.strip()
    for value in os.getenv(
        "CORS_ORIGINS",
        "https://crossberry.vercel.app,https://cbmozhi.netlify.app",
    ).split(",")
    if value.strip()
]
app.add_middleware(
    CORSMiddleware,
    allow_origins=origins,
    allow_methods=["GET"],
    allow_headers=["Content-Type"],
)


@app.get("/api/health")
async def health() -> dict[str, Any]:
    return {
        "ok": True,
        "service": "mozhi-background-api",
        "repository": REPOSITORY,
        "branch": BRANCH,
        "poll_interval_seconds": POLL_SECONDS,
        "github_token_configured": bool(GITHUB_TOKEN),
        "last_poll_at": state["last_poll_at"],
        "last_success_at": state["last_success_at"],
        "last_error": state["last_error"],
    }


@app.get("/api/activity")
async def activity(limit: int = 10) -> dict[str, Any]:
    if not GITHUB_TOKEN:
        raise HTTPException(
            status_code=503,
            detail="GitHub access is not configured on the API service.",
        )
    return {
        "repository": REPOSITORY,
        "branch": BRANCH,
        "updated_at": state["last_success_at"],
        "items": cache[: max(1, min(limit, MAX_COMMITS))],
    }
