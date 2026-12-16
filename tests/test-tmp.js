// test-tmp.js — a node gate's temporary directory, removed whole when the
// gate ends: passed, failed, or thrown (src/test_tmp.h's twin). The removal
// runs on the process's "exit" event; a `finally` around process.exit() never
// runs, which is how ohf-js left its stream in /tmp on every run.
// SKIM_TEST_KEEP=1 keeps it and says where. A symlink inside is removed, not
// followed (fs.rmSync).
"use strict";
const fs = require("fs"), os = require("os"), path = require("path");

exports.tmpdir = (prefix) => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), prefix));
  process.on("exit", () => {
    const k = process.env.SKIM_TEST_KEEP;
    if (k && k !== "0") {
      if (fs.existsSync(dir)) console.error(`SKIM_TEST_KEEP: kept ${dir}`);
    } else {
      fs.rmSync(dir, { recursive: true, force: true });
    }
  });
  return dir;
};
