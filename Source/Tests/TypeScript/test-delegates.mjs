import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL } from 'node:url';

const directory = process.env.AGENT_TS_MODULE_DIR;
assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');
const bindings = await import(pathToFileURL(path.join(directory, 'AgentTsFixture.mjs')).href);
const api = bindings.TsFixture ?? bindings;

test('event subscription receives C++ broadcasts and handles are disposable', () => {
    const source = new api.EventSource();
    const values = [];
    const handle = source.onPing.add(value => values.push(value));
    assert.equal(handle instanceof bindings.DelegateHandle, true);
    assert.equal(source.onPing instanceof bindings.EventDelegate, true);
    assert.equal(handle.isValid, true);
    assert.equal(source.onPing.isBound, true);
    assert.equal(typeof source.onPing.broadcast, 'undefined');

    source.firePing(4);
    assert.deepEqual(values, [4]);
    assert.equal(source.onPing.remove(handle), true);
    assert.equal(handle.isValid, false);
    assert.equal(source.onPing.remove(handle), false);
    source.firePing(5);
    assert.deepEqual(values, [4]);
    source.dispose();
});

test('multicast delegate broadcasts from TypeScript', () => {
    const source = new api.EventSource();
    const values = [];
    const handle = source.onNotify.add((left, right) => values.push(left + right));
    assert.equal(source.onNotify instanceof bindings.MulticastDelegate, true);
    source.onNotify.broadcast(2, 3);
    assert.deepEqual(values, [5]);
    handle.dispose();
    assert.equal(source.onNotify.isBound, false);
    source.dispose();
});

test('single-cast delegate binds, executes and unbinds', () => {
    const source = new api.EventSource();
    const filter = source.transform;
    assert.equal(filter instanceof bindings.Delegate, true);
    assert.equal(filter.isBound, false);
    assert.equal(filter.executeIfBound(3), undefined);
    filter.bind(value => value * 2);
    assert.equal(filter.isBound, true);
    assert.equal(filter.execute(3), 6);
    assert.equal(filter.executeIfBound(3), 6);
    filter.unbind();
    assert.equal(filter.isBound, false);
    assert.throws(() => filter.execute(3), error => error.code === 'INVALID_VALUE');
    source.transform.bind(value => value + 1);
    assert.equal(source.runTransform(4), 5);
    source.dispose();
});

test('TypeScript function literals and delegate wrappers cross into C++', () => {
    assert.equal(api.invokeTransform(value => value * 3, 4), 12);
    const source = new api.EventSource();
    source.transform.bind(value => value + 10);
    assert.equal(api.invokeTransform(source.transform, 4), 14);
    assert.equal(source.transform.isBound, true);
    assert.equal(source.runTransform(4), 14);
    source.dispose();
});

test('property-level TSEvent restricts broadcast on a shared multicast delegate type', () => {
    const source = new api.EventSource();
    const values = [];
    assert.equal(source.onNotify instanceof bindings.MulticastDelegate, true);
    assert.equal(source.onNotifyEvent instanceof bindings.EventDelegate, true);
    assert.equal(typeof source.onNotifyEvent.broadcast, 'undefined');
    const handle = source.onNotifyEvent.add((left, right) => values.push(left + right));
    source.fireNotifyEvent(5);
    assert.deepEqual(values, [12]);
    assert.throws(() => bindings.MulticastDelegate.prototype.broadcast.call(source.onNotifyEvent, 1, 2),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => bindings.MulticastDelegate.prototype.clear.call(source.onNotifyEvent),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => bindings.MulticastDelegate.prototype.clear.call(source.onPing),
        error => error.code === 'INVALID_VALUE');
    source.fireNotifyEvent(6);
    assert.deepEqual(values, [12, 14]);
    assert.equal(handle.isValid, true);
    handle.dispose();
    source.dispose();
});

test('wrong native wrapper types fail with INVALID_VALUE', () => {
    const counter = new api.Counter(3);
    const source = new api.EventSource();
    const handle = source.onPing.add(() => {});
    assert.throws(() => bindings.Delegate.prototype.bind.call(counter, () => 1),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => bindings.Delegate.prototype.execute.call(handle),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => bindings.DelegateHandle.prototype.dispose.call(counter),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => source.onPing.remove(counter),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => api.invokeTransform(counter, 4),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => api.Counter.prototype.Read.call(source.onPing),
        error => error.code === 'INVALID_VALUE');
    assert.throws(() => api.Counter.prototype.dispose.call(handle),
        error => error.code === 'INVALID_VALUE');
    handle.dispose();
    source.dispose();
    counter.dispose();
});

test('multicast listener exceptions are isolated and pending exceptions cleared', () => {
    const source = new api.EventSource();
    const values = [];
    const throwing = source.onPing.add(() => {
        throw new Error('listener failure');
    });
    const receiving = source.onPing.add(value => values.push(value));
    assert.doesNotThrow(() => source.firePing(6));
    assert.deepEqual(values, [6]);
    throwing.dispose();
    receiving.dispose();
    source.dispose();
});

test('clear invalidates handles and remove/dispose are idempotent', () => {
    const source = new api.EventSource();
    const handle = source.onNotify.add(() => {});
    source.onNotify.clear();
    assert.equal(handle.isValid, false);
    assert.equal(source.onNotify.isBound, false);
    assert.equal(source.onNotify.remove(handle), false);
    handle.dispose();
    handle[Symbol.dispose]();
    source.dispose();
});

test('host destruction invalidates residual handles and wrappers safely', () => {
    const source = new api.EventSource();
    const event = source.onPing;
    const handle = event.add(() => {});
    assert.equal(handle.isValid, true);
    source.dispose();
    assert.equal(handle.isValid, false);
    assert.equal(event.isBound, false);
    assert.doesNotThrow(() => handle.dispose());
    assert.doesNotThrow(() => handle.dispose());
    assert.throws(() => event.add(() => {}), error => error.code === 'DISPOSED_OBJECT');
});
