/* Native pixel centers and half-open regions are distinct coordinate contracts.
 * USB-down viewing reflects X; profile serialization always retains native axes.
 */
export const WIDTH = 320;
export const HEIGHT = 240;
export const REGIONS = [
  "Digit 1",
  "Digit 2",
  "Digit 3",
  "Status LED",
  "Water Quality LED",
];
export const SEGMENTS = [
  "a · Top",
  "b · Upper right",
  "c · Lower right",
  "d · Bottom",
  "e · Lower left",
  "f · Upper left",
  "g · Middle",
];
export const clone = (value) => structuredClone(value);
export const visiblePoint = ([x, y]) => [WIDTH - 1 - x, y];
export const nativePoint = visiblePoint;
export const visibleRect = ([x, y, width, height]) => [
  WIDTH - x - width,
  y,
  width,
  height,
];
export const nativeRect = visibleRect;

export function pointerPixel(x, y, bounds) {
  return [
    Math.max(
      0,
      Math.min(
        319,
        Math.round(((x - bounds.left) / bounds.width) * WIDTH - 0.5),
      ),
    ),
    Math.max(
      0,
      Math.min(
        239,
        Math.round(((y - bounds.top) / bounds.height) * HEIGHT - 0.5),
      ),
    ),
  ];
}
export function region(profile, index) {
  return index < 3
    ? profile.regions.digits[index]
    : profile.regions[index === 3 ? "status_led" : "water_quality_led"];
}
export function setRegion(profile, index, rectangle) {
  const next = clone(profile);
  if (index < 3) next.regions.digits[index] = rectangle;
  else
    next.regions[index === 3 ? "status_led" : "water_quality_led"] = rectangle;
  return next;
}
export function normalize(profile) {
  const next = clone(profile);
  if (
    next &&
    typeof next === "object" &&
    !Array.isArray(next) &&
    !Object.hasOwn(next, "digit_segments")
  )
    next.digit_segments = Array.from({ length: 3 }, () => Array(7).fill(null));
  return next;
}
export function editable(profile) {
  const p = normalize(profile);
  const point = (v) =>
    Array.isArray(v) && v.length === 2 && v.every(Number.isSafeInteger);
  const box = (v) =>
    v === null ||
    (Array.isArray(v) && v.length === 4 && v.every(Number.isSafeInteger));
  return (
    !!p &&
    typeof p.geometry === "string" &&
    p.camera &&
    ["auto_exposure", "auto_gain", "auto_white_balance"].every(
      (k) => typeof p.camera[k] === "boolean",
    ) &&
    ["exposure_code", "gain_code"].every((k) =>
      Number.isSafeInteger(p.camera[k]),
    ) &&
    p.regions &&
    Array.isArray(p.regions.digits) &&
    p.regions.digits.length === 3 &&
    p.regions.digits.every(box) &&
    box(p.regions.status_led) &&
    box(p.regions.water_quality_led) &&
    Array.isArray(p.digit_segments) &&
    p.digit_segments.length === 3 &&
    p.digit_segments.every(
      (bars) =>
        Array.isArray(bars) &&
        bars.length === 7 &&
        bars.every(
          (quad) =>
            quad === null ||
            (Array.isArray(quad) && quad.length === 4 && quad.every(point)),
        ),
    )
  );
}
export function canonical(profile) {
  const next = normalize(profile);
  if (
    Array.isArray(next?.digit_segments) &&
    next.digit_segments.length === 3 &&
    next.digit_segments.every(
      (digit) =>
        Array.isArray(digit) &&
        digit.length === 7 &&
        digit.every((quad) => quad === null),
    )
  )
    delete next.digit_segments;
  return next;
}
function ordered(value) {
  if (Array.isArray(value)) return value.map(ordered);
  if (value && typeof value === "object")
    return Object.fromEntries(
      Object.keys(value)
        .sort()
        .map((key) => [key, ordered(value[key])]),
    );
  return value;
}
export const profileKey = (profile) =>
  JSON.stringify(ordered(profile ? canonical(profile) : null));
export const same = (a, b) =>
  JSON.stringify(ordered(a)) === JSON.stringify(ordered(b));
const integer = (x, low, high) => Number.isInteger(x) && x >= low && x <= high;
const keys = (value, names) =>
  value &&
  typeof value === "object" &&
  !Array.isArray(value) &&
  Object.keys(value).length === names.length &&
  names.every((name) => Object.hasOwn(value, name));
const rectangleValid = (r) =>
  Array.isArray(r) &&
  r.length === 4 &&
  integer(r[0], 0, 316) &&
  integer(r[1], 0, 236) &&
  integer(r[2], 4, 320) &&
  integer(r[3], 4, 240) &&
  r[0] + r[2] <= 320 &&
  r[1] + r[3] <= 240;
const cross = (a, b, c) =>
  (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0]);

export function quadValid(quad, box) {
  if (!Array.isArray(quad) || quad.length !== 4 || !rectangleValid(box))
    return false;
  if (
    !quad.every(
      (p) =>
        Array.isArray(p) &&
        p.length === 2 &&
        integer(p[0], box[0], box[0] + box[2] - 1) &&
        integer(p[1], box[1], box[1] + box[3] - 1),
    )
  )
    return false;
  const turns = quad.map((_, i) =>
    cross(quad[i], quad[(i + 1) % 4], quad[(i + 2) % 4]),
  );
  return turns.every((x) => x > 0) || turns.every((x) => x < 0);
}
export function quadsOverlap(a, b) {
  // Separating axes include shared-edge equality: touching is permitted.
  for (const polygon of [a, b])
    for (let i = 0; i < 4; i++) {
      const p = polygon[i],
        q = polygon[(i + 1) % 4];
      const axis = [p[1] - q[1], q[0] - p[0]];
      const pa = a.map(([x, y]) => x * axis[0] + y * axis[1]);
      const pb = b.map(([x, y]) => x * axis[0] + y * axis[1]);
      if (
        Math.max(...pa) <= Math.min(...pb) ||
        Math.max(...pb) <= Math.min(...pa)
      )
        return false;
    }
  return true;
}

export function validate(profile, status) {
  const errors = [];
  const p = normalize(profile);
  const fields = [
    "version",
    "hardware_profile",
    "coordinates",
    "device_identity",
    "geometry",
    "camera",
    "image_controls",
    "regions",
    "digit_segments",
  ];
  if (
    !keys(p, fields) ||
    p.version !== 1 ||
    p.coordinates !== "native-sensor" ||
    p.hardware_profile !== "xiao-esp32s3-sense-ov3660-round-display" ||
    !/^[0-9a-f]{32}$/.test(p.device_identity)
  )
    return ["Open a supported calibration profile or start a new draft."];
  if (
    typeof p.geometry !== "string" ||
    !/^[A-Za-z0-9._/-]{1,96}$/.test(p.geometry)
  )
    errors.push(
      "Give this camera/mount arrangement a name (letters, numbers, ., _, -, or /; up to 96 characters).",
    );
  if (
    !Array.isArray(p.image_controls) ||
    p.image_controls.length !== 5 ||
    !p.image_controls.every((x, i) => integer(x, i < 2 ? 0 : -8, i < 2 ? 1 : 8))
  )
    errors.push("The profile has unsupported image settings.");
  if (
    !keys(p.camera, [
      "auto_exposure",
      "auto_gain",
      "auto_white_balance",
      "exposure_code",
      "gain_code",
    ]) ||
    !["auto_exposure", "auto_gain", "auto_white_balance"].every(
      (key) => typeof p.camera[key] === "boolean",
    ) ||
    !integer(p.camera.exposure_code, 0, status?.exposure_max ?? 65535) ||
    !integer(p.camera.gain_code, 0, 64)
  )
    errors.push("Camera controls are outside the reported limits.");
  if (
    !keys(p.regions, ["digits", "status_led", "water_quality_led"]) ||
    !Array.isArray(p.regions.digits) ||
    p.regions.digits.length !== 3
  )
    return [
      ...errors,
      "The profile must contain three digit regions and two LED regions.",
    ];
  const boxes = REGIONS.map((_, i) => region(p, i));
  boxes.forEach((box, i) => {
    if (!rectangleValid(box))
      errors.push(
        `${REGIONS[i]} needs a region at least 4 × 4 pixels inside the image.`,
      );
  });
  if (boxes.every(rectangleValid)) {
    for (let i = 0; i < 5; i++)
      for (let j = i + 1; j < 5; j++) {
        const a = boxes[i],
          b = boxes[j];
        if (
          a[0] < b[0] + b[2] &&
          b[0] < a[0] + a[2] &&
          a[1] < b[1] + b[3] &&
          b[1] < a[1] + a[3]
        )
          errors.push(`${REGIONS[i]} overlaps ${REGIONS[j]}.`);
      }
    for (let i = 0; i < 2; i++) {
      const a = boxes[i],
        b = boxes[i + 1];
      if (
        2 * a[0] + a[2] <= 2 * b[0] + b[2] ||
        a[1] >= b[1] + b[3] ||
        b[1] >= a[1] + a[3]
      )
        errors.push(
          "Digit regions must run left to right in this USB-down view and overlap vertically.",
        );
    }
  }
  if (
    !Array.isArray(p.digit_segments) ||
    p.digit_segments.length !== 3 ||
    !p.digit_segments.every((d) => Array.isArray(d) && d.length === 7)
  )
    return [
      ...errors,
      "Each digit needs seven known or unknown segment entries.",
    ];
  p.digit_segments.forEach((digit, i) =>
    digit.forEach((quad, bar) => {
      if (quad === null) return;
      if (!quadValid(quad, boxes[i]))
        errors.push(
          `Digit ${i + 1}, segment ${"abcdefg"[bar]}: mark four corners around a convex shape inside its digit region.`,
        );
      else
        for (let other = 0; other < bar; other++)
          if (
            digit[other] !== null &&
            quadValid(digit[other], boxes[i]) &&
            quadsOverlap(quad, digit[other])
          )
            errors.push(
              `Digit ${i + 1}: segments ${"abcdefg"[other]} and ${"abcdefg"[bar]} overlap.`,
            );
    }),
  );
  if (
    status &&
    (p.device_identity !== status.logical_id ||
      !same(p.image_controls, status.image_controls))
  )
    errors.push(
      "This draft belongs to another monitor or image orientation. Start a matching draft; existing geometry is kept for export.",
    );
  return errors;
}

export function editRegion(profile, index, visible) {
  const old = region(profile, index);
  const next = setRegion(profile, index, nativeRect(visible));
  if (old && index < 3) {
    const prior = visibleRect(old),
      dx = prior[0] - visible[0],
      dy = visible[1] - prior[1];
    next.digit_segments[index] = next.digit_segments[index].map(
      (quad) => quad?.map(([x, y]) => [x + dx, y + dy]) ?? null,
    );
  }
  return next;
}
export function translateRegion(profile, index, dx, dy) {
  const box = region(profile, index);
  if (!box) return clone(profile);
  const visible = visibleRect(box);
  visible[0] += dx;
  visible[1] += dy;
  const result = editRegion(profile, index, visible);
  return rectangleValid(region(result, index)) ? result : clone(profile);
}
export function editCorner(profile, digit, bar, corner, visible) {
  const next = clone(profile);
  next.digit_segments[digit][bar][corner] = nativePoint(visible);
  return next;
}
export function template(status) {
  return {
    version: 1,
    hardware_profile: "xiao-esp32s3-sense-ov3660-round-display",
    coordinates: "native-sensor",
    device_identity: status.logical_id,
    geometry: "",
    camera: clone(status.camera),
    image_controls: clone(status.image_controls),
    regions: {
      digits: [null, null, null],
      status_led: null,
      water_quality_led: null,
    },
    digit_segments: Array.from({ length: 3 }, () => Array(7).fill(null)),
  };
}

export class Draft {
  constructor() {
    this.value = null;
    this.base = null;
    this.state = null;
    this.history = [];
  }
  observe(state) {
    this.state = clone(state);
    if (this.value === null && state.current)
      this.load(state.current.profile ?? template(state.current));
  }
  load(profile) {
    if (!editable(profile))
      throw new Error(
        "This file has unsupported calibration structure. The current draft was preserved.",
      );
    this.value = normalize(profile);
    this.base = this.state?.context;
    this.history = [];
  }
  change(next) {
    if (same(this.value, next)) return;
    this.history.push(clone(this.value));
    if (this.history.length > 30) this.history.shift();
    this.value = next;
  }
  undo() {
    if (this.history.length) this.value = this.history.pop();
  }
  get stale() {
    return this.state?.context !== this.base;
  }
  review(image) {
    const status = this.state?.current;
    if (
      !status ||
      image?.context !== this.state.context ||
      this.value.device_identity !== status.logical_id ||
      !same(this.value.image_controls, status.image_controls)
    )
      throw new Error(
        "Capture matching imagery or start a new draft for the changed image orientation.",
      );
    this.change({ ...clone(this.value), camera: clone(status.camera) });
    this.base = this.state.context;
  }
  applied(action, state) {
    this.observe(state);
    if (action === "align") return; // Viewing the monitor is not draft review.
    if (action === "apply") this.value = normalize(state.current.profile);
    if (
      action === "camera" &&
      same(this.value?.image_controls, state.current.image_controls)
    )
      this.value.camera = clone(state.current.camera);
    this.base = state.context;
  }
  problems(image) {
    if (!this.value || !this.state?.current)
      return ["Read monitor state to begin."];
    const errors = validate(this.value, this.state.current);
    if (this.state.blocked)
      errors.unshift("Read monitor state to resolve the unconfirmed outcome.");
    if (this.stale)
      errors.unshift(
        "Monitor state changed. Capture, review, and use the current camera settings for this draft.",
      );
    if (!same(this.value.camera, this.state.current.camera))
      errors.unshift(
        "Draft camera settings differ. Apply them using the camera controls first, or use the current settings after a new capture.",
      );
    if (!image || image.context !== this.state.context)
      errors.unshift("Capture a new snapshot for the current monitor state.");
    return errors;
  }
  get canSave() {
    const c = this.state?.current;
    return (
      !!c &&
      !this.stale &&
      !this.state.blocked &&
      !c.save_blocked &&
      c.applied === true &&
      c.state === "active" &&
      profileKey(this.value) === profileKey(c.profile) &&
      profileKey(this.value) !== profileKey(this.state.saved?.profile)
    );
  }
}
