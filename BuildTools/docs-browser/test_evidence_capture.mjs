import assert from "node:assert/strict";
import { mkdtemp, readFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join } from "node:path";
import test from "node:test";
import { chromium } from "playwright";
import { captureEvidence } from "./audit.mjs";

const PROFILE = {
  id: "zoom-200",
  viewport: { width: 640, height: 512 },
  deviceScaleFactor: 2
};

function pngSize(bytes) {
  return { width: bytes.readUInt32BE(16), height: bytes.readUInt32BE(20) };
}

test("evidence capture keeps a short page whole and clips a tall page to its budget", async (suite) => {
  const directory = await mkdtemp(join(tmpdir(), "fonline-evidence-audit-"));
  let browser;
  try {
    browser = await chromium.launch({ headless: true });
    const context = await browser.newContext({
      viewport: PROFILE.viewport,
      deviceScaleFactor: PROFILE.deviceScaleFactor
    });
    const page = await context.newPage();

    // Four device pixels per CSS pixel of width, so the budget of 2560000 pixels pays for 1000 rows
    const budget = 2560000;
    const shortPath = join(directory, "short.png");
    const tallPath = join(directory, "tall.png");
    await suite.test("a page within the budget is captured whole", async () => {
      const clipped = [];
      await page.setContent("<style>body { margin: 0; }</style><div style=\"height: 800px\">Short page</div>");
      await captureEvidence(page, PROFILE, shortPath, clipped, budget);
      assert.deepEqual(clipped, []);
      assert.deepEqual(pngSize(await readFile(shortPath)), { width: 1280, height: 1600 });
    });

    await suite.test("a taller page keeps its first budgeted rows and is reported", async () => {
      const clipped = [];
      await page.setContent("<style>body { margin: 0; }</style><div style=\"height: 60000px\">Tall page</div>");
      await captureEvidence(page, PROFILE, tallPath, clipped, budget);
      assert.deepEqual(clipped, [{ name: "tall.png", page_height: 60000, captured_height: 1000 }]);
      assert.deepEqual(pngSize(await readFile(tallPath)), { width: 1280, height: 2000 });
    });
    await context.close();
  } finally {
    await browser?.close();
    await rm(directory, { recursive: true, force: true });
  }
});
