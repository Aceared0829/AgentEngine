import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const directory = process.env.AGENT_TS_MODULE_DIR;
assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');
const bindings = await import(pathToFileURL(path.join(directory, 'AgentTsFixture.mjs')).href);
const api = bindings.TsFixture ?? bindings;
const { run } = await import('./shared-acceptance.mjs');

test('shared acceptance suite passes on the Node backend', async () => {
    const results = await run(api, bindings);
    assert.ok(results.length > 0, 'the shared suite must run at least one case');
    for (const result of results) {
        if (!result.ok)
            assert.fail(`${result.name}: ${result.error}`);
    }
});
