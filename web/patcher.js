/* SPDX-License-Identifier: MIT */
// patcher.js — Zero-backend client-side WebAssembly N64 ROM patcher for Descent 64.
// Author: daevangelion

const state = {
  wasmInstance: null,
  wasmMemory: null,
  baseRom: null,
  gmbk: null,
  hog: null,
  hogName: "",
  pig: null,
  pigName: "",
  patchedRom: null,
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
  slotHog: $("slot-hog"),
  slotHogVal: $("slot-hog-val"),
  slotPig: $("slot-pig"),
  slotPigVal: $("slot-pig-val"),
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

function updateControls() {
  const readyAssets = Boolean(state.wasmInstance && state.baseRom);
  const readyInputs = Boolean(state.hog && state.pig);
  ui.btnPatch.disabled = state.busy || !readyAssets || !readyInputs;
  ui.btnDownload.disabled = state.busy || !state.patchedRom;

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
      `Browser lacks DecompressionStream('${format}'); please extract DESCENT.HOG and DESCENT.PIG manually.`,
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
  const found = { hog: null, hogName: "", pig: null, pigName: "" };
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
      if (bn === "descent.hog" && !found.hog) {
        found.hog = tarBytes.slice(dataStart, dataEnd);
        found.hogName = fullName;
      } else if (bn === "descent.pig" && !found.pig) {
        found.pig = tarBytes.slice(dataStart, dataEnd);
        found.pigName = fullName;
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
  const found = { hog: null, hogName: "", pig: null, pigName: "" };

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
    if (bn !== "descent.hog" && bn !== "descent.pig") continue;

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

    if (bn === "descent.hog" && !found.hog) {
      found.hog = data;
      found.hogName = name;
    } else if (bn === "descent.pig" && !found.pig) {
      found.pig = data;
      found.pigName = name;
    }
  }
  return found;
}

/* ============================================================================
 * File Ingestion
 * ============================================================================ */

async function handleFiles(fileList) {
  if (!fileList || fileList.length === 0 || state.busy) return;

  for (const file of fileList) {
    const lower = file.name.toLowerCase();
    try {
      const buf = new Uint8Array(await file.arrayBuffer());

      if (lower.endsWith(".hog")) {
        state.hog = buf;
        state.hogName = file.name;
        logLine(`ui: loaded ${file.name} (${formatBytes(buf.length)})`);
      } else if (lower.endsWith(".pig")) {
        state.pig = buf;
        state.pigName = file.name;
        logLine(`ui: loaded ${file.name} (${formatBytes(buf.length)})`);
      } else if (
        lower.endsWith(".zip") ||
        (buf.length >= 4 && buf[0] === 0x50 && buf[1] === 0x4b && buf[2] === 0x03 && buf[3] === 0x04)
      ) {
        logLine(`ui: unpacking ZIP archive ${file.name} (${formatBytes(buf.length)})...`);
        const res = await extractFromZip(buf);
        if (res.hog) {
          state.hog = res.hog;
          state.hogName = res.hogName;
          logLine(`ui: extracted ${res.hogName} (${formatBytes(res.hog.length)})`);
        }
        if (res.pig) {
          state.pig = res.pig;
          state.pigName = res.pigName;
          logLine(`ui: extracted ${res.pigName} (${formatBytes(res.pig.length)})`);
        }
        if (!res.hog && !res.pig) {
          logLine(`ui: no DESCENT.HOG or DESCENT.PIG found in ${file.name}`);
        }
      } else if (
        lower.endsWith(".tar.gz") ||
        lower.endsWith(".tgz") ||
        lower.endsWith(".gz") ||
        (buf.length >= 2 && buf[0] === 0x1f && buf[1] === 0x8b)
      ) {
        logLine(`ui: decompressing gzip/tar archive ${file.name} (${formatBytes(buf.length)})...`);
        const tarBytes = await streamDecompress(buf, "gzip");
        const res = extractFromTar(tarBytes);
        if (res.hog) {
          state.hog = res.hog;
          state.hogName = res.hogName;
          logLine(`ui: extracted ${res.hogName} (${formatBytes(res.hog.length)})`);
        }
        if (res.pig) {
          state.pig = res.pig;
          state.pigName = res.pigName;
          logLine(`ui: extracted ${res.pigName} (${formatBytes(res.pig.length)})`);
        }
        if (!res.hog && !res.pig) {
          logLine(`ui: no DESCENT.HOG or DESCENT.PIG found in ${file.name}`);
        }
      } else if (lower.endsWith(".tar")) {
        logLine(`ui: reading TAR archive ${file.name} (${formatBytes(buf.length)})...`);
        const res = extractFromTar(buf);
        if (res.hog) {
          state.hog = res.hog;
          state.hogName = res.hogName;
          logLine(`ui: extracted ${res.hogName} (${formatBytes(res.hog.length)})`);
        }
        if (res.pig) {
          state.pig = res.pig;
          state.pigName = res.pigName;
          logLine(`ui: extracted ${res.pigName} (${formatBytes(res.pig.length)})`);
        }
        if (!res.hog && !res.pig) {
          logLine(`ui: no DESCENT.HOG or DESCENT.PIG found in ${file.name}`);
        }
      } else {
        logLine(`ui: ignored unsupported file "${file.name}" (expected .hog, .pig, .zip, or .tar.gz)`);
      }
    } catch (err) {
      logLine(`ui: ERROR reading ${file.name}: ${err.message}`);
    }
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

async function runPatch() {
  if (!state.wasmInstance || !state.baseRom || !state.hog || !state.pig || state.busy) return;

  state.busy = true;
  state.patchedRom = null;
  revokePatchedUrl();
  updateControls();

  ui.resultBox.classList.remove("ok", "err");
  ui.resultBox.classList.add("visible");
  ui.resultBadge.className = "badge";
  ui.resultBadge.textContent = "Cooking & Patching...";
  ui.resultTime.textContent = "";
  ui.resultKpis.style.display = "none";
  ui.hashRow.style.display = "none";

  // Allow browser to paint busy state before synchronous WASM cooking
  await new Promise((r) => setTimeout(r, 24));

  try {
    const { memory, wasm_alloc, wasm_reset, wasm_patch_rom } = state.wasmInstance.exports;
    wasm_reset();

    const allocCopy = (arr) => {
      if (!arr || arr.length === 0) return 0;
      const ptr = wasm_alloc(arr.length) >>> 0;
      if (!ptr) throw new Error(`WASM out of memory allocating ${arr.length} bytes`);
      new Uint8Array(memory.buffer, ptr, arr.length).set(arr);
      return ptr;
    };

    const basePtr = allocCopy(state.baseRom);
    const hogPtr = allocCopy(state.hog);
    const pigPtr = allocCopy(state.pig);
    const gmbkPtr = allocCopy(state.gmbk);
    const metaPtr = wasm_alloc(16) >>> 0;
    if (!metaPtr) throw new Error("WASM out of memory allocating output metadata");

    const t0 = performance.now();
    const rc = wasm_patch_rom(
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
    const elapsedMs = performance.now() - t0;

    if (rc !== 0) {
      wasm_reset();
      throw new Error(`wasm_patch_rom failed with code ${rc}`);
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

    state.patchedRom = patched;
    const hash = await sha256Hex(patched);

    let badgeText = "Synth Demo";
    let shortEdition = "Synth";
    if (outEdition === 2) {
      badgeText = "Descent 1 Registered";
      shortEdition = "Registered";
    } else if (outEdition === 1) {
      badgeText = `Descent 1 Shareware \u2014 ${outLevels} Levels`;
      shortEdition = "Shareware";
    }

    ui.resultBox.classList.add("ok");
    ui.resultBadge.className = "badge ok";
    ui.resultBadge.textContent = badgeText;
    ui.resultTime.textContent = `Patched in ${(elapsedMs / 1000).toFixed(2)}s`;
    ui.kpiLevels.textContent = String(outLevels);
    ui.kpiSize.textContent = formatBytes(outLen);
    ui.kpiEdition.textContent = shortEdition;
    ui.resultSha256.textContent = hash;
    ui.resultKpis.style.display = "grid";
    ui.hashRow.style.display = "flex";

    logLine(`ui: SHA-256 ${hash}`);
    logLine(`ui: starting download of descent64.z64 (${formatBytes(outLen)})`);
    triggerDownload(patched, "descent64.z64");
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
    if (state.patchedRom) triggerDownload(state.patchedRom, "descent64.z64");
  });

  ui.btnClear.addEventListener("click", () => {
    if (state.busy) return;
    state.hog = null;
    state.hogName = "";
    state.pig = null;
    state.pigName = "";
    state.patchedRom = null;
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
