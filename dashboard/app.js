"use strict";
const $ = id => document.getElementById(id);
const state = { samples: [], result: null, index: 0, timer: null };
const palette = ["#d6eee6", "#dce7fc", "#fce5cf", "#e8ddf6", "#f8dfe7", "#d4edf3"];
const number = value => new Intl.NumberFormat(undefined, { maximumFractionDigits: 3 }).format(value);
function color(id) { let hash = 0; for (const char of id) hash = (hash * 31 + char.codePointAt(0)) >>> 0; return palette[hash % palette.length]; }
function element(tag, text, className) { const node = document.createElement(tag); if (text !== undefined) node.textContent = text; if (className) node.className = className; return node; }
function svg(tag, attributes = {}, text) { const node = document.createElementNS("http://www.w3.org/2000/svg", tag); for (const [key, value] of Object.entries(attributes)) node.setAttribute(key, value); if (text !== undefined) node.textContent = text; return node; }
function error(message) { $("error").textContent = message || ""; $("error").hidden = !message; }
async function api(path, payload) {
  const result = await fetch(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(payload) });
  const data = await result.json(); if (!result.ok) throw new Error(data.error || "Request failed"); return data;
}
function controls() {
  const enabled = $("experimental").checked;
  $("experiments").disabled = !enabled;
  for (const option of $("allocator").querySelectorAll("[data-extra]")) option.disabled = !enabled;
  if (!enabled && ["NEXT_FIT", "RANDOM_FIT"].includes($("allocator").value)) $("allocator").value = "FIRST_FIT";
  $("aging").disabled = !enabled || $("scheduler").value === "FCFS";
  $("max-bypass").disabled = !enabled || $("admission").value === "fifo";
  $("fairness").disabled = !enabled || $("recovery").checked;
  if ($("recovery").checked) $("fairness").value = "none";
  $("mode-label").textContent = enabled ? "Experimental policies" : "Standard baseline";
}
function loadSample() {
  const sample = state.samples.find(s => s.id === $("sample").value); if (!sample) return;
  $("workload").value = sample.workload;
  $("experimental").checked = ["compaction", "aging", "bypass", "recovery"].includes(sample.id);
  $("compact").checked = sample.id === "compaction";
  $("recovery").checked = sample.id === "recovery";
  $("scheduler").value = sample.id === "aging" ? "PRIORITY_PREEMPTIVE" : "FCFS";
  $("allocator").value = "FIRST_FIT"; $("capacity").value = 6; $("seed").value = 1;
  $("aging").value = sample.id === "aging" ? 2 : 0;
  $("admission").value = sample.id === "bypass" ? "bypass" : "fifo";
  $("max-bypass").value = sample.id === "bypass" ? 1 : 0; $("fairness").value = "none";
  controls(); error(""); $("status").textContent = "Ready to run this workload.";
}
function stop() { clearInterval(state.timer); state.timer = null; $("play").textContent = "Play"; }
async function run() {
  stop(); error(""); $("run").disabled = true; $("status").textContent = "Executing the C simulator…";
  const payload = {
    workload: $("workload").value, scheduler: $("scheduler").value, allocator: $("allocator").value,
    experimental: $("experimental").checked, capacity: Number($("capacity").value),
    compact: $("compact").checked, admission: $("admission").value,
    aging: $("aging").disabled ? 0 : Number($("aging").value),
    max_bypass: $("max-bypass").disabled ? 0 : Number($("max-bypass").value),
    fairness: $("fairness").value, recovery: $("recovery").checked, seed: Number($("seed").value)
  };
  try {
    state.result = await api("/api/run", payload); state.index = 0;
    $("step").max = state.result.frames.length - 1;
    for (const id of ["previous", "play", "next", "step", "download"]) $(id).disabled = false;
    $("status").textContent = `Completed ${state.result.processes.length} patients; ${state.result.frames.length} actual snapshots captured.`;
    $("unsafe-output").hidden = true; renderSummary(); renderFrame();
  } catch (e) { error(e.message); $("status").textContent = "Run failed. Check the input and policy combination."; }
  finally { $("run").disabled = false; }
}
function renderSummary() {
  const result = state.result, summary = result.summary;
  $("metrics").replaceChildren();
  for (const [label, value, unit] of [
    ["Average waiting", summary.AVERAGE_WAITING, "virtual time units"],
    ["Doctor utilization", summary.SERVICE_UTILIZATION_PCT, "% across two doctors"],
    ["Memory utilization", Number(result.pool[4]), "% time-weighted occupancy"],
    ["Completed", summary.COMPLETED_COUNT, `throughput ${number(summary.THROUGHPUT)} / unit`]
  ]) {
    const metric = element("div", undefined, "metric"); metric.append(element("span", label), element("strong", number(value)), element("small", unit)); $("metrics").append(metric);
  }
  $("evidence").replaceChildren();
  const details = [
    ["Exclusivity violations", result.checks.EXCLUSIVITY_VIOLATIONS],
    ["Unresolved deadlocks", result.checks.UNRESOLVED_DEADLOCKS],
    ["Cycles recovered", result.stats.recoveries], ["Compactions", result.stats.compactions],
    ["Slots moved", result.stats.moved_slots], ["Allocation scan probes", result.stats.search_steps],
    ["Max fragmentation", result.pool[5]], ["Average memory wait", number(summary.AVERAGE_MEMORY_WAIT)]
  ];
  for (const [label, value] of details) { const item = element("span"); item.append(document.createTextNode(`${label}: `), element("strong", String(value))); $("evidence").append(item); }
  const trace = result.trace.filter(row => !["MEM_ADMIT", "COMPLETE"].includes(row[6]));
  $("trace").textContent = trace.length ? trace.map(row => row.join(",")).join("\n") : "No resource operations in this baseline.";
}
function renderFrame() {
  if (!state.result) return;
  const frames = state.result.frames; state.index = Math.max(0, Math.min(state.index, frames.length - 1));
  const frame = frames[state.index]; $("step").value = state.index;
  $("frame-label").textContent = `Time ${frame.time} · step ${state.index + 1} / ${frames.length}`;
  $("previous").disabled = state.index === 0; $("next").disabled = state.index === frames.length - 1;
  $("doctors").replaceChildren();
  frame.doctors.forEach((pid, i) => { const item = element("div", undefined, "doctor"); item.append(element("span", `Doctor ${i + 1}`), element("strong", pid || "Idle")); $("doctors").append(item); });
  const occupied = frame.slots.filter(Boolean).length;
  $("memory-label").textContent = `${occupied} / ${frame.capacity} slots occupied`;
  $("memory").replaceChildren();
  const owners = [...new Set(frame.slots.filter(Boolean))];
  frame.slots.forEach((pid, i) => {
    const cell = element("div", undefined, "slot"); if (pid) cell.style.backgroundColor = color(pid);
    cell.setAttribute("aria-label", `Slot ${i}: ${pid || "free"}`); cell.append(element("small", `Slot ${i}`), element("strong", pid || "Free")); $("memory").append(cell);
  });
  $("memory-legend").replaceChildren();
  for (const pid of owners) { const item = element("span", undefined, "legend-item"), mark = element("span", undefined, "swatch"); mark.style.backgroundColor = color(pid); item.append(mark, document.createTextNode(pid)); $("memory-legend").append(item); }
  $("patients").replaceChildren();
  for (const p of frame.patients) {
    const row = element("tr");
    row.append(element("td", p.id)); const status = element("td"); status.append(element("span", p.state, `state ${p.state}`)); row.append(status);
    for (const text of [`${p.priority} → ${p.effective}`, `${p.remaining} / ${p.service}`, p.held.join(", ") || "—", p.reserved.join(", ") || "—"]) row.append(element("td", text));
    $("patients").append(row);
  }
  drawGraph(frame);
}
function cycleNodes(edges) {
  const adjacency = new Map(); for (const [from, to] of edges) { if (!adjacency.has(from)) adjacency.set(from, []); adjacency.get(from).push(to); }
  const visiting = new Set(), done = new Set(), stack = [];
  function visit(node) {
    if (visiting.has(node)) return new Set(stack.slice(stack.indexOf(node)));
    if (done.has(node)) return null;
    visiting.add(node); stack.push(node);
    for (const to of adjacency.get(node) || []) { const found = visit(to); if (found) return found; }
    stack.pop(); visiting.delete(node); done.add(node); return null;
  }
  for (const node of adjacency.keys()) { const found = visit(node); if (found) return found; }
  return new Set();
}
function drawGraph(frame) {
  const host = $("graph"); host.replaceChildren();
  if (!frame.resources.length) { host.append(element("p", "No declared resources in this baseline.", "caption")); $("cycle-label").textContent = "Resource-free"; $("cycle-label").className = "pill"; return; }
  const active = frame.patients.filter(p => p.waiting.length || p.reserved.length || frame.resources.some(r => r.owner === p.id));
  const patients = active.length ? active : frame.patients.slice(0, 8);
  const width = Math.max(220, host.clientWidth), height = Math.max(180, (Math.max(patients.length, frame.resources.length) + 1) * 50);
  const drawing = svg("svg", { viewBox: `0 0 ${width} ${height}`, role: "img", "aria-label": "Wait-for graph: patient requests and resource ownership" });
  drawing.append(svg("title", {}, "Patient/resource ownership and pending requests"));
  const defs = svg("defs"), marker = svg("marker", { id: "arrow", viewBox: "0 0 10 10", refX: 9, refY: 5, markerWidth: 6, markerHeight: 6, orient: "auto-start-reverse" });
  marker.append(svg("path", { d: "M 0 0 L 10 5 L 0 10 z", fill: "context-stroke" })); defs.append(marker); drawing.append(defs);
  const positions = new Map(), nodeWidth = Math.min(130, width * .35), left = nodeWidth / 2 + 8, right = width - left;
  patients.forEach((p, i) => positions.set(`p:${p.id}`, { x: left, y: 38 + i * 50, label: p.id, patient: true }));
  frame.resources.forEach((r, i) => positions.set(`r:${r.id}`, { x: right, y: 38 + i * 50, label: r.id, patient: false }));
  const edges = [];
  for (const p of patients) for (const resource of p.waiting) edges.push([`p:${p.id}`, `r:${resource}`, "request"]);
  for (const resource of frame.resources) if (resource.owner) edges.push([`r:${resource.id}`, `p:${resource.owner}`, "owner"]);
  if (frame.queue?.length > 1) for (const pid of frame.queue.slice(1)) edges.push([`p:${pid}`, `p:${frame.queue[0]}`, "queue"]);
  const cycle = cycleNodes(edges);
  $("cycle-label").textContent = cycle.size ? "Wait-for cycle" : "No cycle"; $("cycle-label").className = cycle.size ? "pill danger" : "pill";
  for (const [from, to, kind] of edges) {
    const a = positions.get(from), b = positions.get(to); if (!a || !b) continue;
    const x1 = a.x + (a.x < b.x ? nodeWidth / 2 : -nodeWidth / 2), x2 = b.x + (a.x < b.x ? -nodeWidth / 2 : nodeWidth / 2);
    const curved = kind === "owner" ? 10 : -10;
    const path = svg("path", { d: `M ${x1} ${a.y} Q ${width / 2} ${(a.y + b.y) / 2 + curved} ${x2} ${b.y}`, fill: "none", stroke: cycle.has(from) && cycle.has(to) ? "#c63434" : kind === "owner" ? "#237b69" : "#bb5260", "stroke-width": cycle.has(from) && cycle.has(to) ? 2.5 : 1.5, "marker-end": "url(#arrow)" });
    if (kind !== "owner") path.setAttribute("stroke-dasharray", "5 4");
    path.append(svg("title", {}, `${from.slice(2)} ${kind === "owner" ? "reserved by" : kind === "queue" ? "queued behind" : "requests"} ${to.slice(2)}`)); drawing.append(path);
  }
  for (const [id, node] of positions) {
    const group = svg("g"); group.append(svg("rect", { x: node.x - nodeWidth / 2, y: node.y - 15, width: nodeWidth, height: 30, rx: 6, fill: node.patient ? color(node.label) : "#edf2f7", stroke: cycle.has(id) ? "#c63434" : "#d1dce6" }));
    const text = svg("text", { x: node.x, y: node.y + 4, "text-anchor": "middle", "font-size": 14, fill: "#1c344a" }, node.label.length > Math.floor((nodeWidth - 12) / 8) ? node.label.slice(0, Math.max(3, Math.floor((nodeWidth - 12) / 8) - 1)) + "…" : node.label); text.append(svg("title", {}, node.label)); group.append(text); drawing.append(group);
  }
  host.append(drawing);
}
$("run").addEventListener("click", run); $("sample").addEventListener("change", loadSample); $("reset").addEventListener("click", loadSample);
for (const id of ["experimental", "scheduler", "admission", "recovery", "fairness"]) $(id).addEventListener("change", controls);
$("step").addEventListener("input", () => { stop(); state.index = Number($("step").value); renderFrame(); });
$("previous").addEventListener("click", () => { stop(); state.index--; renderFrame(); }); $("next").addEventListener("click", () => { stop(); state.index++; renderFrame(); });
$("play").addEventListener("click", () => {
  if (state.timer) return stop();
  if (state.index === state.result.frames.length - 1) state.index = 0;
  $("play").textContent = "Pause";
  state.timer = setInterval(() => { renderFrame(); if (state.index >= state.result.frames.length - 1) stop(); else state.index++; }, 500);
});
$("import").addEventListener("change", async event => { const file = event.target.files[0]; if (!file) return; if (file.size > 200000) return error("Input must be at most 200 KB."); $("workload").value = await file.text(); $("status").textContent = `Imported ${file.name}.`; });
$("download").addEventListener("click", () => { const url = URL.createObjectURL(new Blob([state.result.csv], { type: "text/csv;charset=utf-8" })); const a = element("a"); a.href = url; a.download = "hospital-results.csv"; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000); });
$("unsafe").addEventListener("click", async () => {
  stop(); error(""); $("unsafe").disabled = true;
  try {
    const result = await api("/api/deadlock-demo", {}); $("unsafe-output").textContent = result.output; $("unsafe-output").hidden = false;
    const observed = result.output.split("\n").map(line => line.split(",")).filter(r => r[0] === "UNSAFE" && r[2] === "HOLDS");
    drawGraph({ patients: observed.map(r => ({ id: r[1], waiting: [r[5]], reserved: [r[3]] })), resources: observed.map(r => ({ id: r[3], owner: r[1] })), queue: [] });
    $("cycle-label").textContent = "Captured unsafe cycle · demo exited";
  } catch (e) { error(e.message); } finally { $("unsafe").disabled = false; }
});
$("benchmark").addEventListener("click", async () => {
  error(""); $("benchmark").disabled = true; $("benchmark-result").textContent = "Measuring actual pthread operations…";
  try {
    const result = await api("/api/benchmark", {}), table = element("table"), head = element("thead"), header = element("tr");
    for (const label of ["Workload", "Lock strategy", "Verified operations", "Median ns / operation"]) header.append(element("th", label)); head.append(header); table.append(head);
    const body = element("tbody");
    for (const row of result.rows) { const tr = element("tr"); for (const value of [row.workload, row.strategy, row.operations, number(row.median_ns_per_operation)]) tr.append(element("td", String(value))); body.append(tr); }
    table.append(body); const wrap = element("div", undefined, "table-wrap"); wrap.append(table); $("benchmark-result").replaceChildren(wrap);
  } catch (e) { $("benchmark-result").textContent = ""; error(e.message); } finally { $("benchmark").disabled = false; }
});
window.addEventListener("resize", () => { if (state.result) renderFrame(); });
(async () => { try { const response = await fetch("/api/samples"); if (!response.ok) throw new Error("Could not load examples"); state.samples = await response.json(); for (const sample of state.samples) { const option = element("option", sample.label); option.value = sample.id; $("sample").append(option); } loadSample(); await run(); } catch (e) { error(e.message); } })();
