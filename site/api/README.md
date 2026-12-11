# Mozhi Background API

A small Python/FastAPI service for the official Mozhi website.

## Endpoints

- `GET /api/health` — service health and GitHub polling status.
- `GET /api/activity?limit=10` — recent commits for the configured repository.

The service polls GitHub every 60 seconds by default and keeps a bounded in-memory cache. It never accepts arbitrary repository names from callers.

## Render configuration

- Root directory: `site/api`
- Runtime: Python
- Build: `pip install -r requirements.txt`
- Start: `uvicorn main:app --host 0.0.0.0 --port $PORT`

Set these environment variables in the Render dashboard:

- `GITHUB_REPOSITORY=crossberry-in/mozhi`
- `GITHUB_BRANCH=main`
- `GITHUB_TOKEN` — fine-grained GitHub token with read-only Contents access to the private Mozhi repository. Store this as a secret; never add it to Git.
- `CORS_ORIGINS=https://crossberry.vercel.app,https://cbmozhi.netlify.app`
- `POLL_SECONDS=60`

The API health endpoint works without a token. Activity polling requires the token because the source repository is private.
