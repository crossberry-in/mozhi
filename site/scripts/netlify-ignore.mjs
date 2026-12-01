// Netlify: exit 0 = skip deployment; exit 1 = build the website.
// Run from site/. Only site/ and its deployment config can trigger a rebuild.
import { spawnSync } from "node:child_process";

const { CACHED_COMMIT_REF: previous, COMMIT_REF: current } = process.env;
if (!previous || !current || previous === current) process.exit(1);
const result = spawnSync(
  "git",
  ["diff", "--quiet", previous, current, "--", "site/", "netlify.toml"],
  {
    cwd: new URL("../../", import.meta.url),
    stdio: "inherit",
  },
);
// Unknown/shallow history and errors must build, never silently skip.
process.exit(result.status === 0 ? 0 : 1);
