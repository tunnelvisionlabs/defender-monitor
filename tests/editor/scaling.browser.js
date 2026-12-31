// Run with playwright-cli run-code --filename=tests/editor/scaling.browser.js
// after opening the URL from serve_fixture.py. No household device is used.
async function testScaling(page) {
  const check = (condition, message) => {
    if (!condition) throw new Error(message);
  };
  const requests = [];
  page.on("request", (request) => {
    if (request.url().includes("/api/")) requests.push(request.url());
  });
  await page
    .getByRole("button", { name: "Read monitor state", exact: true })
    .click();
  await page
    .getByRole("button", { name: "Capture snapshot", exact: true })
    .waitFor({ state: "visible" });
  await page.waitForFunction(
    () => !document.getElementById("capture").disabled,
  );
  await page
    .getByRole("button", { name: "Capture snapshot", exact: true })
    .click();
  await page.waitForFunction(
    () => !document.getElementById("capture").disabled,
  );
  check(
    (await page.getByRole("status").innerText()).startsWith(
      "Snapshot received",
    ),
    "Snapshot failed",
  );
  const source = await page.locator("#image-time").innerText();
  const canvas = page.locator("#panel");
  const scale = page.getByRole("combobox", {
    name: "Image scale",
    exact: true,
  });
  const left = page.getByRole("spinbutton", { name: "Left", exact: true });
  await left.fill("71");
  await left.press("Tab"); // Keep an unsaved geometry edit through every scale.
  const before = requests.length;
  const results = [];
  // Fit must cover both enlargement and reduction of the 960px canvas.
  for (const [width, height] of [
    [2400, 1800],
    [1440, 930],
    [980, 700],
  ]) {
    await page.setViewportSize({ width, height });
    for (const value of ["fit", "640", "960"]) {
      await scale.selectOption(value);
      await canvas.scrollIntoViewIfNeeded();
      await page.locator(".canvas-wrap").evaluate((element) => {
        element.scrollLeft = 0;
      });
      await left.evaluate((element) => element.blur());
      const shot = await canvas.screenshot();
      // Inspect the COMPOSITED screenshot, not getImageData on the unscaled
      // production canvas: the regression was in the second, CSS scaling step.
      const pixels = await page.evaluate(async (png) => {
        const raw = Uint8Array.from(atob(png), (x) => x.charCodeAt(0));
        const bitmap = await createImageBitmap(
          new Blob([raw], { type: "image/png" }),
        );
        const target = document.createElement("canvas");
        target.width = bitmap.width;
        target.height = bitmap.height;
        const context = target.getContext("2d");
        context.drawImage(bitmap, 0, 0);
        bitmap.close();
        const palette = new Set();
        const data = context.getImageData(
          0,
          0,
          target.width,
          target.height,
        ).data;
        for (
          let y = Math.ceil((184 * target.height) / 240);
          y < Math.floor((208 * target.height) / 240);
          y++
        )
          for (
            let x = Math.ceil((24 * target.width) / 320);
            x < Math.floor((48 * target.width) / 320);
            x++
          ) {
            const i = 4 * (y * target.width + x);
            palette.add(Array.from(data.slice(i, i + 4)).join(","));
          }
        return { width: target.width, colors: [...palette] };
      }, shot.toString("base64"));
      check(
        pixels.colors.length === 4 &&
          pixels.colors.every((color) =>
            [
              "255,0,0,255",
              "0,0,255,255",
              "0,255,0,255",
              "255,255,255,255",
            ].includes(color),
          ),
        `Blended or missing pixels at ${value}: width=${pixels.width}, colors=${pixels.colors.length}, sample=${pixels.colors.slice(0, 8).join("; ")}`,
      );
      check(
        (await left.inputValue()) === "71",
        "Scaling changed the unsaved draft",
      );
      check(
        (await page.locator("#image-time").innerText()) === source,
        "Scaling replaced the snapshot",
      );
      // The same source-pixel drag must move the visible outline by two pixels
      // at every scale; Undo must then restore the original unsaved edit.
      const bounds = await canvas.boundingBox();
      const start = {
        x: bounds.x + (81.5 * bounds.width) / 320,
        y: bounds.y + (50.5 * bounds.height) / 240,
      };
      await page.mouse.move(start.x, start.y);
      await page.mouse.down();
      await page.mouse.move(start.x + (2 * bounds.width) / 320, start.y);
      await page.mouse.up();
      check(
        (await left.inputValue()) === "73",
        "Scaled pointer did not move the expected pixels",
      );
      await page
        .getByRole("button", { name: "Undo edit", exact: true })
        .click();
      check((await left.inputValue()) === "71", "Undo lost the unsaved draft");
      results.push({
        viewport: width,
        scale: value,
        renderedWidth: pixels.width,
        colors: pixels.colors.length,
      });
    }
  }
  check(
    requests.length === before,
    "Display scaling made an unexpected monitor request",
  );
  return {
    crispPixels: results,
    draftAndPointerPreserved: true,
    extraMonitorRequests: 0,
  };
}
