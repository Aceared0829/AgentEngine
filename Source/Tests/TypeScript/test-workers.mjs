import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL, fileURLToPath } from 'node:url';
import { Worker, isMainThread, parentPort, workerData } from 'node:worker_threads';

if (!isMainThread) {
    const bindings = await import(pathToFileURL(path.join(workerData.directory, 'AgentTsFixture.mjs')).href);
    const api = bindings.TsFixture ?? bindings;
    class JsTask extends api.Task {
        constructor() {
            super(1);
        }
        Compute(input) {
            return input + 10;
        }
    }
    const task = new JsTask();
    if (task.Execute(3) !== 113)
        throw new Error('override did not run in the worker isolate');
    task.dispose();
    let disposed = false;
    try {
        task.Execute(1);
    } catch (error) {
        disposed = error.code === 'DISPOSED_OBJECT';
    }
    if (!disposed)
        throw new Error('disposed access was not rejected');
    parentPort.postMessage('ok');
} else {
    const directory = process.env.AGENT_TS_MODULE_DIR;
    test('workers load, override and dispose independently', async () => {
        assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');
        const workers = Array.from({ length: 4 }, () => new Worker(fileURLToPath(import.meta.url), {
            workerData: { directory },
        }));
        const results = await Promise.all(workers.map(worker => new Promise((resolve, reject) => {
            worker.once('message', resolve);
            worker.once('error', reject);
            worker.once('exit', code => {
                if (code !== 0)
                    reject(new Error(`worker exited ${code}`));
            });
        })));
        assert.deepEqual(results, ['ok', 'ok', 'ok', 'ok']);
    });
}
