#!/usr/bin/env node
// SPDX-License-Identifier: MIT
// test_wasm.mjs — End-to-end Node.js test harness for Descent 64 WASM ROM patcher.
// Author: daevangelion

import fs from "node:fs";
import path from "node:path";
import crypto from "node:crypto";
import { fileURLToPath } from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const REPO_ROOT = path.resolve(__dirname, "..", "..");

function parseArgs(argv) {
  const opts = {
    wasm: path.join(REPO_ROOT, "web", "descent64-patcher.wasm"),
    base: path.join(REPO_ROOT, "web", "descent64-base.z64"),
    gmbk: path.join(REPO_ROOT, "web", "gm_bank.bin"),
    hog: null,
    pig: null,
    out: null,
    quiet: false,
  };
  for (let i = 2; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--wasm" && i + 1 < argv.length) opts.wasm = argv[++i];
    else if (a === "--base" && i + 1 < argv.length) opts.base = argv[++i];
    else if (a === "--gmbk" && i + 1 < argv.length) opts.gmbk = argv[++i];
    else if (a === "--no-gmbk") opts.gmbk = null;
    else if (a === "--hog" && i + 1 < argv.length) opts.hog = argv[++i];
    else if (a === "--pig" && i + 1 < argv.length) opts.pig = argv[++i];
    else if (a === "--out" && i + 1 < argv.length) opts.out = argv[++i];
    else if (a === "--quiet") opts.quiet = true;
    else {
      console.error(`Unknown argument: ${a}`);
      process.exit(2);
    }
  }
  return opts;
}

function editionName(code) {
  if (code === 2) return "Descent 1 Registered";
  if (code === 1) return "Descent 1 Shareware";
  return "Synth Demo";
}

async function main() {
  const opts = parseArgs(process.argv);
  const wasmBytes = fs.readFileSync(opts.wasm);
  const baseBytes = fs.readFileSync(opts.base);
  const hogBytes = opts.hog ? fs.readFileSync(opts.hog) : new Uint8Array(0);
  const pigBytes = opts.pig ? fs.readFileSync(opts.pig) : new Uint8Array(0);
  const gmbkBytes =
    opts.gmbk && fs.existsSync(opts.gmbk)
      ? fs.readFileSync(opts.gmbk)
      : new Uint8Array(0);

  let wasmMemory = null;
  const decoder = new TextDecoder("utf-8");

  const { instance } = await WebAssembly.instantiate(wasmBytes, {
    env: {
      wasm_log(ptr, len) {
        if (!wasmMemory || len === 0) return;
        const msg = decoder.decode(new Uint8Array(wasmMemory.buffer, ptr, len));
        if (!opts.quiet) process.stdout.write(msg);
      },
      wasm_abort(code) {
        throw new Error(`WASM aborted with code ${code}`);
      },
    },
  });

  const { memory, wasm_alloc, wasm_reset, wasm_patch_rom } = instance.exports;
  wasmMemory = memory;

  const allocAndCopy = (bytes) => {
    if (!bytes || bytes.length === 0) return 0;
    const ptr = wasm_alloc(bytes.length) >>> 0;
    if (!ptr) throw new Error(`wasm_alloc(${bytes.length}) returned NULL`);
    new Uint8Array(memory.buffer, ptr, bytes.length).set(bytes);
    return ptr;
  };

  wasm_reset();

  const basePtr = allocAndCopy(baseBytes);
  const hogPtr = allocAndCopy(hogBytes);
  const pigPtr = allocAndCopy(pigBytes);
  const gmbkPtr = allocAndCopy(gmbkBytes);
  const metaPtr = wasm_alloc(16) >>> 0;
  if (!metaPtr) throw new Error("wasm_alloc(16) failed");

  const t0 = performance.now();
  const rc = wasm_patch_rom(
    basePtr,
    baseBytes.length >>> 0,
    hogPtr,
    hogBytes.length >>> 0,
    pigPtr,
    pigBytes.length >>> 0,
    gmbkPtr,
    gmbkBytes.length >>> 0,
    metaPtr,
    metaPtr + 4,
    metaPtr + 8,
    metaPtr + 12,
  );
  const elapsedMs = performance.now() - t0;

  if (rc !== 0) {
    console.error(`FAIL: wasm_patch_rom returned ${rc}`);
    process.exit(1);
  }

  const dv = new DataView(memory.buffer);
  const outPtr = dv.getUint32(metaPtr + 0, true);
  const outLen = dv.getUint32(metaPtr + 4, true);
  const outEdition = dv.getUint32(metaPtr + 8, true);
  const outLevels = dv.getUint32(metaPtr + 12, true);

  if (!outPtr || !outLen) {
    console.error(`FAIL: invalid output buffer (ptr=${outPtr}, len=${outLen})`);
    process.exit(1);
  }

  const patched = new Uint8Array(memory.buffer, outPtr, outLen).slice();
  const sha256 = crypto.createHash("sha256").update(patched).digest("hex");

  console.log(
    `WASM PATCH PASS: edition="${editionName(outEdition)}" (${outEdition}), levels=${outLevels}, ` +
      `size=${outLen} bytes (${(outLen / 1048576).toFixed(2)} MiB), ` +
      `time=${elapsedMs.toFixed(1)} ms, sha256=${sha256}`,
  );

  if (opts.out) {
    fs.mkdirSync(path.dirname(path.resolve(opts.out)), { recursive: true });
    fs.writeFileSync(opts.out, patched);
    console.log(`Wrote patched ROM: ${opts.out}`);
  }

  // Verify reset works cleanly after patching
  wasm_reset();
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
