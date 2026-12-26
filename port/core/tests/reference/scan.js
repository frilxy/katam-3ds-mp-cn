// Runs our side of a scene on katam-scan.wasm, the core with a hook on every load and store, and reports each
// place that touches memory the console does not have, or writes to read-only memory. See ../memory.js.
//   SCAN=1 node scenes.js <scene> [seed] [frames]
'use strict';
const fs = require('fs'), path = require('path');
const { OUT } = require('../core.js');
const TOP = [0, 0, 0x02040000, 0x03008000, 0x04001000, 0x05001000, 0x06018000, 0x07001000, 0x09000000, 0x09020000];
const NO_LEVEL = [0x0203B590, 0x0203BBF8]; // stands in for gCurLevelInfo[0xFF]: always zero
const hits = new Map();
let on = false, seen = 0;
function check(id, bytes, offset, ptr, write) {
    if (on) seen++;
    const a = (ptr >>> 0) + offset, r = a >>> 24;
    if (!on || a >= 0x0A000000 || r > 1 && a + bytes <= TOP[r] && !(write && (r === 8 || a >= NO_LEVEL[0] && a < NO_LEVEL[1]))) return;
    const h = hits.get(id);
    if (h) { h.n++; return; }
    const from = [...new Error().stack.matchAll(/at (?:\S+\.)?(\w+) \(wasm/g)].map((m) => m[1]);
    hits.set(id, { n: 1, first: exports.frame, text: (write ? 'write' : 'read') + ' of ' + bytes + ' at 0x' + a.toString(16) + ' in ' + from.slice(0, 5).join(' < ') });
}
const hooks = {
    load_ptr: (id, bytes, offset, ptr) => { check(id, bytes, offset, ptr, false); return ptr; },
    store_ptr: (id, bytes, offset, ptr) => { check(id, bytes, offset, ptr, true); return ptr; },
};
exports.options = () => {
    Error.stackTraceLimit = 20;
    const wasm = new WebAssembly.Module(fs.readFileSync(path.join(OUT, 'katam-scan.wasm')));
    return { instantiateWasm: (imports, done) => {
        for (const { module, name } of WebAssembly.Module.imports(wasm)) {
            if (hooks[name]) imports[module][name] = hooks[name];
            else if (imports[module][name] === undefined) imports[module][name] = (id, v) => v;
        }
        WebAssembly.instantiate(wasm, imports).then((i) => done(i));
        return {};
    } };
};
// Only while the game runs: what the test itself reads does not count, it does not pass the hooks anyway.
exports.watch = (v) => { on = v; };
exports.report = () => { for (const h of hits.values()) console.log('memory:', h.text, 'x' + h.n, 'from frame', h.first); console.log('memory accesses checked:', seen); return hits.size; };
exports.count = () => hits.size;
