import { expect, test } from "@playwright/test";
import AxeBuilder from "@axe-core/playwright";

const routes = ["/", "/docs/", "/playground/", "/roadmap/", "/releases/"];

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
    "cargo build --offline",
  );
  await page.getByRole("button", { name: "Copy install command" }).click();
  expect(await page.evaluate(() => navigator.clipboard.readText())).toContain(
    "cargo build --offline",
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
