import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const directory = process.env.AGENT_TS_MODULE_DIR;
assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');
const bindings = await import(pathToFileURL(path.join(directory, 'AgentTsFixture.mjs')).href);
const api = bindings.TsFixture ?? bindings;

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
