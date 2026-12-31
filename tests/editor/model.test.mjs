import test from "node:test";
import assert from "node:assert/strict";
import {
  Draft,
  canonical,
  clone,
  editCorner,
  editRegion,
  nativePoint,
  nativeRect,
  normalize,
  pointerPixel,
  profileKey,
  quadValid,
  quadsOverlap,
  region,
  template,
  translateRegion,
  validate,
  visiblePoint,
  visibleRect,
} from "../../tools/editor/model.mjs";

function fixture() {
  return normalize({
    version: 1,
    hardware_profile: "xiao-esp32s3-sense-ov3660-round-display",
    coordinates: "native-sensor",
    device_identity: "11".repeat(16),
    geometry: "fictional-panel",
    image_controls: [0, 0, 0, 0, 0],
    camera: {
      auto_exposure: false,
      auto_gain: false,
      auto_white_balance: false,
      exposure_code: 100,
      gain_code: 2,
    },
    regions: {
      digits: [
        [220, 40, 30, 50],
        [170, 40, 30, 50],
        [120, 40, 30, 50],
      ],
      status_led: [220, 140, 12, 12],
      water_quality_led: [120, 140, 12, 12],
    },
  });
}
const shape = [
  [221, 41],
  [229, 42],
  [228, 45],
  [220, 44],
];
function state(profile = fixture(), context = "first") {
  return {
    context,
    blocked: false,
    current: {
      logical_id: "11".repeat(16),
      boot_id: "aa".repeat(16),
      revision: 1,
      saved_revision: 1,
      exposure_max: 1000,
      camera: clone(profile.camera),
      image_controls: clone(profile.image_controls),
      applied: true,
      state: "active",
      profile: canonical(profile),
    },
    saved: { confirmed: true, saved_revision: 1, profile: canonical(profile) },
  };
}

test("USB-down centers and region edges use their distinct reflection rules", () => {
  assert.deepEqual(visiblePoint([0, 0]), [319, 0]);
  assert.deepEqual(visiblePoint([319, 239]), [0, 239]);
  assert.deepEqual(visibleRect([220, 40, 30, 50]), [70, 40, 30, 50]);
  assert.deepEqual(nativeRect([70, 40, 30, 50]), [220, 40, 30, 50]);
  assert.deepEqual(nativePoint([98, 41]), [221, 41]);
});
test("scaled browser pointer maps actual pixel centers and clamps outside the canvas", () => {
  const bounds = { left: 100, top: 200, width: 640, height: 480 };
  assert.deepEqual(pointerPixel(297, 283, bounds), [98, 41]);
  assert.deepEqual(pointerPixel(-1, -1, bounds), [0, 0]);
  assert.deepEqual(pointerPixel(9999, 9999, bounds), [319, 239]);
});
test("unknown bars remain unknown through canonical export and reopening", () => {
  const p = fixture();
  assert.deepEqual(validate(p), []);
  assert.equal(Object.hasOwn(canonical(p), "digit_segments"), false);
  assert.deepEqual(
    normalize(canonical(p)).digit_segments,
    Array.from({ length: 3 }, () => Array(7).fill(null)),
  );
  p.digit_segments[0][0] = clone(shape);
  assert.deepEqual(canonical(p).digit_segments[0][1], null);
  assert.deepEqual(normalize(canonical(p)), p);
});
test("all 21 explicitly marked quadrilaterals can be edited and exported", () => {
  const p = fixture();
  for (let d = 0; d < 3; d++)
    for (let b = 0; b < 7; b++) {
      const x = p.regions.digits[d][0] + 3,
        y = 42 + b * 6;
      p.digit_segments[d][b] = [
        [x, y],
        [x + 10, y],
        [x + 10, y + 3],
        [x, y + 3],
      ];
    }
  assert.deepEqual(validate(p), []);
  assert.equal(canonical(p).digit_segments.flat().length, 21);
});
test("moving a whole digit translates every known bar without changing unknowns or input", () => {
  const p = fixture();
  p.digit_segments[0][0] = clone(shape);
  const next = translateRegion(p, 0, 3, 2);
  assert.deepEqual(region(next, 0), [217, 42, 30, 50]);
  assert.deepEqual(next.digit_segments[0][0], [
    [218, 43],
    [226, 44],
    [225, 47],
    [217, 46],
  ]);
  assert.equal(next.digit_segments[0][1], null);
  assert.deepEqual(p.digit_segments[0][0], shape);
});
test("resizing a region leaves bars at their inspected image positions", () => {
  const p = fixture();
  p.digit_segments[0][0] = clone(shape);
  const resized = editRegion(p, 0, [70, 40, 35, 50]);
  assert.deepEqual(resized.digit_segments[0][0], shape);
  const clipped = editRegion(p, 0, [70, 40, 4, 4]);
  assert.ok(validate(clipped).some((e) => e.includes("segment a")));
  assert.deepEqual(p.regions.digits[0], [220, 40, 30, 50]);
});
test("corner numeric and keyboard-equivalent adjustments follow visible axes", () => {
  const p = fixture();
  p.digit_segments[0][0] = clone(shape);
  const next = editCorner(p, 0, 0, 0, [99, 42]);
  assert.deepEqual(next.digit_segments[0][0][0], [220, 42]);
  assert.deepEqual(p.digit_segments[0][0][0], [221, 41]);
});
test("crossed concave repeated fractional and out-of-bounds corners cannot validate", () => {
  const box = [220, 40, 30, 50];
  for (const quad of [
    [
      [221, 41],
      [229, 45],
      [229, 41],
      [221, 45],
    ],
    [
      [221, 41],
      [229, 41],
      [224, 42],
      [221, 45],
    ],
    [
      [221, 41],
      [221, 41],
      [229, 45],
      [221, 45],
    ],
    [
      [221.5, 41],
      [229, 41],
      [229, 45],
      [221, 45],
    ],
    [
      [219, 41],
      [229, 41],
      [229, 45],
      [219, 45],
    ],
  ])
    assert.equal(quadValid(quad, box), false);
});
test("shared edges are allowed but overlapping segment interiors are rejected", () => {
  const a = [
      [221, 41],
      [225, 41],
      [225, 45],
      [221, 45],
    ],
    b = [
      [225, 41],
      [229, 41],
      [229, 45],
      [225, 45],
    ];
  assert.equal(quadsOverlap(a, b), false);
  const overlap = [
    [224, 41],
    [229, 41],
    [229, 45],
    [224, 45],
  ];
  assert.equal(quadsOverlap(a, overlap), true);
  const p = fixture();
  p.digit_segments[0][0] = a;
  p.digit_segments[0][1] = overlap;
  assert.ok(validate(p).some((e) => e.includes("overlap")));
});
test("invalid region overlap and reversed reading order prevent application", () => {
  const p = fixture();
  p.regions.status_led = [220, 40, 12, 12];
  assert.ok(validate(p).some((e) => e.includes("overlap")));
  p.regions.status_led = [220, 140, 12, 12];
  p.regions.digits.reverse();
  assert.ok(validate(p).some((e) => e.includes("left to right")));
});
test("camera values and unsupported profile keys remain validation errors", () => {
  const p = fixture();
  p.camera.gain_code = 65;
  assert.ok(validate(p).some((e) => e.includes("Camera controls")));
  p.camera.gain_code = 2;
  p.extra = "unsupported";
  assert.ok(validate(p).some((e) => e.includes("supported")));
});
test("a compatible image refresh preserves unsaved edits and undo history", () => {
  const d = new Draft();
  d.observe(state());
  d.change(translateRegion(d.value, 0, 1, 0));
  const before = clone(d.value);
  d.observe(state());
  assert.deepEqual(d.value, before);
  assert.equal(d.history.length, 1);
  assert.equal(d.stale, false);
  d.undo();
  assert.deepEqual(d.value, fixture());
});
test("new boot or external revisions keep edits but require explicit snapshot review", () => {
  const d = new Draft();
  d.observe(state());
  d.change(translateRegion(d.value, 0, 1, 0));
  const before = clone(d.value),
    next = state(fixture(), "after-reboot");
  d.observe(next);
  assert.equal(d.stale, true);
  assert.deepEqual(d.value, before);
  assert.ok(
    d
      .problems({ context: "first" })
      .some((e) => e.includes("Monitor state changed")),
  );
  d.review({ context: "after-reboot" });
  assert.equal(d.stale, false);
  assert.deepEqual(d.value, before);
});
test("explicit review adopts read-back camera values while retaining inspected geometry", () => {
  const d = new Draft();
  d.observe(state());
  const next = state(fixture(), "camera-change");
  next.current.camera.exposure_code = 50;
  d.observe(next);
  assert.equal(d.value.camera.exposure_code, 100);
  d.review({ context: "camera-change" });
  assert.equal(d.value.camera.exposure_code, 50);
  assert.deepEqual(d.value.regions, fixture().regions);
});
test("changed image orientation cannot be disguised by rebinding an old draft", () => {
  const d = new Draft();
  d.observe(state());
  const before = clone(d.value),
    next = state(fixture(), "orientation");
  next.current.image_controls[0] = 1;
  d.observe(next);
  assert.throws(() => d.review({ context: "orientation" }), /orientation/);
  assert.deepEqual(d.value, before);
});
test("alignment feedback cannot silently rebase a stale draft", () => {
  const d = new Draft();
  d.observe(state());
  const next = state(fixture(), "new-boot");
  d.observe(next);
  d.applied("align", next);
  assert.equal(d.stale, true);
  assert.ok(
    d
      .problems({ context: "new-boot" })
      .some((e) => e.includes("Monitor state changed")),
  );
});
test("another monitor identity cannot apply the retained draft", () => {
  const d = new Draft();
  d.observe(state());
  const next = state(fixture(), "other");
  next.current.logical_id = "22".repeat(16);
  d.observe(next);
  assert.ok(
    d.problems({ context: "other" }).some((e) => e.includes("another monitor")),
  );
});
test("apply and durable save remain separate confirmed states", () => {
  const d = new Draft();
  d.observe(state());
  const p = clone(d.value);
  p.geometry = "new";
  d.change(p);
  assert.equal(d.canSave, false);
  const applied = state(p, "applied");
  applied.saved = state().saved;
  d.applied("apply", applied);
  assert.equal(d.canSave, true);
  const saved = state(p, "saved");
  d.applied("save", saved);
  assert.equal(d.canSave, false);
  assert.equal(profileKey(d.value), profileKey(saved.saved.profile));
});
test("an unconfirmed outcome blocks mutations without losing the draft", () => {
  const d = new Draft();
  d.observe(state());
  d.change(translateRegion(d.value, 0, 1, 0));
  const before = clone(d.value);
  const uncertain = state();
  uncertain.blocked = true;
  d.observe(uncertain);
  assert.equal(d.canSave, false);
  assert.ok(
    d.problems({ context: "first" }).some((e) => e.includes("unconfirmed")),
  );
  assert.deepEqual(d.value, before);
});
test("malformed imported structures preserve the current editable draft", () => {
  const d = new Draft();
  d.observe(state());
  const before = clone(d.value);
  for (const p of [
    {},
    { ...fixture(), digit_segments: [[1], [], []] },
    { ...fixture(), regions: { digits: [1, 2, 3] } },
  ])
    assert.throws(() => d.load(p), /preserved/);
  assert.deepEqual(d.value, before);
});
test("a new profile starts with unknown measured regions instead of invented geometry", () => {
  const p = template(state().current);
  assert.deepEqual(p.regions.digits, [null, null, null]);
  assert.equal(p.regions.status_led, null);
  assert.equal(
    p.digit_segments.flat().every((x) => x === null),
    true,
  );
});
