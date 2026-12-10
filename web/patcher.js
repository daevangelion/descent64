/* SPDX-License-Identifier: MIT */
// patcher.js — Zero-backend client-side WebAssembly N64 ROM patcher for Descent 64 (D1 & D2).
// Author: daevangelion

const D2_PLANETS = [
  { key: "groupa.pig", id: "groupa", label: "GROUPA.PIG", required: true },
  { key: "water.pig",  id: "water",  label: "WATER.PIG",  required: false },
  { key: "fire.pig",   id: "fire",   label: "FIRE.PIG",   required: false },
  { key: "ice.pig",    id: "ice",    label: "ICE.PIG",    required: false },
  { key: "alien1.pig", id: "alien1", label: "ALIEN1.PIG", required: false },
  { key: "alien2.pig", id: "alien2", label: "ALIEN2.PIG", required: false },
];

const D2_CORE_KEYS = ["descent2.hog", "descent2.ham", "descent2.s11", "descent2.s22"];
const D2_ALL_SET = new Set([...D2_CORE_KEYS, ...D2_PLANETS.map((p) => p.key)]);

const state = {
  wasmInstance: null,
  wasmMemory: null,
  baseRom: null,
  gmbk: null,
  mode: "none", // "none" | "d1" | "d2"
  hog: null,
  hogName: "",
  pig: null,
  pigName: "",
  d2Files: new Map(), // canonical lower filename -> { name, bytes }
  patchedRom: null,
  patchedName: "",
  patchedUrl: null,
  busy: false,
};

const $ = (id) => document.getElementById(id);

const ui = {
  statusWasm: $("status-wasm"),
  statusBase: $("status-base"),
  statusGmbk: $("status-gmbk"),
  dropzone: $("dropzone"),
  fileInput: $("file-input"),
  modeBar: $("mode-bar"),
  modeLabel: $("mode-label"),
  modeMeta: $("mode-meta"),
  slotsD1: $("slots-d1"),
  slotsD2: $("slots-d2"),
  slotHog: $("slot-hog"),
  slotHogVal: $("slot-hog-val"),
  slotPig: $("slot-pig"),
  slotPigVal: $("slot-pig-val"),
  slotD2Hog: $("slot-d2-hog"),
  slotD2HogVal: $("slot-d2-hog-val"),
  slotD2Ham: $("slot-d2-ham"),
  slotD2HamVal: $("slot-d2-ham-val"),
  slotD2Snd: $("slot-d2-snd"),
  slotD2SndVal: $("slot-d2-snd-val"),
  planetPills: Object.fromEntries(
    D2_PLANETS.map((p) => [
      p.key,
      { el: $(`pill-${p.id}`), val: $(`pill-${p.id}-val`), meta: p },
    ]),
  ),
  btnPatch: $("btn-patch"),
  btnDownload: $("btn-download"),
  btnClear: $("btn-clear"),
  btnClearLog: $("btn-clear-log"),
  btnCopyHash: $("btn-copy-hash"),
  resultBox: $("result-box"),
  resultBadge: $("result-badge"),
  resultTime: $("result-time"),
  resultKpis: $("result-kpis"),
  kpiLevels: $("kpi-levels"),
  kpiSize: $("kpi-size"),
  kpiEdition: $("kpi-edition"),
  hashRow: $("hash-row"),
  resultSha256: $("result-sha256"),
  logBox: $("log-box"),
};

const textDecoder = new TextDecoder("utf-8");
const textEncoder = new TextEncoder();

function formatBytes(n) {
  if (n >= 1048576) return `${(n / 1048576).toFixed(2)} MiB`;
  if (n >= 1024) return `${(n / 1024).toFixed(1)} KiB`;
  return `${n} B`;
}

function logLine(msg) {
  ui.logBox.textContent += msg.endsWith("\n") ? msg : `${msg}\n`;
  ui.logBox.scrollTop = ui.logBox.scrollHeight;
}

function logRaw(msg) {
  ui.logBox.textContent += msg;
  ui.logBox.scrollTop = ui.logBox.scrollHeight;
}

function setPill(el, cls, text) {
  el.classList.remove("ready", "warn", "error");
  if (cls) el.classList.add(cls);
  el.querySelector(".pill-val").textContent = text;
}

function d2ReadyInputs() {
  return (
    state.d2Files.has("descent2.hog") &&
    state.d2Files.has("descent2.ham") &&
    state.d2Files.has("groupa.pig")
  );
}

function updateControls() {
  const readyAssets = Boolean(state.wasmInstance && state.baseRom);
  const isD2 = state.mode === "d2";
  const isD1 = state.mode === "d1";

  const readyInputs = isD2 ? d2ReadyInputs() : Boolean(state.hog && state.pig);
  ui.btnPatch.disabled = state.busy || !readyAssets || !readyInputs;
  ui.btnDownload.disabled = state.busy || !state.patchedRom;
  ui.btnDownload.textContent = state.patchedName
    ? `Download ${state.patchedName}`
    : "Download Patched .z64";

  ui.modeBar.classList.remove("d1", "d2");
  if (isD2) {
    ui.modeBar.classList.add("d2");
    let loadedPlanets = 0;
    for (const p of D2_PLANETS) {
      if (state.d2Files.has(p.key)) loadedPlanets++;
    }
    const missing = [];
    if (!state.d2Files.has("descent2.hog")) missing.push("DESCENT2.HOG");
    if (!state.d2Files.has("descent2.ham")) missing.push("DESCENT2.HAM");
    if (!state.d2Files.has("groupa.pig")) missing.push("GROUPA.PIG");
    ui.modeLabel.textContent = "Detected: Descent 2";
    ui.modeMeta.textContent =
      missing.length > 0
        ? `Missing required: ${missing.join(", ")}`
        : `Ready • ${loadedPlanets}/6 Planet PIGs • ${
            state.d2Files.has("descent2.s11")
              ? "S11 SFX"
              : state.d2Files.has("descent2.s22")
                ? "S22 SFX"
                : "Synth SFX"
          }`;
    ui.slotsD1.classList.add("hidden");
    ui.slotsD2.classList.remove("hidden");
  } else if (isD1) {
    ui.modeBar.classList.add("d1");
    ui.modeLabel.textContent = "Detected: Descent 1";
    ui.modeMeta.textContent =
      state.hog && state.pig
        ? "Ready (Registered v1.4a or Shareware v1.4)"
        : "Waiting for DESCENT.HOG + DESCENT.PIG";
    ui.slotsD1.classList.remove("hidden");
    ui.slotsD2.classList.add("hidden");
  } else {
    ui.modeLabel.textContent = "Auto-Detect: Drop D1 or D2 Files";
    ui.modeMeta.textContent = "Supports loose files, multi-select, .zip, .tar.gz";
    ui.slotsD1.classList.remove("hidden");
    ui.slotsD2.classList.add("hidden");
  }

  // Update D1 slots
  if (state.hog) {
    ui.slotHog.classList.add("loaded");
    ui.slotHogVal.textContent = `${state.hogName} (${formatBytes(state.hog.length)})`;
  } else {
    ui.slotHog.classList.remove("loaded");
    ui.slotHogVal.textContent = "Waiting for file...";
  }

  if (state.pig) {
    ui.slotPig.classList.add("loaded");
    ui.slotPigVal.textContent = `${state.pigName} (${formatBytes(state.pig.length)})`;
  } else {
    ui.slotPig.classList.remove("loaded");
    ui.slotPigVal.textContent = "Waiting for file...";
  }

  // Update D2 core slots
  const d2Hog = state.d2Files.get("descent2.hog");
  if (d2Hog) {
    ui.slotD2Hog.classList.add("loaded");
    ui.slotD2HogVal.textContent = `${d2Hog.name} (${formatBytes(d2Hog.bytes.length)})`;
  } else {
    ui.slotD2Hog.classList.remove("loaded");
    ui.slotD2HogVal.textContent = "Waiting for file...";
  }

  const d2Ham = state.d2Files.get("descent2.ham");
  if (d2Ham) {
    ui.slotD2Ham.classList.add("loaded");
    ui.slotD2HamVal.textContent = `${d2Ham.name} (${formatBytes(d2Ham.bytes.length)})`;
  } else {
    ui.slotD2Ham.classList.remove("loaded");
    ui.slotD2HamVal.textContent = "Waiting for file...";
  }

  const d2Snd = state.d2Files.get("descent2.s11") || state.d2Files.get("descent2.s22");
  if (d2Snd) {
    ui.slotD2Snd.classList.add("loaded");
    ui.slotD2Snd.classList.remove("optional-missing");
    ui.slotD2SndVal.textContent = `${d2Snd.name} (${formatBytes(d2Snd.bytes.length)})`;
  } else {
    ui.slotD2Snd.classList.remove("loaded");
    ui.slotD2Snd.classList.add("optional-missing");
    ui.slotD2SndVal.textContent = "Optional SFX bank";
  }

  // Update D2 planet PIG pills
  for (const p of D2_PLANETS) {
    const entry = state.d2Files.get(p.key);
    const pill = ui.planetPills[p.key];
    if (!pill || !pill.el) continue;
    if (entry) {
      pill.el.classList.add("loaded");
      pill.val.textContent = formatBytes(entry.bytes.length);
    } else {
      pill.el.classList.remove("loaded");
      pill.val.textContent = p.required ? "Required" : "Fallback";
    }
  }
}

function revokePatchedUrl() {
  if (state.patchedUrl) {
    URL.revokeObjectURL(state.patchedUrl);
    state.patchedUrl = null;
  }
}

/* ============================================================================
 * Native Browser Archive Decompression (.zip, .tar.gz / .tgz, .tar)
 * ============================================================================ */

async function streamDecompress(bytes, format) {
  if (typeof DecompressionStream === "undefined") {
    throw new Error(
      `Browser lacks DecompressionStream('${format}'); please extract game files manually.`,
    );
  }
  const ds = new DecompressionStream(format);
  const writer = ds.writable.getWriter();
  const writePromise = writer.write(bytes).then(() => writer.close());
  const reader = ds.readable.getReader();
  const chunks = [];
  let total = 0;
  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    chunks.push(value);
    total += value.byteLength;
  }
  await writePromise;
  const out = new Uint8Array(total);
  let off = 0;
  for (const c of chunks) {
    out.set(c, off);
    off += c.byteLength;
  }
  return out;
}

function baseNameLower(p) {
  const norm = p.replace(/\\/g, "/");
  const idx = norm.lastIndexOf("/");
  return (idx >= 0 ? norm.slice(idx + 1) : norm).toLowerCase();
}

function isRecognizedArchiveMember(bn) {
  return bn === "descent.hog" || bn === "descent.pig" || D2_ALL_SET.has(bn);
}

function makeArchiveResult() {
  return {
    d1: { hog: null, hogName: "", pig: null, pigName: "" },
    d2: new Map(),
  };
}

function recordArchiveMember(found, fullName, data) {
  const bn = baseNameLower(fullName);
  if (bn === "descent.hog" && !found.d1.hog) {
    found.d1.hog = data;
    found.d1.hogName = fullName;
  } else if (bn === "descent.pig" && !found.d1.pig) {
    found.d1.pig = data;
    found.d1.pigName = fullName;
  } else if (D2_ALL_SET.has(bn) && !found.d2.has(bn)) {
    found.d2.set(bn, { name: fullName, bytes: data });
  }
}

function readCString(bytes, offset, maxLen) {
  let end = offset;
  const limit = Math.min(bytes.length, offset + maxLen);
  while (end < limit && bytes[end] !== 0) end++;
  return textDecoder.decode(bytes.subarray(offset, end));
}

function parseOctal(bytes, offset, len) {
  const s = readCString(bytes, offset, len).trim();
  if (!s) return 0;
  return parseInt(s, 8) || 0;
}

function extractFromTar(tarBytes) {
  const found = makeArchiveResult();
  let off = 0;
  let pendingLongName = null;

  while (off + 512 <= tarBytes.length) {
    let allZero = true;
    for (let i = 0; i < 512; i++) {
      if (tarBytes[off + i] !== 0) {
        allZero = false;
        break;
      }
    }
    if (allZero) break;

    const namePart = readCString(tarBytes, off, 100);
    const size = parseOctal(tarBytes, off + 124, 12);
    const typeFlag = tarBytes[off + 156];
    const magic = readCString(tarBytes, off + 257, 6);
    let fullName = namePart;
    if (magic.startsWith("ustar")) {
      const prefix = readCString(tarBytes, off + 345, 155);
      if (prefix) fullName = `${prefix}/${namePart}`;
    }
    if (pendingLongName !== null) {
      fullName = pendingLongName;
      pendingLongName = null;
    }

    const dataStart = off + 512;
    const dataEnd = dataStart + size;
    if (dataEnd > tarBytes.length) break;

    if (typeFlag === 76 /* 'L' GNU LongLink */) {
      pendingLongName = readCString(tarBytes, dataStart, size);
    } else if (typeFlag === 0 || typeFlag === 48 /* '0' regular file */) {
      const bn = baseNameLower(fullName);
      if (isRecognizedArchiveMember(bn)) {
        recordArchiveMember(found, fullName, tarBytes.slice(dataStart, dataEnd));
      }
    }

    const padded = (size + 511) & ~511;
    off = dataStart + padded;
  }
  return found;
}

async function extractFromZip(zipBytes) {
  const dv = new DataView(zipBytes.buffer, zipBytes.byteOffset, zipBytes.byteLength);
  // Locate End of Central Directory (PK\x05\x06) within trailing 64 KiB + 22 bytes
  const minPos = Math.max(0, zipBytes.length - 65557);
  let eocd = -1;
  for (let i = zipBytes.length - 22; i >= minPos; i--) {
    if (dv.getUint32(i, true) === 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) {
    throw new Error("Invalid ZIP archive (End of Central Directory not found).");
  }

  const cdEntries = dv.getUint16(eocd + 10, true);
  const cdOffset = dv.getUint32(eocd + 16, true);
  const found = makeArchiveResult();

  let pos = cdOffset;
  for (let i = 0; i < cdEntries && pos + 46 <= zipBytes.length; i++) {
    if (dv.getUint32(pos, true) !== 0x02014b50) break;
    const method = dv.getUint16(pos + 10, true);
    const compSize = dv.getUint32(pos + 20, true);
    const nameLen = dv.getUint16(pos + 28, true);
    const extraLen = dv.getUint16(pos + 30, true);
    const commentLen = dv.getUint16(pos + 32, true);
    const localHdrOff = dv.getUint32(pos + 42, true);

    const name = textDecoder.decode(zipBytes.subarray(pos + 46, pos + 46 + nameLen));
    pos += 46 + nameLen + extraLen + commentLen;

    const bn = baseNameLower(name);
    if (!isRecognizedArchiveMember(bn)) continue;

    if (localHdrOff + 30 > zipBytes.length || dv.getUint32(localHdrOff, true) !== 0x04034b50) {
      throw new Error(`Corrupt local header for ${name} inside ZIP.`);
    }
    const lNameLen = dv.getUint16(localHdrOff + 26, true);
    const lExtraLen = dv.getUint16(localHdrOff + 28, true);
    const dataOff = localHdrOff + 30 + lNameLen + lExtraLen;
    if (dataOff + compSize > zipBytes.length) {
      throw new Error(`Truncated ZIP entry for ${name}.`);
    }

    const raw = zipBytes.subarray(dataOff, dataOff + compSize);
    let data;
    if (method === 0) {
      data = raw.slice();
    } else if (method === 8) {
      data = await streamDecompress(raw, "deflate-raw");
    } else {
      throw new Error(`Unsupported ZIP compression method ${method} for ${name}.`);
    }

    recordArchiveMember(found, name, data);
  }
  return found;
}

/* ============================================================================
 * File Ingestion & D1/D2 Auto-Detection
 * ============================================================================ */

function applyArchiveResult(archiveName, res) {
  let count = 0;
  if (res.d2.size > 0) {
    for (const [key, entry] of res.d2.entries()) {
      state.d2Files.set(key, entry);
      logLine(`ui: extracted [D2] ${entry.name} (${formatBytes(entry.bytes.length)})`);
      count++;
    }
    state.mode = "d2";
  }
  if (res.d1.hog) {
    state.hog = res.d1.hog;
    state.hogName = res.d1.hogName;
    logLine(`ui: extracted [D1] ${res.d1.hogName} (${formatBytes(res.d1.hog.length)})`);
    count++;
    if (res.d2.size === 0) state.mode = "d1";
  }
  if (res.d1.pig) {
    state.pig = res.d1.pig;
    state.pigName = res.d1.pigName;
    logLine(`ui: extracted [D1] ${res.d1.pigName} (${formatBytes(res.d1.pig.length)})`);
    count++;
    if (res.d2.size === 0) state.mode = "d1";
  }
  if (count === 0) {
    logLine(`ui: no recognized Descent 1 or Descent 2 files found in ${archiveName}`);
  }
  return res.d2.size > 0;
}

async function handleFiles(fileList) {
  if (!fileList || fileList.length === 0 || state.busy) return;

  let sawD2 = false;
  let sawD1 = false;

  for (const file of fileList) {
    const lower = file.name.toLowerCase();
    const bn = baseNameLower(file.name);
    try {
      const buf = new Uint8Array(await file.arrayBuffer());

      if (D2_ALL_SET.has(bn)) {
        state.d2Files.set(bn, { name: file.name, bytes: buf });
        sawD2 = true;
        logLine(`ui: loaded [D2] ${file.name} (${formatBytes(buf.length)})`);
      } else if (bn === "descent.hog" || lower.endsWith(".hog")) {
        state.hog = buf;
        state.hogName = file.name;
        sawD1 = true;
        logLine(`ui: loaded [D1] ${file.name} (${formatBytes(buf.length)})`);
      } else if (bn === "descent.pig" || lower.endsWith(".pig")) {
        state.pig = buf;
        state.pigName = file.name;
        sawD1 = true;
        logLine(`ui: loaded [D1] ${file.name} (${formatBytes(buf.length)})`);
      } else if (
        lower.endsWith(".zip") ||
        (buf.length >= 4 && buf[0] === 0x50 && buf[1] === 0x4b && buf[2] === 0x03 && buf[3] === 0x04)
      ) {
        logLine(`ui: unpacking ZIP archive ${file.name} (${formatBytes(buf.length)})...`);
        const res = await extractFromZip(buf);
        if (applyArchiveResult(file.name, res)) sawD2 = true;
        else if (res.d1.hog || res.d1.pig) sawD1 = true;
      } else if (
        lower.endsWith(".tar.gz") ||
        lower.endsWith(".tgz") ||
        lower.endsWith(".gz") ||
        (buf.length >= 2 && buf[0] === 0x1f && buf[1] === 0x8b)
      ) {
        logLine(`ui: decompressing gzip/tar archive ${file.name} (${formatBytes(buf.length)})...`);
        const tarBytes = await streamDecompress(buf, "gzip");
        const res = extractFromTar(tarBytes);
        if (applyArchiveResult(file.name, res)) sawD2 = true;
        else if (res.d1.hog || res.d1.pig) sawD1 = true;
      } else if (lower.endsWith(".tar")) {
        logLine(`ui: reading TAR archive ${file.name} (${formatBytes(buf.length)})...`);
        const res = extractFromTar(buf);
        if (applyArchiveResult(file.name, res)) sawD2 = true;
        else if (res.d1.hog || res.d1.pig) sawD1 = true;
      } else {
        logLine(
          `ui: ignored unsupported file "${file.name}" (expected D1/D2 .hog/.pig/.ham/.s11/.s22, .zip, or .tar.gz)`,
        );
      }
    } catch (err) {
      logLine(`ui: ERROR reading ${file.name}: ${err.message}`);
    }
  }

  if (sawD2) {
    state.mode = "d2";
  } else if (sawD1) {
    state.mode = "d1";
  }

  updateControls();
}

/* ============================================================================
 * WebAssembly Patching & SHA-256 Digest
 * ============================================================================ */

async function sha256Hex(bytes) {
  if (globalThis.crypto && globalThis.crypto.subtle) {
    const digest = await globalThis.crypto.subtle.digest("SHA-256", bytes);
    return Array.from(new Uint8Array(digest))
      .map((b) => b.toString(16).padStart(2, "0"))
      .join("");
  }
  return "(WebCrypto unavailable on insecure origin)";
}

function triggerDownload(bytes, filename) {
  revokePatchedUrl();
  const blob = new Blob([bytes], { type: "application/octet-stream" });
  state.patchedUrl = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = state.patchedUrl;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
}

function editionMetadata(outEdition, outLevels) {
  if (outEdition === 3) {
    return {
      filename: "descent64-d2.z64",
      badge: `Descent 2 Registered \u2014 ${outLevels} Levels`,
      shortEdition: "D2 Registered",
    };
  }
  if (outEdition === 2) {
    return {
      filename: "descent64-d1.z64",
      badge: `Descent 1 Registered \u2014 ${outLevels} Levels`,
      shortEdition: "D1 Registered",
    };
  }
  if (outEdition === 1) {
    return {
      filename: "descent64-shareware.z64",
      badge: `Descent 1 Shareware \u2014 ${outLevels} Levels`,
      shortEdition: "D1 Shareware",
    };
  }
  return {
    filename: "descent64.z64",
    badge: "Synth Demo",
    shortEdition: "Synth",
  };
}

async function runPatch() {
  const isD2 = state.mode === "d2";
  if (!state.wasmInstance || !state.baseRom || state.busy) return;
  if (isD2 ? !d2ReadyInputs() : !(state.hog && state.pig)) return;

  state.busy = true;
  state.patchedRom = null;
  state.patchedName = "";
  revokePatchedUrl();
  updateControls();

  ui.resultBox.classList.remove("ok", "err");
  ui.resultBox.classList.add("visible");
  ui.resultBadge.className = "badge";
  ui.resultBadge.textContent = isD2
    ? "Cooking & Patching Descent 2..."
    : "Cooking & Patching Descent 1...";
  ui.resultTime.textContent = "";
  ui.resultKpis.style.display = "none";
  ui.hashRow.style.display = "none";

  // Allow browser to paint busy state before synchronous WASM cooking
  await new Promise((r) => setTimeout(r, 24));

  try {
    const {
      memory,
      wasm_alloc,
      wasm_reset,
      wasm_patch_rom,
      wasm_d2_clear,
      wasm_d2_add_file,
      wasm_patch_rom_d2,
    } = state.wasmInstance.exports;

    wasm_reset();

    const allocCopy = (arr) => {
      if (!arr || arr.length === 0) return 0;
      const ptr = wasm_alloc(arr.length) >>> 0;
      if (!ptr) throw new Error(`WASM out of memory allocating ${arr.length} bytes`);
      new Uint8Array(memory.buffer, ptr, arr.length).set(arr);
      return ptr;
    };

    const allocCString = (str) => {
      const enc = textEncoder.encode(str);
      const ptr = wasm_alloc(enc.length + 1) >>> 0;
      if (!ptr) throw new Error(`WASM out of memory allocating string "${str}"`);
      const view = new Uint8Array(memory.buffer, ptr, enc.length + 1);
      view.set(enc);
      view[enc.length] = 0;
      return ptr;
    };

    const basePtr = allocCopy(state.baseRom);
    const gmbkPtr = allocCopy(state.gmbk);
    const metaPtr = wasm_alloc(16) >>> 0;
    if (!metaPtr) throw new Error("WASM out of memory allocating output metadata");

    let rc = -1;
    let elapsedMs = 0;

    if (isD2) {
      if (!wasm_d2_clear || !wasm_d2_add_file || !wasm_patch_rom_d2) {
        throw new Error("Loaded WASM module does not export Descent 2 entrypoints.");
      }
      wasm_d2_clear();

      const orderedKeys = [
        "descent2.hog",
        "descent2.ham",
        state.d2Files.has("descent2.s11") ? "descent2.s11" : "descent2.s22",
        ...D2_PLANETS.map((p) => p.key),
      ];
      for (const key of orderedKeys) {
        const entry = state.d2Files.get(key);
        if (!entry) continue;
        const namePtr = allocCString(key.toUpperCase());
        const dataPtr = allocCopy(entry.bytes);
        const addRc = wasm_d2_add_file(namePtr, dataPtr, entry.bytes.length >>> 0);
        if (addRc !== 0) {
          wasm_reset();
          throw new Error(`wasm_d2_add_file(${key.toUpperCase()}) failed with code ${addRc}`);
        }
      }

      const t0 = performance.now();
      rc = wasm_patch_rom_d2(
        basePtr,
        state.baseRom.length >>> 0,
        gmbkPtr,
        (state.gmbk ? state.gmbk.length : 0) >>> 0,
        metaPtr,
        metaPtr + 4,
        metaPtr + 8,
        metaPtr + 12,
      );
      elapsedMs = performance.now() - t0;

      if (rc !== 0) {
        wasm_reset();
        throw new Error(`wasm_patch_rom_d2 failed with code ${rc}`);
      }
    } else {
      const hogPtr = allocCopy(state.hog);
      const pigPtr = allocCopy(state.pig);

      const t0 = performance.now();
      rc = wasm_patch_rom(
        basePtr,
        state.baseRom.length >>> 0,
        hogPtr,
        state.hog.length >>> 0,
        pigPtr,
        state.pig.length >>> 0,
        gmbkPtr,
        (state.gmbk ? state.gmbk.length : 0) >>> 0,
        metaPtr,
        metaPtr + 4,
        metaPtr + 8,
        metaPtr + 12,
      );
      elapsedMs = performance.now() - t0;

      if (rc !== 0) {
        wasm_reset();
        throw new Error(`wasm_patch_rom failed with code ${rc}`);
      }
    }

    const dv = new DataView(memory.buffer);
    const outPtr = dv.getUint32(metaPtr + 0, true);
    const outLen = dv.getUint32(metaPtr + 4, true);
    const outEdition = dv.getUint32(metaPtr + 8, true);
    const outLevels = dv.getUint32(metaPtr + 12, true);

    if (!outPtr || !outLen) {
      wasm_reset();
      throw new Error("Patcher returned an empty ROM buffer.");
    }

    const patched = new Uint8Array(memory.buffer, outPtr, outLen).slice();
    wasm_reset();

    const meta = editionMetadata(outEdition, outLevels);
    state.patchedRom = patched;
    state.patchedName = meta.filename;
    const hash = await sha256Hex(patched);

    ui.resultBox.classList.add("ok");
    ui.resultBadge.className = "badge ok";
    ui.resultBadge.textContent = meta.badge;
    ui.resultTime.textContent = `Patched in ${(elapsedMs / 1000).toFixed(2)}s`;
    ui.kpiLevels.textContent = String(outLevels);
    ui.kpiSize.textContent = formatBytes(outLen);
    ui.kpiEdition.textContent = meta.shortEdition;
    ui.resultSha256.textContent = hash;
    ui.resultKpis.style.display = "grid";
    ui.hashRow.style.display = "flex";

    logLine(`ui: SHA-256 ${hash}`);
    logLine(`ui: starting download of ${meta.filename} (${formatBytes(outLen)})`);
    triggerDownload(patched, meta.filename);
  } catch (err) {
    ui.resultBox.classList.add("err");
    ui.resultBadge.className = "badge err";
    ui.resultBadge.textContent = "Patch Failed";
    ui.resultTime.textContent = err.message;
    logLine(`ui: ERROR ${err.message}`);
  } finally {
    state.busy = false;
    updateControls();
  }
}

/* ============================================================================
 * Startup Asset Fetching & Event Wiring
 * ============================================================================ */

async function fetchBinary(url) {
  const res = await fetch(url);
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  return new Uint8Array(await res.arrayBuffer());
}

async function initAssets() {
  const wasmTask = fetchBinary("descent64-patcher.wasm")
    .then(async (bytes) => {
      const { instance } = await WebAssembly.instantiate(bytes, {
        env: {
          wasm_log(ptr, len) {
            if (!state.wasmMemory || len === 0) return;
            logRaw(textDecoder.decode(new Uint8Array(state.wasmMemory.buffer, ptr, len)));
          },
          wasm_abort(code) {
            throw new Error(`WASM aborted (code ${code})`);
          },
        },
      });
      state.wasmInstance = instance;
      state.wasmMemory = instance.exports.memory;
      setPill(ui.statusWasm, "ready", formatBytes(bytes.length));
      logLine(`init: loaded descent64-patcher.wasm (${formatBytes(bytes.length)})`);
    })
    .catch((err) => {
      setPill(ui.statusWasm, "error", "Failed");
      logLine(`init: ERROR loading descent64-patcher.wasm: ${err.message}`);
    });

  const baseTask = fetchBinary("descent64-base.z64")
    .then((bytes) => {
      state.baseRom = bytes;
      setPill(ui.statusBase, "ready", formatBytes(bytes.length));
      logLine(`init: loaded descent64-base.z64 (${formatBytes(bytes.length)})`);
    })
    .catch((err) => {
      setPill(ui.statusBase, "error", "Failed");
      logLine(`init: ERROR loading descent64-base.z64: ${err.message}`);
    });

  const gmbkTask = fetchBinary("gm_bank.bin")
    .then((bytes) => {
      state.gmbk = bytes;
      setPill(ui.statusGmbk, "ready", formatBytes(bytes.length));
      logLine(`init: loaded gm_bank.bin (${formatBytes(bytes.length)})`);
    })
    .catch((err) => {
      setPill(ui.statusGmbk, "warn", "Fallback Synth");
      logLine(`init: gm_bank.bin unavailable (${err.message}); using built-in procedural GM bank`);
    });

  await Promise.all([wasmTask, baseTask, gmbkTask]);
  updateControls();
}

function wireEvents() {
  ui.dropzone.addEventListener("click", () => ui.fileInput.click());
  ui.dropzone.addEventListener("keydown", (e) => {
    if (e.key === "Enter" || e.key === " ") {
      e.preventDefault();
      ui.fileInput.click();
    }
  });

  ui.fileInput.addEventListener("change", () => {
    handleFiles(ui.fileInput.files);
    ui.fileInput.value = "";
  });

  ui.dropzone.addEventListener("dragover", (e) => {
    e.preventDefault();
    ui.dropzone.classList.add("dragover");
  });

  ui.dropzone.addEventListener("dragleave", () => {
    ui.dropzone.classList.remove("dragover");
  });

  ui.dropzone.addEventListener("drop", (e) => {
    e.preventDefault();
    ui.dropzone.classList.remove("dragover");
    handleFiles(e.dataTransfer.files);
  });

  ui.btnPatch.addEventListener("click", runPatch);

  ui.btnDownload.addEventListener("click", () => {
    if (state.patchedRom) {
      triggerDownload(state.patchedRom, state.patchedName || "descent64.z64");
    }
  });

  ui.btnClear.addEventListener("click", () => {
    if (state.busy) return;
    state.mode = "none";
    state.hog = null;
    state.hogName = "";
    state.pig = null;
    state.pigName = "";
    state.d2Files.clear();
    state.patchedRom = null;
    state.patchedName = "";
    revokePatchedUrl();
    ui.resultBox.classList.remove("visible", "ok", "err");
    updateControls();
    logLine("ui: cleared loaded game files.");
  });

  ui.btnClearLog.addEventListener("click", () => {
    ui.logBox.textContent = "";
  });

  ui.btnCopyHash.addEventListener("click", async () => {
    const hash = ui.resultSha256.textContent;
    if (!hash || hash === "-") return;
    try {
      await navigator.clipboard.writeText(hash);
      ui.btnCopyHash.textContent = "Copied";
      setTimeout(() => {
        ui.btnCopyHash.textContent = "Copy";
      }, 1500);
    } catch {
      logLine("ui: clipboard copy unavailable in this browser context.");
    }
  });
}

wireEvents();
updateControls();
initAssets();
