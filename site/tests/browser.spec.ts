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
  await page.getByRole("button", { name: /Native 3.12 native/ }).click();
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

test("binary installation page, ELF downloads and verified clipboard commands", async ({
  page,
  context,
  request,
}) => {
  await context.grantPermissions(["clipboard-read", "clipboard-write"]);
  await page.goto("/install");
  const { createHash } = await import("node:crypto");
  const hashes: string[] = [];
  for (const [target, machine] of [
    ["linux-x86_64", 62],
    ["linux-aarch64", 183],
  ] as const) {
    const response = await request.get(`/install/${target}.bin`);
    expect(response.status()).toBe(200);
    expect(response.headers()["content-type"]).toContain(
      "application/octet-stream",
    );
    const bytes = await response.body();
    expect(bytes.subarray(0, 4).toString()).toBe("\x7fELF");
    expect(bytes.readUInt16LE(18)).toBe(machine);
    const hash = createHash("sha256").update(bytes).digest("hex");
    hashes.push(hash);
    await expect(page.locator("article")).toContainText(hash);
  }
  for (const [title, action] of [
    ["Install the verified binary", "install"],
    ["Migrate a verified legacy installation", "migrate"],
    ["Update the managed installation", "update"],
    ["Check a managed installation", "status"],
    ["Uninstall the managed installation", "uninstall"],
  ]) {
    const block = page.locator(".doc-code").filter({ hasText: title });
    await block.getByRole("button", { name: "Copy code", exact: true }).click();
    const command = await page.evaluate(() => navigator.clipboard.readText());
    for (const hash of hashes) expect(command).toContain(hash);
    expect(command).toContain('"$work/mz-installer" ' + action);
    expect(command.indexOf("sha256sum -c -")).toBeLessThan(
      command.indexOf("chmod 700"),
    );
    const { spawnSync } = await import("node:child_process");
    expect(spawnSync("sh", ["-n"], { input: command }).status).toBe(0);
    if (action === "install") {
      const { mkdtempSync, writeFileSync, existsSync, rmSync } =
        await import("node:fs");
      const { tmpdir } = await import("node:os");
      const { join } = await import("node:path");
      const temp = mkdtempSync(join(tmpdir(), "mozhi-binary-bootstrap-"));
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
  await expect(page).toHaveURL(/\/install\/?$/);
});

test("APT hides setup commands while loading, unavailable or failing", async ({
  page,
}) => {
  let finish!: () => void;
  const pending = new Promise<void>((resolve) => {
    finish = resolve;
  });
  await page.route("**/api/apt/status", async (route) => {
    await pending;
    await route.fulfill({
      status: 503,
      contentType: "application/json",
      body: JSON.stringify({
        available: false,
        error: "apt_signing_not_configured",
      }),
    });
  });
  await page.goto("/install/");
  const apt = page.locator("#apt");
  await expect(
    apt.getByText("Checking signed repository availability…"),
  ).toBeVisible();
  await expect(apt.locator("pre").filter({ hasText: "sudo tee" })).toHaveCount(
    0,
  );
  finish();
  await expect(apt.locator('p[role="status"]')).toContainText(
    "not currently verified as available",
  );
  await expect(
    apt.getByText("APT setup commands are unavailable", { exact: true }),
  ).toBeVisible();
  await expect(apt.locator("pre").filter({ hasText: "sudo tee" })).toHaveCount(
    0,
  );
  await expect(
    apt.getByRole("link", { name: "Linux quick start" }),
  ).toHaveAttribute("href", "#published-install");
  await expect(
    apt
      .locator("pre")
      .filter({ hasText: "sudo rm -f /etc/apt/sources.list.d/mozhi.list" }),
  ).toHaveCount(1);
  await page.unroute("**/api/apt/status");
  await page.route("**/api/apt/status", (route) => route.abort());
  await page.reload();
  await expect(apt.locator('p[role="status"]')).toContainText(
    "not currently verified as available",
  );
  await expect(apt.locator("pre").filter({ hasText: "sudo tee" })).toHaveCount(
    0,
  );
});

test("available APT setup stops before privileged writes when key download fails", async ({
  page,
}) => {
  // UI fixture only, not a real release or official signing identity.
  await page.route("**/api/apt/status", (route) =>
    route.fulfill({
      status: 200,
      contentType: "application/json",
      body: JSON.stringify({
        available: true,
        version: "1.0.0",
        fingerprint: "A".repeat(40),
        valid_until: new Date(Date.now() + 86400000).toISOString(),
        architectures: ["amd64", "arm64"],
        packages: [],
      }),
    }),
  );
  await page.goto("/install/");
  const block = page.locator("#apt pre").filter({ hasText: "sudo tee" });
  await expect(block).toHaveCount(1);
  const command = (await block.textContent())!;
  expect(command).toContain("APT::Update::Error-Mode=any");
  const { mkdtempSync, writeFileSync, existsSync, rmSync } =
    await import("node:fs");
  const { tmpdir } = await import("node:os");
  const { join } = await import("node:path");
  const { spawnSync } = await import("node:child_process");
  const temp = mkdtempSync(join(tmpdir(), "mozhi-apt-key-failure-"));
  try {
    writeFileSync(join(temp, "curl"), "#!/bin/sh\nexit 22\n", { mode: 0o755 });
    writeFileSync(
      join(temp, "sudo"),
      '#!/bin/sh\ntouch "$HOME/privileged-write-attempted"\nexit 1\n',
      { mode: 0o755 },
    );
    const result = spawnSync("sh", ["-c", command], {
      env: { ...process.env, HOME: temp, PATH: temp + ":" + process.env.PATH },
      encoding: "utf8",
      timeout: 10000,
    });
    expect(result.status).toBe(22);
    expect(existsSync(join(temp, "privileged-write-attempted"))).toBe(false);
  } finally {
    rmSync(temp, { recursive: true, force: true });
  }
});
