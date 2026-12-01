import { expect, test } from "@playwright/test";
import AxeBuilder from "@axe-core/playwright";

const routes = [
  "/",
  "/docs/",
  "/playground/",
  "/roadmap/",
  "/releases/",
  "/legal/",
  "/install/",
];

for (const width of [360, 390, 768, 1440]) {
  test(`all pages fit a ${width}px viewport`, async ({ page }) => {
    await page.setViewportSize({ width, height: 900 });
    for (const route of routes) {
      const response = await page.goto(route);
      expect(response?.status()).toBe(200);
      await expect(page.locator("main h1")).toBeVisible();
      expect(
        await page.evaluate(
          () => document.documentElement.scrollWidth <= innerWidth,
        ),
      ).toBe(true);
    }
  });
}

test("documentation search supports keyboard, empty state and navigation", async ({
  page,
}) => {
  await page.goto("/");
  await page.keyboard.press("Control+k");
  const dialog = page.getByRole("dialog");
  await expect(dialog).toBeVisible();
  await dialog.getByRole("textbox").fill("does-not-exist");
  await expect(
    dialog.getByText("No topics found.", { exact: false }),
  ).toBeVisible();
  await dialog.getByRole("textbox").fill("MZX");
  await dialog.getByRole("link", { name: /MZX packages/ }).click();
  await expect(page).toHaveURL(/\/docs\/#packages/);
  await expect(dialog).not.toBeVisible();
  await page
    .getByRole("button", { name: "Search documentation", exact: true })
    .click();
  await expect(dialog).toBeVisible();
  await page.keyboard.press("Escape");
  await expect(dialog).not.toBeVisible();
});

test("mobile menu opens, closes with Escape and navigates", async ({
  page,
}) => {
  await page.setViewportSize({ width: 390, height: 844 });
  await page.goto("/");
  await page.getByRole("button", { name: "Open menu" }).click();
  const menu = page.getByRole("navigation", { name: "Mobile navigation" });
  await expect(menu).toBeVisible();
  await page.keyboard.press("Escape");
  await expect(menu).not.toBeVisible();
  await page.getByRole("button", { name: "Open menu" }).click();
  await menu.getByRole("link", { name: "Roadmap" }).click();
  await expect(page).toHaveURL(/\/roadmap\//);
  await expect(menu).not.toBeVisible();
});

test("profile tabs show the correct copyable command", async ({
  page,
  context,
}) => {
  await context.grantPermissions(["clipboard-read", "clipboard-write"]);
  await page.goto("/");
  await expect(page.locator(".install-command code")).toContainText("@3.10.0");
  await page.getByRole("button", { name: /Native 3.12 dev/ }).click();
  await expect(page.locator(".install-command code")).toContainText(
    "mz --version",
  );
  await page.getByRole("button", { name: "Copy install command" }).click();
  expect(await page.evaluate(() => navigator.clipboard.readText())).toContain(
    "mz --version",
  );
});

test("examples expose honest reference output and change tabs", async ({
  page,
}) => {
  await page.goto("/playground/");
  await expect(
    page.getByText("not a compiler or sandbox", { exact: false }),
  ).toBeVisible();
  await page.getByRole("button", { name: "Show expected output" }).click();
  await expect(page.locator(".window-output pre")).toHaveText(
    "Hello, world!\nMozhi",
  );
  await page.getByRole("button", { name: "functions.mz" }).click();
  await page.getByRole("button", { name: "Show expected output" }).click();
  await expect(page.locator(".window-output pre")).toHaveText("42");
  await page.getByRole("button", { name: "count.mz" }).click();
  await page.getByRole("button", { name: "Show expected output" }).click();
  await expect(page.locator(".window-output pre")).toHaveText("1\n2\n3");
});

test("FAQ disclosures work and unknown URLs return the custom 404", async ({
  page,
}) => {
  await page.goto("/");
  await page.getByText("What is Mozhi?", { exact: true }).click();
  await expect(page.locator("details[open]")).toContainText(
    "means “language” in Tamil",
  );
  const response = await page.goto("/not-a-real-page/");
  expect(response?.status()).toBe(404);
  await expect(page.getByRole("heading", { level: 1 })).toContainText(
    "unwritten line",
  );
});

for (const route of routes) {
  test(`automated WCAG AA scan: ${route}`, async ({ page }) => {
    await page.goto(route);
    const result = await new AxeBuilder({ page })
      .withTags(["wcag2a", "wcag2aa", "wcag21aa"])
      .analyze();
    expect(result.violations).toEqual([]);
  });
}

test("all pages retain proprietary notices and use only local product links", async ({
  page,
}) => {
  for (const route of routes) {
    await page.goto(route);
    const footer = page.locator("footer");
    await expect(
      footer.getByText("© 2026 Mozhi. All Rights Reserved.", { exact: true }),
    ).toBeVisible();
    await expect(
      footer.getByText("Proprietary Software – All Rights Reserved.", {
        exact: true,
      }),
    ).toBeVisible();
    await expect(
      page.locator('a[href*="github.com"], a[href*="githubusercontent.com"]'),
    ).toHaveCount(0);
    await expect(page.locator("body")).not.toContainText(
      /MIT licensed|Built in the open|Explore the source|Build from source/i,
    );
  }
  await page.goto("/");
  await page
    .getByRole("button", { name: "Search documentation", exact: true })
    .click();
  const dialog = page.getByRole("dialog");
  await dialog.getByRole("textbox").fill("terms");
  await dialog.getByRole("link", { name: /Software terms/ }).click();
  await expect(page).toHaveURL(/\/legal\//);
});

test("installer commands copy exact verified scripts and public endpoints match", async ({
  page,
  context,
  request,
}) => {
  await context.grantPermissions(["clipboard-read", "clipboard-write"]);
  await page.goto("/install/");
  const script = await request.get("/install.sh");
  expect(script.status()).toBe(200);
  expect(script.headers()["content-type"]).toContain("text/plain");
  const { createHash } = await import("node:crypto");
  const hash = createHash("sha256")
    .update(await script.body())
    .digest("hex");
  expect(await (await request.get("/install.sha256")).text()).toBe(
    `${hash}  install.sh\n`,
  );
  for (const [title, action] of [
    ["Install the verified interpreter", "install"],
    ["Update the managed installation", "update"],
    ["Check a managed installation", "status"],
    ["Uninstall the managed installation", "uninstall"],
  ]) {
    const block = page.locator(".doc-code").filter({ hasText: title });
    await block.getByRole("button", { name: "Copy code", exact: true }).click();
    const command = await page.evaluate(() => navigator.clipboard.readText());
    expect(command).toContain(hash);
    expect(command).toContain("https://cbmz.netlify.app/install.sh");
    expect(command).toContain("sha256sum -c -\n");
    expect(command).toContain(`sh "$work/install.sh" ${action}\n`);
    expect(command).not.toContain("\\n  set");
    const { spawnSync } = await import("node:child_process");
    expect(spawnSync("sh", ["-n"], { input: command }).status).toBe(0);
    if (action === "install") {
      // Actually run the copied bootstrap with a substituted, corrupt download.
      // The pinned checksum must stop it before any downloaded code executes.
      const { mkdtempSync, writeFileSync, existsSync, rmSync } =
        await import("node:fs");
      const { tmpdir } = await import("node:os");
      const { join } = await import("node:path");
      const temp = mkdtempSync(join(tmpdir(), "mozhi-bootstrap-"));
      try {
        writeFileSync(
          join(temp, "curl"),
          `#!/bin/sh
while [ "$#" -gt 0 ]; do
  if [ "$1" = -o ]; then shift; printf 'touch "$HOME/unverified-executed"\\n' > "$1"; exit 0; fi
  shift
done
exit 1
`,
          { mode: 0o755 },
        );
        const result = spawnSync("sh", ["-c", command], {
          env: {
            ...process.env,
            HOME: temp,
            PATH: temp + ":" + process.env.PATH,
          },
          encoding: "utf8",
          timeout: 10000,
        });
        expect(result.status).not.toBe(0);
        expect(result.stdout + result.stderr).toContain("FAILED");
        expect(existsSync(join(temp, "unverified-executed"))).toBe(false);
      } finally {
        rmSync(temp, { recursive: true, force: true });
      }
    }
  }
  await page.goto("/");
  await page.getByRole("link", { name: "Install Mozhi", exact: true }).click();
  await expect(page).toHaveURL(/\/install\//);
});
