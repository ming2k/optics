import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";

const module = await WebAssembly.compile(await readFile(process.argv[2]));
assert.deepEqual(WebAssembly.Module.imports(module), []);
const { exports } = await WebAssembly.instantiate(module);
exports._initialize();
for (let i = 0; i < 2; i++) {
    const line = exports.test_cpu();
    assert.equal(line, 0, `test_cpu.c:${line}`);
}
