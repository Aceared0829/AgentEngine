import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const directory = process.env.AGENT_TS_MODULE_DIR;
assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');
const bindings = await import(pathToFileURL(path.join(directory, 'AgentTsFixture.mjs')).href);
const api = bindings.TsFixture ?? bindings;

test('GC collecting module exports keeps live bindings and prototypes intact', async () => {
    assert.equal(typeof global.gc, 'function', 'run node with --expose-gc');
    const addonPath = path.join(directory, 'AgentTsFixture.node');
    const mod = { exports: {} };
    process.dlopen(mod, addonPath);
    const { BorrowedCounter, Counter, EventSource } = mod.exports.TsFixture;
    const source = new EventSource();
    const received = [];
    const handle = source.onPing.add(value => received.push(value));
    let exportsCollected = false;
    const registry = new FinalizationRegistry(() => {
        exportsCollected = true;
    });
    registry.register(mod.exports, 'module-exports');
    mod.exports = null;
    for (let attempt = 0; attempt < 50 && !exportsCollected; ++attempt) {
        global.gc();
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(exportsCollected, true, 'module exports object should be collectible');
    const borrowed = BorrowedCounter();
    assert.equal(borrowed instanceof Counter, true, 'live binding must preserve Counter prototype');
    source.firePing(77);
    assert.deepEqual(received, [77], 'live EventSource must still invoke bound listeners');
    handle.dispose();
    source.dispose();
});

test('GC finalizes a TypeScript subclass proxy', async () => {
    assert.equal(typeof global.gc, 'function', 'run node with --expose-gc');
    const before = api.TaskDestroyedCount();
    class GcTask extends api.Task {
        constructor() {
            super(1);
        }
        Compute() {
            return 1;
        }
    }
    let task = new GcTask();
    task = null;
    for (let attempt = 0; attempt < 50 && api.TaskDestroyedCount() === before; ++attempt) {
        global.gc();
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.ok(api.TaskDestroyedCount() > before, 'GC should destroy the native proxy');
});

test('delegate removal releases the JavaScript callback', async () => {
    assert.equal(typeof global.gc, 'function', 'run node with --expose-gc');
    const source = new api.EventSource();
    let collected = false;
    const registry = new FinalizationRegistry(() => {
        collected = true;
    });
    let listener = () => {};
    registry.register(listener, 'listener');
    const handle = source.onPing.add(listener);
    listener = null;
    for (let attempt = 0; attempt < 20; ++attempt) {
        global.gc();
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(collected, false, 'bound callback must stay alive');
    handle.dispose();
    for (let attempt = 0; attempt < 50 && !collected; ++attempt) {
        global.gc();
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(collected, true, 'removed callback should be collectible');
    source.dispose();
});

test('worker-thread unbind releases the JavaScript callback', async () => {
    assert.equal(typeof global.gc, 'function', 'run node with --expose-gc');
    const source = new api.EventSource();
    let collected = false;
    const registry = new FinalizationRegistry(() => {
        collected = true;
    });
    let listener = value => value + 1;
    registry.register(listener, 'worker-listener');
    source.transform.bind(listener);
    listener = null;
    for (let attempt = 0; attempt < 20; ++attempt) {
        global.gc();
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(collected, false, 'bound callback must stay alive');
    source.unbindTransformOnWorker();
    for (let attempt = 0; attempt < 50 && !collected; ++attempt) {
        global.gc();
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(collected, true, 'worker-unbound callback should be collectible');
    source.dispose();
});
