// Release 构建后运行：taskset -c 13 node --expose-gc Source/Tests/TypeScript/benchmark.mjs <ts目录>
import assert from 'node:assert/strict';
import { join } from 'node:path';
import { pathToFileURL } from 'node:url';

const moduleDirectory = process.argv[2] ?? process.env.AGENT_TS_MODULE_DIR;
assert.ok(moduleDirectory, 'pass the ts directory or set AGENT_TS_MODULE_DIR');
const { TsFixture: bindings } = await import(pathToFileURL(join(moduleDirectory, 'AgentTsFixture.mjs')));
const counter = new bindings.Counter(1);
const nativeTask = new bindings.Task(2);
class PlainTask extends bindings.Task {}
class ScriptTask extends bindings.Task {
    Compute(input) { return input * 2 + 2; }
}
const plainTask = new PlainTask(2);
const scriptTask = new ScriptTask(2);
const small = Array.from({ length: 16 }, (_, index) => index);
const large = Array.from({ length: 256 }, (_, index) => index);
const map = new Map(small.map(index => [`key-${index}`, index]));
let sum = 0;

const cases = [
    ['scalar', 300_000, i => bindings.sum(i & 255, 3)],
    ['method', 300_000, () => counter.add(1)],
    ['property', 300_000, () => counter.value],
    ['constructDispose', 50_000, i => { const task = new bindings.Task(i & 63); task.dispose(); return i & 63; }],
    ['callNative', 300_000, i => nativeTask.Execute(i & 63)],
    ['callProxyFallback', 200_000, i => plainTask.Execute(i & 63)],
    ['callProxyOverride', 200_000, i => scriptTask.Execute(i & 63)],
    ['vector16', 40_000, i => bindings.DoubleAll(small)[i & 15]],
    ['vector256', 3_000, i => bindings.DoubleAll(large)[i & 255]],
    ['map16', 20_000, () => bindings.MapEcho(map).get('key-15')],
];
assert.equal(bindings.sum(2, 3), 5);
assert.equal(counter.add(0), 1);
assert.equal(counter.value, 1);
assert.equal(nativeTask.Execute(3), 108);
assert.equal(plainTask.Execute(3), 108);
assert.equal(scriptTask.Execute(3), 108);
assert.equal(bindings.DoubleAll(large)[255], 510);
assert.equal(bindings.MapEcho(map).get('key-15'), 15);

function run(operation, count) {
    const start = process.hrtime.bigint();
    for (let index = 0; index < count; ++index) {
        sum = (sum + operation(index)) | 0;
    }
    return Number(process.hrtime.bigint() - start) / count;
}

const results = {};
for (const [name, count, operation] of cases) {
    run(operation, count);
    const samples = [];
    for (let sample = 0; sample < 7; ++sample) {
        global.gc();
        samples.push(run(operation, count));
    }
    const sorted = [...samples].sort((left, right) => left - right);
    results[name] = { count, medianNs: sorted[3], lowNs: sorted[1], highNs: sorted[5], samples };
}
console.log(JSON.stringify({ node: process.version, arch: process.arch, moduleDirectory, checksum: sum, results }, null, 2));
for (const object of [counter, nativeTask, plainTask, scriptTask]) object.dispose();
