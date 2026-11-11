import {
  WIDTH,
  HEIGHT,
  REGIONS,
  SEGMENTS,
  Draft,
  clone,
  normalize,
  canonical,
  profileKey,
  region,
  setRegion,
  visibleRect,
  visiblePoint,
  nativePoint,
  nativeRect,
  pointerPixel,
  translateRegion,
  editRegion,
  editCorner,
  template,
} from "/model.js";

const $ = (id) => document.getElementById(id);
const draft = new Draft();
const canvas = $("panel"),
  context = canvas.getContext("2d");
// The launch fragment is not sent in HTTP requests, referrers, or static HTML.
// It grants this browser access to the helper, never to the device directly.
const token = new URLSearchParams(location.hash.slice(1)).get("session") ?? "";
let busy = false,
  image = null,
  bitmap = null,
  selected = 0,
  segment = -1,
  corner = -1,
  mode = "move",
  markPoints = [],
  drag = null;

function message(text, type = "") {
  $("message").textContent = text;
  $("message").className = type;
}
async function api(action, value = {}) {
  if (!token)
    throw new Error("Open the full link printed by the local helper.");
  let response, result;
  try {
    response = await fetch(`/api/${action}`, {
      method: "POST",
      cache: "no-store",
      headers: { "Content-Type": "application/json", "X-Editor-Token": token },
      body: JSON.stringify(value),
    });
    result = await response.json();
  } catch {
    if (draft.state) draft.state.blocked = true;
    throw new Error(
      "The helper's reply is unconfirmed. Read monitor state before another change; your draft is kept.",
    );
  }
  if (result.state) draft.observe(result.state);
  if (!response.ok || !result.ok)
    throw new Error(
      result.message ??
        "The helper could not confirm this request. Read monitor state before another change.",
    );
  return result;
}
async function run(text, work) {
  if (busy) return;
  busy = true;
  message(text, "busy");
  render();
  try {
    await work();
  } catch (error) {
    message(error.message, "error");
  } finally {
    busy = false;
    render();
  }
}
function option(value, title) {
  const node = document.createElement("option");
  node.value = value;
  node.textContent = title;
  return node;
}
REGIONS.forEach((name, i) => $("region").append(option(i, name)));
$("segment").append(option(-1, "Region only"));
SEGMENTS.forEach((name, i) => $("segment").append(option(i, name)));

function loadCamera(camera) {
  if (!camera) return;
  $("exposure").value = camera.exposure_code;
  $("gain").value = camera.gain_code;
  $("auto-exposure").checked = camera.auto_exposure;
  $("auto-gain").checked = camera.auto_gain;
  $("auto-white-balance").checked = camera.auto_white_balance;
}
function files(names) {
  $("profile-files").replaceChildren(
    ...names.map((name) => option(name, name)),
  );
}
function replace(profile) {
  // Reject unsupported structure before the editor tries to navigate it. Null
  // draft regions remain editable; ordinary geometry errors are shown inline.
  const normalized = normalize(profile);
  if (
    !normalized?.regions ||
    !Array.isArray(normalized.regions.digits) ||
    normalized.regions.digits.length !== 3 ||
    !Array.isArray(normalized.digit_segments) ||
    normalized.digit_segments.length !== 3 ||
    !normalized.digit_segments.every(
      (bars) => Array.isArray(bars) && bars.length === 7,
    )
  )
    throw new Error(
      "This file is not an editable calibration profile. The current draft was preserved.",
    );
  draft.load(normalized);
  $("geometry").value = normalized.geometry ?? "";
  loadCamera(normalized.camera);
  markPoints = [];
  corner = -1;
  mode = "move";
}
function change(next) {
  draft.change(next);
  render();
}
function numberField(parent, label, value, min, max, changed) {
  const wrapper = document.createElement("label");
  wrapper.textContent = label;
  const input = document.createElement("input");
  input.type = "number";
  input.min = min;
  input.max = max;
  input.step = 1;
  input.dataset.field = label;
  input.value = value;
  input.disabled = busy || !draft.value;
  input.addEventListener("change", () => {
    const value = Number(input.value);
    if (input.value !== "" && Number.isInteger(value)) changed(value);
    else render();
  });
  wrapper.append(input);
  parent.append(wrapper);
}
function renderFields() {
  const focus = document.activeElement?.dataset.field;
  $("bounds").replaceChildren();
  $("corners").replaceChildren();
  const box = draft.value ? region(draft.value, selected) : null;
  if (box) {
    const values = visibleRect(box);
    ["Left", "Top", "Width", "Height"].forEach((label, i) =>
      numberField(
        $("bounds"),
        label,
        values[i],
        i < 2 ? 0 : 4,
        i % 2 ? HEIGHT : WIDTH,
        (value) => {
          values[i] = value;
          change(editRegion(draft.value, selected, values));
        },
      ),
    );
  }
  const bars = selected < 3 ? draft.value?.digit_segments?.[selected] : null;
  const quad = bars && segment >= 0 ? bars[segment] : null;
  $("segment-status").textContent = bars
    ? `${bars.filter((x) => x !== null).length} of 7 segments marked. ${segment < 0 ? "Choose a segment to inspect its corners." : quad ? "Drag a corner or select its number, then use arrow keys. Shift moves 10 pixels." : "Unknown: mark only a segment you can inspect."}`
    : "LEDs use a region; no segment geometry is inferred.";
  if (quad && Array.isArray(quad) && quad.length === 4)
    quad.forEach((point, i) => {
      if (!Array.isArray(point) || point.length !== 2) return;
      const row = document.createElement("div");
      row.className = "corner-row" + (corner === i ? " selected" : "");
      const button = document.createElement("button");
      button.textContent = i + 1;
      button.title = `Select corner ${i + 1}`;
      button.addEventListener("click", () => {
        corner = i;
        render();
        canvas.focus();
      });
      row.append(button);
      const visible = visiblePoint(point);
      ["X", "Y"].forEach((label, axis) =>
        numberField(
          row,
          `Corner ${i + 1} ${label}`,
          visible[axis],
          0,
          axis ? 239 : 319,
          (value) => {
            visible[axis] = value;
            corner = i;
            change(editCorner(draft.value, selected, segment, i, visible));
          },
        ),
      );
      $("corners").append(row);
    });
  if (focus)
    [...document.querySelectorAll("input[data-field]")]
      .find((input) => input.dataset.field === focus)
      ?.focus({ preventScroll: true });
}
function render() {
  const current = draft.state?.current;
  const ready = !!current && !busy && !draft.state.blocked;
  $("read").disabled = busy || !token;
  $("capture").disabled = busy || !current;
  for (const id of ["camera", "normal", "align"]) $(id).disabled = !ready;
  $("align").disabled ||= current?.applied !== true;
  $("new").disabled = busy || !current;
  $("open").disabled = busy || !$("file").value;
  $("saved").disabled =
    busy || !draft.state?.saved?.confirmed || !draft.state.saved.profile;
  $("export").disabled = busy || !draft.value;
  $("geometry").disabled = busy || !draft.value;
  $("undo").disabled = busy || draft.history.length === 0;
  $("review").disabled =
    !ready || !image || image.context !== draft.state.context;
  $("apply").disabled = busy || draft.problems(image).length > 0;
  $("save").disabled = busy || !draft.canSave;
  $("segment").disabled = selected >= 3 || !draft.value || busy;
  $("mark").disabled =
    busy ||
    selected >= 3 ||
    segment < 0 ||
    !draft.value ||
    !region(draft.value, selected) ||
    !image;
  $("unknown").disabled = busy || selected >= 3 || segment < 0 || !draft.value;
  $("move").setAttribute("aria-pressed", mode === "move");
  $("draw").setAttribute("aria-pressed", mode === "draw");
  $("exposure").disabled = busy || !current || $("auto-exposure").checked;
  $("gain").disabled = busy || !current || $("auto-gain").checked;
  for (const id of ["auto-exposure", "auto-gain", "auto-white-balance"])
    $(id).disabled = busy || !current;
  if (current) {
    $("exposure").max = current.exposure_max;
    $("exposure-limit").textContent = `(0–${current.exposure_max})`;
    $("revisions").textContent =
      `Last read: ${current.applied ? "applied" : current.state}, revision ${current.revision}. Saved revision ${draft.state.saved?.confirmed ? draft.state.saved.saved_revision + " confirmed" : "unconfirmed"}.${current.save_blocked ? " Saved storage needs recovery." : ""}`;
    $("camera-readback").textContent =
      `Readback: exposure ${current.camera.exposure_code} (${current.camera.auto_exposure ? "automatic" : "manual"}), gain ${current.camera.gain_code} (${current.camera.auto_gain ? "automatic" : "manual"}), white balance ${current.camera.auto_white_balance ? "automatic" : "manual"}.`;
  }
  let label = "Draft only";
  if (!draft.value) label = "Not loaded";
  else if (draft.state?.blocked) label = "Readback required";
  else if (
    current?.applied &&
    profileKey(draft.value) === profileKey(current.profile)
  )
    label =
      draft.state.saved?.confirmed &&
      profileKey(draft.value) === profileKey(draft.state.saved.profile)
        ? "Saved on monitor"
        : "Applied temporarily";
  $("draft-status").textContent = label;
  $("problems").replaceChildren(
    ...draft.problems(image).map((text) => {
      const li = document.createElement("li");
      li.textContent = text;
      return li;
    }),
  );
  $("instruction").textContent =
    mode === "mark"
      ? `Click corner ${markPoints.length + 1} of 4 around the segment, following its perimeter. Escape cancels marking.`
      : mode === "draw"
        ? "Drag a rectangle around the selected element. Existing segment positions are kept for review."
        : "Drag the selected region, or select a segment corner. Arrow keys move 1 pixel; Shift moves 10. Escape cancels a drag.";
  renderFields();
  draw();
  age();
}
function age() {
  if (!image) return;
  const seconds = Math.max(
    0,
    Math.floor((Date.now() - Date.parse(image.received_at)) / 1000),
  );
  const compatible = image.context === draft.state?.context;
  $("freshness").textContent = compatible
    ? `Snapshot · ${seconds}s since received`
    : "Earlier snapshot · capture again";
  $("image-time").textContent =
    `Received ${new Date(image.received_at).toLocaleTimeString()}; source age at transfer ${Math.round((image.metadata.transfer_started_us - image.metadata.source_us) / 1000)} ms.`;
}
function outline(points, color, fill = false) {
  context.beginPath();
  points.forEach(([x, y], i) =>
    i ? context.lineTo(x, y) : context.moveTo(x, y),
  );
  context.closePath();
  if (fill) {
    context.fillStyle = color + "25";
    context.fill();
  }
  context.strokeStyle = color;
  context.stroke();
}
function draw() {
  context.setTransform(3, 0, 0, 3, 0, 0);
  context.clearRect(0, 0, WIDTH, HEIGHT);
  if (bitmap) {
    context.save();
    context.translate(WIDTH, 0);
    context.scale(-1, 1);
    context.globalAlpha = image.context === draft.state?.context ? 1 : 0.5;
    context.imageSmoothingEnabled = false;
    context.drawImage(bitmap, 0, 0, WIDTH, HEIGHT);
    context.restore();
  } else {
    context.fillStyle = "#11272f";
    context.fillRect(0, 0, WIDTH, HEIGHT);
    context.fillStyle = "#a7c3c8";
    context.font = "6px Segoe UI";
    context.textAlign = "center";
    context.fillText("Request a snapshot to inspect the panel", 160, 120);
    context.textAlign = "left";
  }
  context.lineWidth = 0.5;
  context.font = "5px Segoe UI";
  if (draft.value)
    REGIONS.forEach((name, i) => {
      const box = region(draft.value, i);
      if (!Array.isArray(box) || box.length !== 4) return;
      const [x, y, w, h] = visibleRect(box),
        color = i === selected ? "#ffdb61" : "#63d3cd";
      outline(
        [
          [x, y],
          [x + w, y],
          [x + w, y + h],
          [x, y + h],
        ],
        color,
      );
      context.fillStyle = color;
      context.fillText(name, x, Math.max(5, y - 2));
      if (i >= 3) return;
      draft.value.digit_segments[i].forEach((quad, bar) => {
        if (
          !Array.isArray(quad) ||
          quad.length !== 4 ||
          !quad.every((p) => Array.isArray(p) && p.length === 2)
        )
          return;
        const points = quad.map((p) => visiblePoint(p).map((v) => v + 0.5));
        const picked = i === selected && bar === segment;
        outline(points, picked ? "#ffdb61" : "#b8e5d7", picked);
        if (picked)
          points.forEach(([x, y], index) => {
            context.beginPath();
            context.arc(x, y, index === corner ? 2 : 1.3, 0, Math.PI * 2);
            context.fillStyle = index === corner ? "#ffffff" : "#ffdb61";
            context.fill();
            context.fillText(index + 1, x + 2, y - 2);
          });
      });
    });
  if (mode === "mark")
    markPoints.forEach(([x, y], i) => {
      context.fillStyle = "#ffdb61";
      context.fillRect(x - 1, y - 1, 2, 2);
      context.fillText(i + 1, x + 2, y - 2);
    });
}

$("read").addEventListener("click", () =>
  run("Reading active and saved calibration…", async () => {
    const initial = !draft.value;
    const result = await api("read");
    files(result.files);
    if (initial) {
      $("geometry").value = draft.value.geometry;
      loadCamera(draft.state.current.camera);
    }
    message(
      draft.state.blocked
        ? "State remains unconfirmed. Wait for pending work, then read again. Your draft is kept."
        : "Monitor state read. Capture a snapshot to inspect the draft.",
    );
  }),
);
$("capture").addEventListener("click", () =>
  run("Requesting a fresh camera snapshot…", async () => {
    const result = await api("capture");
    const raw = Uint8Array.from(atob(result.image.png), (x) => x.charCodeAt(0));
    const next = await createImageBitmap(
      new Blob([raw], { type: "image/png" }),
    );
    bitmap?.close();
    bitmap = next;
    image = result.image;
    message(
      "Snapshot received. Draft edits were preserved; inspect the outlines against these pixels.",
    );
  }),
);
for (const action of ["apply", "save"])
  $(action).addEventListener("click", () =>
    run(
      action === "save"
        ? "Saving and reading back the durable profile…"
        : "Applying the complete draft and checking fresh camera progress…",
      async () => {
        const value = {
          context: draft.base,
          profile: canonical(draft.value),
        };
        if (action === "apply") value.image = image?.id;
        const result = await api(action, value);
        draft.applied(action, result.state);
        message(
          action === "save"
            ? "Saved profile confirmed by readback. The monitor can reload it independently."
            : "Calibration applied temporarily. Inspect it, then use Save on monitor to retain it across restarts.",
        );
      },
    ),
  );
$("camera").addEventListener("click", () =>
  run("Applying camera settings and reading back their values…", async () => {
    if (
      !$("exposure").value ||
      !$("gain").value ||
      !$("exposure").reportValidity() ||
      !$("gain").reportValidity()
    )
      throw new Error("Enter camera driver codes within the displayed limits.");
    const camera = {
      auto_exposure: $("auto-exposure").checked,
      auto_gain: $("auto-gain").checked,
      auto_white_balance: $("auto-white-balance").checked,
      exposure_code: Number($("exposure").value),
      gain_code: Number($("gain").value),
    };
    const result = await api("camera", {
      context: draft.state.context,
      camera,
    });
    draft.applied("camera", result.state);
    loadCamera(result.state.current.camera);
    message(
      "Camera settings read back. Active calibration was cleared. Capture again and review the retained geometry.",
    );
  }),
);
$("review").addEventListener("click", () => {
  try {
    draft.review(image);
    loadCamera(draft.value.camera);
    message(
      "Draft now uses the reviewed monitor state and camera settings. Geometry still needs your visual check.",
    );
  } catch (error) {
    message(error.message, "error");
  }
  render();
});
$("geometry").addEventListener("input", () => {
  if (draft.value)
    change({ ...clone(draft.value), geometry: $("geometry").value });
});
$("region").addEventListener("change", () => {
  selected = Number($("region").value);
  corner = -1;
  markPoints = [];
  mode = "move";
  render();
});
$("segment").addEventListener("change", () => {
  segment = Number($("segment").value);
  corner = -1;
  markPoints = [];
  mode = "move";
  render();
});
for (const nextMode of ["move", "draw"])
  $(nextMode).addEventListener("click", () => {
    mode = nextMode;
    markPoints = [];
    corner = -1;
    render();
  });
$("undo").addEventListener("click", () => {
  draft.undo();
  $("geometry").value = draft.value.geometry;
  render();
});
$("mark").addEventListener("click", () => {
  mode = "mark";
  markPoints = [];
  corner = -1;
  render();
  canvas.focus();
});
$("unknown").addEventListener("click", () => {
  const next = clone(draft.value);
  next.digit_segments[selected][segment] = null;
  corner = -1;
  change(next);
});
for (const id of ["auto-exposure", "auto-gain"])
  $(id).addEventListener("change", render);
function mayReplace() {
  return (
    !draft.value ||
    profileKey(draft.value) === profileKey(draft.state?.saved?.profile) ||
    confirm(
      "Replace the current draft? Export it first if you want to keep it.",
    )
  );
}
$("file").addEventListener("input", render);
$("scale").addEventListener("change", () => {
  canvas.style.width =
    $("scale").value === "fit" ? "" : $("scale").value + "px";
});
$("open").addEventListener("click", () => {
  if (!mayReplace()) return;
  run("Opening a private profile file…", async () => {
    const result = await api("open", { name: $("file").value });
    replace(result.profile);
    message(
      "File opened as a local draft. Nothing was applied or saved on the monitor.",
    );
  });
});
$("saved").addEventListener("click", () => {
  if (!mayReplace()) return;
  replace(draft.state.saved.profile);
  message(
    "Saved profile copied into the draft. Device operation is unchanged.",
  );
  render();
});
$("new").addEventListener("click", () => {
  if (!mayReplace()) return;
  replace(template(draft.state.current));
  message(
    "New draft. Mark all five regions; leave unobserved segments unknown.",
  );
  render();
});
$("export").addEventListener("click", () =>
  run(
    "Exporting the private draft without replacing an existing file…",
    async () => {
      const result = await api("export", {
        name: $("filename").value,
        profile: canonical(draft.value),
      });
      files(result.files);
      message(`Draft exported as ${result.name}. No device settings changed.`);
    },
  ),
);
for (const id of ["align", "normal"])
  $(id).addEventListener("click", () =>
    run("Updating the monitor's local viewing mode…", async () => {
      const result = await api("align", {
        context: draft.state.context,
        reference: id === "normal" ? -1 : selected,
      });
      draft.applied("align", result.state);
      message(
        id === "normal"
          ? "Normal independent preview restored."
          : "Monitor showing applied geometry for the selected region.",
      );
    }),
  );

canvas.addEventListener("pointerdown", (event) => {
  if (busy || !draft.value || !image || event.button !== 0) return;
  canvas.focus();
  const point = pointerPixel(
    event.clientX,
    event.clientY,
    canvas.getBoundingClientRect(),
  );
  if (mode === "mark") {
    markPoints.push(point);
    if (markPoints.length === 4) {
      const next = clone(draft.value);
      next.digit_segments[selected][segment] = markPoints.map(nativePoint);
      mode = "move";
      markPoints = [];
      corner = 0;
      change(next);
    } else render();
    return;
  }
  let hit = -1;
  const quad =
    selected < 3 && segment >= 0
      ? draft.value.digit_segments[selected][segment]
      : null;
  if (mode === "move" && quad)
    hit = quad.findIndex((p) => {
      const visible = visiblePoint(p);
      return Math.hypot(visible[0] - point[0], visible[1] - point[1]) <= 4;
    });
  corner = hit;
  const box = region(draft.value, selected),
    visible = box ? visibleRect(box) : null;
  if (
    mode === "move" &&
    hit < 0 &&
    (!visible ||
      point[0] < visible[0] ||
      point[0] >= visible[0] + visible[2] ||
      point[1] < visible[1] ||
      point[1] >= visible[1] + visible[3])
  )
    return;
  drag = {
    start: point,
    original: clone(draft.value),
    next: clone(draft.value),
    kind: mode === "draw" ? "draw" : hit >= 0 ? "corner" : "move",
    corner: hit,
  };
  canvas.setPointerCapture(event.pointerId);
  draw();
});
canvas.addEventListener("pointermove", (event) => {
  if (!drag) return;
  const point = pointerPixel(
    event.clientX,
    event.clientY,
    canvas.getBoundingClientRect(),
  );
  if (drag.kind === "corner")
    drag.next = editCorner(
      drag.original,
      selected,
      segment,
      drag.corner,
      point,
    );
  else if (drag.kind === "move")
    drag.next = translateRegion(
      drag.original,
      selected,
      point[0] - drag.start[0],
      point[1] - drag.start[1],
    );
  else
    drag.next = setRegion(
      drag.original,
      selected,
      nativeRect([
        Math.min(point[0], drag.start[0]),
        Math.min(point[1], drag.start[1]),
        Math.abs(point[0] - drag.start[0]) + 1,
        Math.abs(point[1] - drag.start[1]) + 1,
      ]),
    );
  draft.value = drag.next;
  draw();
});
canvas.addEventListener("pointerup", () => {
  if (!drag) return;
  const { original, next } = drag;
  drag = null;
  draft.value = original;
  change(next);
});
canvas.addEventListener("pointercancel", () => {
  if (drag) {
    draft.value = drag.original;
    drag = null;
    render();
  }
});
canvas.addEventListener("keydown", (event) => {
  if (event.key === "Escape") {
    if (drag) draft.value = drag.original;
    drag = null;
    markPoints = [];
    mode = "move";
    render();
    return;
  }
  const movement = {
    ArrowLeft: [-1, 0],
    ArrowRight: [1, 0],
    ArrowUp: [0, -1],
    ArrowDown: [0, 1],
  }[event.key];
  if (!movement || busy || !draft.value) return;
  event.preventDefault();
  const [dx, dy] = movement.map((x) => x * (event.shiftKey ? 10 : 1));
  if (
    selected < 3 &&
    segment >= 0 &&
    corner >= 0 &&
    draft.value.digit_segments[selected][segment]
  ) {
    const point = visiblePoint(
      draft.value.digit_segments[selected][segment][corner],
    );
    change(
      editCorner(draft.value, selected, segment, corner, [
        point[0] + dx,
        point[1] + dy,
      ]),
    );
  } else change(translateRegion(draft.value, selected, dx, dy));
});
window.addEventListener("beforeunload", (event) => {
  if (
    draft.value &&
    profileKey(draft.value) !== profileKey(draft.state?.saved?.profile)
  )
    event.preventDefault();
});
setInterval(age, 1000);
render();
if (!token)
  message(
    "Open the full link printed by the local helper to access your calibration.",
    "error",
  );
