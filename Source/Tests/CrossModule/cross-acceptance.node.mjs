import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { createRequire } from 'node:module';
import { pathToFileURL } from 'node:url';

const directory = process.env.AGENT_TS_MODULE_DIR;
assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');

const coreModule = await import(pathToFileURL(path.join(directory, 'AgentCoreModule.mjs')).href);
const appModule = await import(pathToFileURL(path.join(directory, 'AgentAppModule.mjs')).href);
const combined = createRequire(import.meta.url)(path.join(directory, 'AgentCombinedModule.node'));
const { run } = await import('./cross-acceptance.mjs');

for (const [label, core, app] of [
    ['independent addons', coreModule.AgentCore, appModule.AgentApp],
    ['unified registry', combined.AgentCore, combined.AgentApp],
]) {
    test(`cross-module acceptance suite passes on the Node backend (${label})`, async () => {
        const results = await run(core, app);
        assert.ok(results.length > 0, 'the cross-module suite must run at least one case');
        for (const result of results) {
            if (!result.ok)
                assert.fail(`${result.name}: ${result.error}`);
        }
    });
}
