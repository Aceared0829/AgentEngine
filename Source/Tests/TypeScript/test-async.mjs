import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const directory = process.env.AGENT_TS_MODULE_DIR;
assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');
const bindings = await import(pathToFileURL(path.join(directory, 'AgentTsFixture.mjs')).href);
const api = bindings.TsFixture ?? bindings;

test('TSAsync free functions resolve and reject', async () => {
    assert.equal(await api.ComputeAsync(3), 6);
    assert.equal(await api.FailAsync(false), 42);
    await assert.rejects(api.FailAsync(true), error => {
        assert.equal(error.code, 'COMMAND_FAILED');
        assert.match(error.message, /async failure/);
        return true;
    });
    await assert.rejects(api.ThrowAsync(), error => {
        assert.equal(error.code, 'INTERNAL_ERROR');
        assert.match(error.message, /async exception/);
        return true;
    });
    assert.equal(await api.VoidAsync(), undefined);
});

test('TSAsync methods resolve and reject synchronously on bad input', async () => {
    const counter = new api.Counter(1);
    assert.equal(await counter.addAsync(4), 5);
    assert.equal(await api.Counter.twiceAsync(3), 6);
    assert.equal(counter.value, 5);
    assert.throws(() => api.ComputeAsync('not-a-number'), error => error.code === 'INVALID_VALUE');
    counter.dispose();
    assert.throws(() => counter.addAsync(1), error => error.code === 'DISPOSED_OBJECT');
});

test('concurrent async work resolves independently', async () => {
    const values = await Promise.all([1, 2, 3, 4, 5].map(value => api.ComputeAsync(value)));
    assert.deepEqual(values, [2, 4, 6, 8, 10]);
});

test('TSAsync retains class handles inside containers across dispose', async () => {
    const first = new api.Counter(10);
    const second = new api.Counter(32);
    const pending = api.SumCountersAsync([first, second]);
    first.dispose();
    second.dispose();
    assert.equal(await pending, 42);
});

test('cross-thread multicast broadcast posts a value snapshot', async () => {
    const source = new api.EventSource();
    const values = [];
    const handle = source.onPing.add(value => values.push(value));
    source.startPingThread(9);
    for (let attempt = 0; attempt < 100 && values.length === 0; ++attempt)
        await new Promise(resolve => setTimeout(resolve, 10));
    assert.deepEqual(values, [9]);
    handle.dispose();
    source.dispose();
});

test('high-frequency cross-thread multicast broadcasts deliver all snapshots in order', async () => {
    const source = new api.EventSource();
    const count = 200;
    const values = [];
    const handle = source.onPing.add(value => values.push(value));
    source.startPingBurst(count);
    for (let attempt = 0; attempt < 200 && values.length < count; ++attempt)
        await new Promise(resolve => setTimeout(resolve, 10));
    assert.equal(values.length, count);
    assert.deepEqual(values, Array.from({ length: count }, (_, index) => index));
    handle.dispose();
    source.dispose();
});

test('TSThreadSafe single-cast delegate uses InvokeSync', async () => {
    const source = new api.EventSource();
    source.transformThreadSafe.bind((value, extra) => value + extra + 100);
    source.startTransformThread(20);
    let result = -1;
    for (let attempt = 0; attempt < 100; ++attempt) {
        result = source.readTransformThreadResult();
        if (result === 121)
            break;
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(result, 121);
    source.dispose();
});

test('TSThreadSafe TSOverride method uses InvokeSync', async () => {
    class ThreadTask extends api.Task {
        constructor() {
            super(1);
        }
        threadValue(input) {
            return input + 1000;
        }
    }
    const task = new ThreadTask();
    api.startTaskThread(task, 5);
    let result = -1;
    for (let attempt = 0; attempt < 100; ++attempt) {
        result = api.readTaskThreadResult();
        if (result === 1005)
            break;
        await new Promise(resolve => setTimeout(resolve, 10));
    }
    assert.equal(result, 1005);
    api.joinTaskThread();
    task.dispose();
});

test('InvokeSync re-entrant timeout unblocks deadlock and protects objects and ActiveGuard', async () => {
    let disposeError = null;
    let counterError = null;
    let asyncArgError = null;
    let asyncReceiverError = null;
    class DeadlockTask extends api.Task {
        constructor() {
            super(1);
        }
        threadWithCounter(counter) {
            try {
                api.SumCountersAsync([counter]);
            } catch (error) {
                asyncArgError = error;
            }
            try {
                counter.addAsync(1);
            } catch (error) {
                asyncReceiverError = error;
            }
            api.joinTaskThread();
            try {
                this.dispose();
            } catch (error) {
                disposeError = error;
            }
            try {
                counter.Read();
            } catch (error) {
                counterError = error;
            }
            return 42;
        }
    }
    const task = new DeadlockTask();
    const start = Date.now();
    api.startTaskCounterThread(task, 7);
    await new Promise(resolve => setTimeout(resolve, 20));
    api.joinTaskThread();
    const elapsed = Date.now() - start;
    assert.ok(elapsed < 7500, `expected 5s timeout to unblock re-entrant deadlock, took ${elapsed}ms`);
    assert.equal(api.readTaskCounterThreadResult(), -999);
    assert.equal(asyncArgError && asyncArgError.code, 'INVALID_VALUE');
    assert.equal(asyncReceiverError && asyncReceiverError.code, 'INVALID_VALUE');
    assert.equal(disposeError && disposeError.code, 'INVALID_VALUE');
    assert.equal(counterError && counterError.code, 'DISPOSED_OBJECT');
    task.dispose();
});

test('InvokeSync timeout does not deadlock against a borrowed receiver getter', async () => {
    let getterCallError = null;
    class GetterTask extends api.Task {
        constructor() {
            super(1);
        }
        threadWithCounter(counter) {
            try {
                counter.AddOptions({
                    get Count() {
                        api.joinTaskThread();
                        return 1;
                    },
                    Mode: 'Fast',
                    Counter: null,
                });
            } catch (error) {
                getterCallError = error;
            }
            return 42;
        }
    }
    const task = new GetterTask();
    const start = Date.now();
    api.startTaskCounterThread(task, 7);
    await new Promise(resolve => setTimeout(resolve, 20));
    api.joinTaskThread();
    const elapsed = Date.now() - start;
    assert.ok(elapsed < 7500, `expected 5s timeout without getter circular wait, took ${elapsed}ms`);
    assert.equal(api.readTaskCounterThreadResult(), -999);
    assert.equal(getterCallError && getterCallError.code, 'DISPOSED_OBJECT');
    task.dispose();
});

test('InvokeSync timeout reports a possible deadlock', async () => {
    const source = new api.EventSource();
    source.transformThreadSafe.bind((value, extra) => value + extra);
    assert.equal(source.startDeadlockTest(7), 1);
    await new Promise(resolve => setTimeout(resolve, 20));
    source.dispose();
});
