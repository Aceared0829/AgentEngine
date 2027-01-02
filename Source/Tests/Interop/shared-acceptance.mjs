// Shared acceptance suite for the Node and QuickJS-NG Interop backends.
// This file must not import Node modules or use timers; both hosts execute it
// directly and pass the generated bindings module into run().

function failure(message) {
    throw new Error(message || 'assertion failed');
}

function assert(condition, message) {
    if (!condition)
        failure(message);
}

function equal(actual, expected, message) {
    if (!Object.is(actual, expected))
        failure((message || 'values differ') + ': expected ' + String(expected) + ', got ' + String(actual));
}

function deepEqual(actual, expected, message) {
    const actualText = JSON.stringify(actual);
    const expectedText = JSON.stringify(expected);
    if (actualText !== expectedText)
        failure((message || 'values differ') + ': expected ' + expectedText + ', got ' + actualText);
}

function throws(call, predicate, message) {
    try {
        call();
    } catch (error) {
        if (predicate && !predicate(error))
            failure((message || 'unexpected error') + ': ' + String(error && error.stack || error));
        return;
    }
    failure(message || 'expected an exception');
}

async function rejects(promise, predicate, message) {
    try {
        await promise;
    } catch (error) {
        if (predicate && !predicate(error))
            failure((message || 'unexpected rejection') + ': ' + String(error && error.stack || error));
        return;
    }
    failure(message || 'expected a rejection');
}

function withTimeout(api, promise, milliseconds, label) {
    return Promise.race([
        promise,
        api.WaitAsync(milliseconds).then(() => {
            throw new Error(label + ' timed out');
        }),
    ]);
}

const tests = [];

function test(name, body) {
    tests.push({ name, body });
}

test('functions, scalars, enums and defaults', (api) => {
    equal(api.sum(4, 5), 9);
    equal(api.SumNine(1, 2, 3, 4, 5, 6, 7, 8, 9), 45);
    equal(api.Constant(), 9);
    equal(api.greet('ab'), 'abab');
    equal(api.greet('x', undefined), 'xx');
    equal(api.greet('x', 3), 'xxx');
    equal(api.Number(1.5), 1.5);
    equal(api.Byte(255), 255);
    equal(api.Wide(42n), 42n);
    equal(typeof api.Wide(42n), 'bigint');
    equal(api.Next(api.Mode.Fast), 'Slow');
    equal(api.NamespaceMode(), 'Fast');
    equal(api.answer, 42);
    throws(() => api.sum(1), error => /argument|parameter|count/i.test(error.message));
    throws(() => api.sum(1.5, 2), error => error.code === 'INVALID_VALUE');
    throws(() => api.greet('fail'), error =>
        error.code === 'COMMAND_FAILED' && /greeting failed/.test(error.message));
    throws(() => api.Byte(256), error => /range|integer/i.test(error.message));
    throws(() => api.Next('Missing'), error => /enum|value|type/i.test(error.message));
});

test('enums, structures, containers, optional and unique ownership', (api) => {
    const input = { Count: 3, Mode: 'Slow', Counter: null };
    const echoed = api.Echo(input);
    equal(echoed.Count, 3);
    equal(echoed.Mode, 'Slow');
    equal(echoed.Counter, null);
    input.Count = 99;
    equal(api.Echo({ Count: 1, Mode: 'Fast', Counter: null }).Count, 1);
    equal(api.OptionHidden({ Count: 1, Mode: 'Fast', Counter: null }), 5);
    throws(() => api.Echo({ Count: 'bad', Mode: 'Fast', Counter: null }), error =>
        error.code === 'INVALID_VALUE' && /Count/.test(error.message));

    deepEqual(api.DoubleAll([1, 2, 3]), [2, 4, 6]);
    deepEqual(api.RepeatNames(['a', 'b'], 2), ['a', 'a', 'b', 'b']);
    deepEqual(api.Triple([1, 2, 3]), [3, 6, 9]);
    deepEqual(api.Nested([[1, 2], [3]]), [[2, 3], [4]]);
    const counted = api.CountWords(new Map([['a', 1], ['b', 2]]));
    deepEqual([...counted.entries()].sort(), [['a', 2], ['b', 3]]);
    deepEqual([...api.MapEcho(new Map([['a', 1]])).entries()], [['a', 1]]);
    deepEqual([...api.Unique(new Set([1, 2, 2, 3]))].sort((left, right) => left - right), [1, 2, 3]);
    deepEqual([...api.SetEcho(new Set([1, 2]))].sort((left, right) => left - right), [1, 2]);
    throws(() => api.DoubleAll([1, 'bad']), error =>
        error.code === 'INVALID_VALUE' && /argument Values: \[1\]/.test(error.message));
    throws(() => api.Nested([[1], ['bad']]), error =>
        error.code === 'INVALID_VALUE' && /argument Input: \[1\]\[0\]/.test(error.message));

    equal(api.MaybeAdd(undefined, 2), undefined);
    equal(api.MaybeAdd(5, 2), 7);
    equal(api.MaybeName(true), 'named');
    equal(api.MaybeName(false), undefined);
    deepEqual(api.MaybeList([1, 2]), [1, 2]);
    equal(api.MaybeList(undefined), undefined);
    equal(api.MaybeCounter(false), undefined);
    equal(api.MaybeCounter(true).Read(), 7);

    const bag = { Numbers: [1, 2], Limit: undefined, Scores: new Map([['a', 1]]) };
    const echoedBag = api.EchoBag(bag);
    deepEqual(echoedBag.Numbers, [1, 2]);
    equal(echoedBag.Limit, undefined);
    deepEqual([...echoedBag.Scores.entries()], [['a', 1]]);

    const before = api.DestroyedCount();
    const made = api.MakeCounter(4);
    equal(made.value, 4);
    equal(api.DestroyedCount(), before);
    made.dispose();
    equal(api.DestroyedCount(), before + 1);
    equal(api.MakeNullCounter(), null);
    throws(() => api.TryCounter(-1), error => error.code === 'COMMAND_FAILED');
    const tried = api.TryCounter(5);
    equal(tried.value, 5);
    tried.dispose();
});

test('class handles, properties, static members and disposal', (api, module) => {
    const counter = new api.Counter(3);
    equal(counter.value, 3);
    equal(new api.Counter(undefined).value, 0);
    equal(new api.Counter(3.5).value, 1003);
    equal(counter.add(4), 7);
    equal(counter.Read(), 7);
    equal(counter.Bump(), 9);
    equal(counter.history.length, 0);
    counter.history = [1, 2];
    deepEqual(counter.history, [1, 2]);
    equal(counter.cap, undefined);
    counter.cap = 4;
    equal(counter.cap, 4);
    counter.cap = undefined;
    equal(counter.cap, undefined);

    const borrowed = api.BorrowedCounter();
    const readonly = api.ReadOnlyCounter();
    equal(borrowed.Read(), 7);
    equal(readonly.Read(), 7);
    equal(api.addressRef(borrowed), api.addressPtr(borrowed));
    equal(api.SameCounter(borrowed, api.BorrowedCounter()), true);
    equal(api.SameCounter(counter, borrowed), false);
    throws(() => readonly.add(1), error => /readonly|read.only|const/i.test(error.message));

    equal(api.Counter.Twice(6), 12);
    equal(api.Counter.total, 0);
    const target = new api.Counter(10);
    equal(counter.AddTo(target, 5), 15);
    equal(target.Read(), 15);
    target.dispose();
    assert(typeof counter.dispose === 'function', 'dispose must be a function');
    assert(typeof counter[Symbol.dispose] === 'function', 'Symbol.dispose must be a function');
    const before = api.DestroyedCount();
    counter.dispose();
    equal(api.DestroyedCount(), before + 1);
    throws(() => counter.Read(), error => error.code === 'DISPOSED_OBJECT');
    counter.dispose();

    const refs = api.Counters([borrowed, null]);
    equal(refs[0], borrowed);
    equal(refs[1], null);
    assert(module.Delegate !== undefined, 'generated module must export Delegate');
});

test('TypeScript subclass overrides, super and pure virtual methods', (api) => {
    class JsTask extends api.Task {
        constructor(seed = 1) {
            super(seed);
        }
        Compute(input) {
            return input + 10;
        }
        Describe() {
            return 'js';
        }
    }
    const task = new JsTask(2);
    equal(task.Compute(3), 13);
    equal(task.Execute(3), 113);
    equal(task.Describe(), 'js');
    equal(api.CallTask(task, 3), 13);

    class SuperTask extends api.Task {
        constructor() {
            super(1);
        }
        Compute(input) {
            return super.Compute(input) + 1;
        }
        Describe() {
            return super.Describe() + '+js';
        }
    }
    const superTask = new SuperTask();
    equal(superTask.Compute(3), 8);
    equal(superTask.Execute(3), 108);
    equal(superTask.Describe(), 'native+js');

    class JsPure extends api.PureTask {
        constructor() {
            super();
        }
        Value() {
            return 42;
        }
    }
    const pure = new JsPure();
    equal(pure.Read(), 42);

    task.dispose();
    superTask.dispose();
    pure.dispose();
});

test('delegates, events, exception isolation and function literals', (api, module) => {
    const source = new api.EventSource();
    const values = [];
    const handle = source.onPing.add(value => values.push(value));
    assert(handle instanceof module.DelegateHandle, 'add must return a DelegateHandle');
    assert(source.onPing instanceof module.EventDelegate, 'onPing must be an EventDelegate');
    equal(handle.isValid, true);
    equal(source.onPing.isBound, true);
    source.firePing(4);
    deepEqual(values, [4]);
    equal(source.onPing.remove(handle), true);
    equal(handle.isValid, false);
    equal(source.onPing.remove(handle), false);
    source.firePing(5);
    deepEqual(values, [4]);

    const notifyValues = [];
    const notifyHandle = source.onNotify.add((left, right) => notifyValues.push(left + right));
    assert(source.onNotify instanceof module.MulticastDelegate, 'onNotify must be a MulticastDelegate');
    source.onNotify.broadcast(2, 3);
    deepEqual(notifyValues, [5]);
    notifyHandle.dispose();

    const filter = source.transform;
    assert(filter instanceof module.Delegate, 'transform must be a Delegate');
    equal(filter.isBound, false);
    equal(filter.executeIfBound(3), undefined);
    filter.bind(value => value * 2);
    equal(filter.isBound, true);
    equal(filter.execute(3), 6);
    equal(source.runTransform(4), 8);
    filter.unbind();
    throws(() => filter.execute(3), error => error.code === 'INVALID_VALUE');
    equal(api.invokeTransform(value => value * 3, 4), 12);
    source.transform.bind(value => value + 10);
    equal(api.invokeTransform(source.transform, 4), 14);
    equal(source.transform.isBound, true);
    equal(source.runTransform(4), 14);

    const notifyEventValues = [];
    assert(source.onNotifyEvent instanceof module.EventDelegate, 'onNotifyEvent must be an EventDelegate');
    equal(typeof source.onNotifyEvent.broadcast, 'undefined');
    const notifyEventHandle = source.onNotifyEvent.add((left, right) => notifyEventValues.push(left + right));
    source.fireNotifyEvent(5);
    deepEqual(notifyEventValues, [12]);
    throws(() => module.MulticastDelegate.prototype.broadcast.call(source.onNotifyEvent, 1, 2),
        error => error.code === 'INVALID_VALUE');
    throws(() => module.MulticastDelegate.prototype.clear.call(source.onNotifyEvent),
        error => error.code === 'INVALID_VALUE');
    throws(() => module.MulticastDelegate.prototype.clear.call(source.onPing),
        error => error.code === 'INVALID_VALUE');
    source.fireNotifyEvent(6);
    deepEqual(notifyEventValues, [12, 14]);
    equal(notifyEventHandle.isValid, true);
    notifyEventHandle.dispose();

    const wrongCounter = new api.Counter(3);
    const wrongHandle = source.onPing.add(() => {});
    throws(() => module.Delegate.prototype.bind.call(wrongCounter, () => 1),
        error => error.code === 'INVALID_VALUE');
    throws(() => module.Delegate.prototype.execute.call(wrongHandle),
        error => error.code === 'INVALID_VALUE');
    throws(() => module.DelegateHandle.prototype.dispose.call(wrongCounter),
        error => error.code === 'INVALID_VALUE');
    throws(() => source.onPing.remove(wrongCounter),
        error => error.code === 'INVALID_VALUE');
    throws(() => api.invokeTransform(wrongCounter, 4),
        error => error.code === 'INVALID_VALUE');
    throws(() => api.Counter.prototype.Read.call(source.onPing),
        error => error.code === 'INVALID_VALUE');
    throws(() => api.Counter.prototype.dispose.call(wrongHandle),
        error => error.code === 'INVALID_VALUE');
    wrongHandle.dispose();
    wrongCounter.dispose();

    const throwing = source.onPing.add(() => {
        throw new Error('listener failure');
    });
    const receiving = source.onPing.add(value => values.push(value));
    source.firePing(6);
    deepEqual(values, [4, 6]);
    throwing.dispose();
    receiving.dispose();

    const disposable = source.onPing.add(() => {});
    disposable[Symbol.dispose]();
    equal(disposable.isValid, false);
    source.dispose();
    assert(typeof module.DelegateHandle === 'function', 'module must export DelegateHandle');
});

test('Uint8Array byte buffers and async lifetime', async (api) => {
    const bytes = new Uint8Array([1, 2, 3]);
    const echoed = api.EchoBytes(bytes);
    assert(echoed instanceof Uint8Array, 'EchoBytes must return Uint8Array');
    deepEqual([...echoed], [1, 2, 3]);
    deepEqual([...api.EchoByteVector(new Uint8Array([4, 5]))], [4, 5]);
    equal(api.SumBytes(bytes), 6);
    deepEqual(api.EchoNumericBytes([1, 2, 3]), [1, 2, 3]);
    throws(() => api.SumBytes([1, 2, 3]), error => error.code === 'INVALID_VALUE');
    const asyncBytes = new Uint8Array([1, 2, 3, 4]);
    const pending = api.SumBytesAsync(asyncBytes, 50);
    asyncBytes.fill(0);
    equal(await pending, 10);

    const detached = new Uint8Array([1, 2, 3]);
    detached.buffer.transfer();
    throws(() => api.SumBytes(detached), error => error.code === 'INVALID_VALUE',
        'detached Uint8Array must be rejected');
    throws(() => api.EchoBytes(detached), error => error.code === 'INVALID_VALUE',
        'detached Uint8Array must be rejected for byte buffers too');

    const spanBytes = new Uint8Array([1, 2, 3]);
    const optionsWithTransfer = {
        Mode: 'Fast',
        Counter: null,
        get Count() {
            spanBytes.buffer.transfer();
            return 1;
        },
    };
    equal(api.SumBytesThenOptions(spanBytes, optionsWithTransfer), 7,
        'span arguments must stay alive while later arguments run JS getters');
});

test('empty structs reject non-plain objects and variant probing propagates JS exceptions', (api) => {
    equal(api.EmptyStructId({}), 1);
    throws(() => api.EmptyStructId([]), error => error.code === 'INVALID_VALUE');
    throws(() => api.EmptyStructId(new Map()), error => error.code === 'INVALID_VALUE');
    throws(() => api.EmptyStructId(new Set()), error => error.code === 'INVALID_VALUE');
    throws(() => api.EmptyStructId(new Uint8Array(0)), error => error.code === 'INVALID_VALUE');
    equal(api.OptionsOrNumber(5), 5);
    throws(() => api.OptionsOrNumber({
        get Count() {
            throw new Error('variant getter boom');
        },
        Mode: 'Fast',
        Counter: null,
    }), error => /variant getter boom/.test(String(error.message || error)));
    const disposed = new api.Counter(1);
    disposed.dispose();
    throws(() => api.CounterOrNumber(disposed), error => error.code === 'DISPOSED_OBJECT');
});

test('std::variant unions, nested containers and class handles', (api) => {
    equal(api.EchoVariant(5), 5);
    equal(api.EchoVariant('hello'), 'hello');
    throws(() => api.EchoVariant(true), error => error.code === 'INVALID_VALUE');
    equal(api.EchoMaybeVariant(undefined), undefined);
    equal(api.EchoMaybeVariant(7), 7);
    equal(api.EchoMaybeVariant('x'), 'x');
    equal(api.EchoOptionalVariant(undefined), undefined);
    equal(api.EchoOptionalVariant('z'), 'z');
    deepEqual(api.EchoVariantList([1, 'a', 2]), [1, 'a', 2]);
    const bag = api.EchoVariantBag({ Value: 'v', Maybe: undefined, List: [1, 'l'] });
    equal(bag.Value, 'v');
    equal(bag.Maybe, undefined);
    deepEqual(bag.List, [1, 'l']);
    const holder = new api.VariantHolder();
    equal(holder.Value, 0);
    holder.Value = 'x';
    equal(holder.Value, 'x');
    holder.Value = 3;
    equal(holder.Value, 3);
    equal(holder.Maybe, undefined);
    holder.dispose();
    const counter = new api.Counter(5);
    equal(api.CounterOrNumber(counter), counter);
    equal(api.CounterOrNumber(9), 9);
    equal(api.CounterOrNumber(null), null);
    counter.dispose();
    equal(api.GetGlobalVariant(), 7);
    api.SetGlobalVariant('g');
    equal(api.GetGlobalVariant(), 'g');
    api.SetGlobalVariant(7);
});

test('delegate span parameters copy to Uint8Array', (api) => {
    const input = new Uint8Array([1, 2, 3]);
    let seen;
    const result = api.InvokeBytesCallback(value => {
        assert(value instanceof Uint8Array, 'delegate span must be a Uint8Array');
        seen = value;
        value[0] = 99;
        return value.length + value[0];
    }, input);
    equal(result, 102);
    assert(seen instanceof Uint8Array, 'callback receives a Uint8Array');
    equal(input[0], 1, 'C++ delegate argument must not mutate the source Uint8Array');
});

test('AGENT_INTERFACE abstract contracts and lifecycle', (api) => {
    class WorkerImpl extends api.Worker {
        constructor() {
            super();
        }
        Run(input) {
            return input + 10;
        }
        Label() {
            return 'js-worker';
        }
    }
    const worker = new WorkerImpl();
    assert(worker instanceof api.Worker, 'TS subclass must extend the interface');
    equal(api.CallWorker(worker, 5), 15);
    equal(worker.Label(), 'js-worker');
    throws(() => new api.Worker(), error => /construct|abstract|no matching/i.test(error.message));
    worker.dispose();
    throws(() => api.CallWorker(worker, 1), error => error.code === 'DISPOSED_OBJECT');

    class SpanTask extends api.Task {
        constructor() {
            super(1);
        }
        spanValue(input) {
            input[0] = 99;
            return input.length * 10 + 2;
        }
    }
    const spanTask = new SpanTask();
    const spanInput = new Uint8Array([2, 3, 4]);
    equal(api.CallSpan(spanTask, spanInput), 32);
    equal(spanInput[0], 2);
    spanTask.dispose();
});

test('TSAsync promises resolve, reject and run concurrently', async (api) => {
    equal(await api.ComputeAsync(3), 6);
    equal(await api.FailAsync(false), 42);
    await rejects(api.FailAsync(true), error =>
        error.code === 'COMMAND_FAILED' && /async failure/.test(error.message));
    await rejects(api.ThrowAsync(), error =>
        error.code === 'INTERNAL_ERROR' && /async exception/.test(error.message));
    equal(await api.VoidAsync(), undefined);

    const counter = new api.Counter(1);
    equal(await counter.addAsync(4), 5);
    equal(await api.Counter.twiceAsync(3), 6);
    throws(() => api.ComputeAsync('not-a-number'), error => error.code === 'INVALID_VALUE');
    counter.dispose();
    throws(() => counter.addAsync(1), error => error.code === 'DISPOSED_OBJECT');

    const values = await Promise.all([1, 2, 3, 4, 5].map(value => api.ComputeAsync(value)));
    deepEqual(values, [2, 4, 6, 8, 10]);

    const first = new api.Counter(10);
    const second = new api.Counter(32);
    const pendingSum = api.SumCountersAsync([first, second]);
    first.dispose();
    second.dispose();
    equal(await pendingSum, 42);
});

test('cross-thread multicast events reach the script thread', async (api) => {
    const source = new api.EventSource();
    let resolveEvent;
    const event = new Promise(resolve => {
        resolveEvent = resolve;
    });
    const handle = source.onPing.add(value => resolveEvent(value));
    source.startPingThread(9);
    equal(await withTimeout(api, event, 2000, 'cross-thread event'), 9);
    handle.dispose();

    const count = 200;
    const burst = [];
    let resolveBurst;
    const burstDone = new Promise(resolve => {
        resolveBurst = resolve;
    });
    const burstHandle = source.onPing.add(value => {
        burst.push(value);
        if (burst.length === count)
            resolveBurst(burst);
    });
    source.startPingBurst(count);
    const received = await withTimeout(api, burstDone, 3000, 'cross-thread burst');
    deepEqual(received, Array.from({ length: count }, (_, index) => index));
    burstHandle.dispose();
    source.dispose();
});

test('TSThreadSafe delegates dispatch back to the script thread', async (api) => {
    const source = new api.EventSource();
    source.transformThreadSafe.bind((value, extra) => value + extra + 100);
    source.startTransformThread(20);
    equal(await api.waitTransformThread(), 121);
    source.dispose();
});

test('TSThreadSafe overrides dispatch back to the script thread', async (api) => {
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
    equal(await api.waitTaskThread(), 1005);
    task.dispose();
});

test('cancellation rejects in-flight work, pre-cancelled work and shared tokens', async (api) => {
    api.ResetCancelEntries();
    const source = new api.CancellationSource();
    const pending = api.WaitForCancel(source.token);
    await api.WaitAsync(20);
    source.cancel();
    await rejects(withTimeout(api, pending, 2000, 'in-flight cancel'), error => error.code === 'CANCELLED');
    equal(source.token.cancelled, true);
    equal(source.cancelled, true);

    api.ResetCancelEntries();
    const already = new api.CancellationSource();
    already.cancel();
    await rejects(api.WaitForCancel(already.token), error => error.code === 'CANCELLED');
    equal(api.CancelEntryCount(), 0);
    const shared = new api.CancellationSource();
    const first = api.WaitForCancel(shared.token);
    const second = api.WaitForCancel(shared.token);
    await api.WaitAsync(20);
    const firstDone = rejects(withTimeout(api, first, 2000, 'shared cancel first'), error => error.code === 'CANCELLED');
    const secondDone = rejects(withTimeout(api, second, 2000, 'shared cancel second'), error => error.code === 'CANCELLED');
    shared.cancel();
    await firstDone;
    await secondDone;
    shared.dispose();
    equal(shared.cancelled, true);
});

test('AbortSignalLike cancels work and removes its listener after completion', async (api) => {
    const listeners = [];
    const signal = {
        aborted: false,
        addEventListener(type, listener) {
            if (type === 'abort')
                listeners.push(listener);
        },
        removeEventListener(type, listener) {
            if (type !== 'abort')
                return;
            const index = listeners.indexOf(listener);
            if (index >= 0)
                listeners.splice(index, 1);
        },
        abort() {
            this.aborted = true;
            for (const listener of listeners.slice())
                listener();
        },
    };
    const pending = api.WaitForCancel(signal);
    await api.WaitAsync(20);
    equal(listeners.length, 1);
    signal.abort();
    await rejects(withTimeout(api, pending, 2000, 'abort signal'), error => error.code === 'CANCELLED');
    equal(listeners.length, 0);

    const done = {
        aborted: true,
        addEventListener() { throw new Error('pre-cancelled signal must not subscribe'); },
        removeEventListener() {},
    };
    api.ResetCancelEntries();
    await rejects(api.WaitForCancel(done), error => error.code === 'CANCELLED');
    equal(api.CancelEntryCount(), 0);
});

test('TSAsync progress stops after cancellation and completion is delivered once', async (api) => {
    const source = new api.CancellationSource();
    const seen = [];
    let completions = 0;
    const pending = api.RunWithProgress(value => {
        seen.push(value);
    }, source.token);
    pending.then(() => { completions += 1; }, () => { completions += 1; });
    await api.WaitAsync(30);
    assert(seen.length > 0, 'progress did not start');
    source.cancel();
    await rejects(withTimeout(api, pending, 2000, 'progress cancel'), error => error.code === 'CANCELLED');
    const delivered = seen.length;
    await api.WaitAsync(40);
    assert(seen.length - delivered <= 1, 'progress continued after cancellation');
    equal(completions, 1);
    source.dispose();
});

export async function run(api, module) {
    const results = [];
    for (const item of tests) {
        globalThis.__agentAcceptanceProgress = item.name;
        try {
            await item.body(api, module);
            results.push({ name: item.name, ok: true });
        } catch (error) {
            results.push({
                name: item.name,
                ok: false,
                error: String(error && error.stack || error),
            });
        }
        globalThis.__agentAcceptancePartial = JSON.stringify(results);
    }
    globalThis.__agentAcceptanceProgress = 'done';
    return results;
}

globalThis.__agentAcceptanceRun = run;
