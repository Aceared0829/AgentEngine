// Shared cross-module acceptance suite for Node and QuickJS-NG.
// It is executed with the upstream Core and downstream App module namespaces.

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

const tests = [];

function test(name, body) {
    tests.push({ name, body });
}

test('upstream Core primitives are exported', async (core, app) => {
    const bytes = new Uint8Array([1, 2, 3]);
    const echoed = core.EchoCoreBytes(bytes);
    assert(echoed instanceof Uint8Array, 'EchoCoreBytes must return Uint8Array');
    deepEqual([...echoed], [1, 2, 3]);
    equal(await core.SumCoreBytesAsync(bytes), 6);
    equal(core.CoreVariant(5), 5);
    equal(core.CoreVariant('x'), 'x');
    const list = core.CoreByteList([new Uint8Array([1]), new Uint8Array([2, 3])]);
    equal(list.length, 2);
    deepEqual([...list[1]], [2, 3]);

    const store = new core.ByteStore();
    store.Data = new Uint8Array([4, 5]);
    equal(await store.SumAsync(new Uint8Array([1, 2])), 5);
    const split = store.Split(new Uint8Array([7, 8]));
    equal(split.length, 2);
    deepEqual([...split[0]], [7]);
    deepEqual([...split[1]], [8]);
    deepEqual([...store.Echo(new Uint8Array([9]))], [9]);

    const source = new core.CancellationSource();
    equal(source.IsCancelled(), false);
    equal(source.TokenCancelled(), false);
    source.Cancel();
    equal(source.IsCancelled(), true);
    equal(source.TokenCancelled(), true);

    equal(core.NextCoreMode('Fast'), 'Slow');
    const options = core.EchoCoreOptions({ Count: 2, Data: new Uint8Array([1, 2]) });
    equal(options.Count, 2);
    deepEqual([...options.Data], [1, 2]);
    equal(core.InvokeCoreCallback(value => value + 1, 4), 5);
    store.dispose();
    source.dispose();
});

test('downstream App references upstream types, delegates and interfaces', async (core, app) => {
    const bytes = new Uint8Array([1, 2, 3]);
    deepEqual([...app.EchoThroughCore(bytes)], [1, 2, 3]);

    const asyncBytes = new Uint8Array([1, 2, 3, 4]);
    const pending = app.SumThroughCoreAsync(asyncBytes);
    asyncBytes.fill(0);
    equal(await pending, 10);

    const store = new core.ByteStore();
    store.Data = new Uint8Array([5, 6]);
    equal(app.EchoCoreStore(store), store);
    const readonly = core.AsReadOnlyStore(store);
    const readonlyAgain = app.EchoReadOnlyStore(readonly);
    equal(readonlyAgain, readonly);
    equal(app.ReadOnlyStoreSum(readonly), 11);
    throws(() => {
        readonly.Data = new Uint8Array([1]);
    }, error => /read|const/i.test(error.message));

    const options = app.EchoCoreOptions({ Count: 3, Data: new Uint8Array([9]) });
    equal(options.Count, 3);
    deepEqual([...options.Data], [9]);

    equal(core.EchoCoreConfig({ Value: 1 }).Value, 1);
    equal(app.EchoAppConfig({ Value: 2 }).Value, 2);

    const variantBytes = app.ByteOrText(new Uint8Array([1, 2]));
    assert(variantBytes instanceof Uint8Array, 'ByteOrText must return Uint8Array');
    deepEqual([...variantBytes], [1, 2]);
    equal(app.ByteOrText('text'), 'text');

    class WorkerImpl extends core.Worker {
        constructor() {
            super();
        }
        RunCore(input) {
            return input + 5;
        }
    }
    const worker = new WorkerImpl();
    equal(app.RunCoreWorker(worker, 3), 8);
    equal(core.CallCoreWorker(worker, 4), 9);
    worker.dispose();

    class ParameterizedWorkerImpl extends core.ParameterizedWorker {
        constructor() {
            super(1);
        }
        RunParameterized(input) {
            return input + 3;
        }
    }
    const parameterized = new ParameterizedWorkerImpl();
    equal(parameterized.RunParameterized(2), 5);
    parameterized.dispose();

    equal(app.InvokeCoreCallback(value => value * 2, 6), 12);
    equal(app.NextMode('Fast'), 'Slow');

    const appStore = new app.AppByteStore();
    appStore.Store = store;
    equal(appStore.Store, store);
    deepEqual([...appStore.ReadStore()], [5, 6]);
    appStore.dispose();

    const derived = new app.DerivedByteStore();
    derived.Data = new Uint8Array([2, 3, 4]);
    assert(derived instanceof core.ByteStore, 'native derived class must be instanceof upstream base');
    equal(derived.Extra(), 4);
    deepEqual([...derived.Echo(new Uint8Array([7, 8]))], [7, 8]);
    deepEqual([...core.ByteStore.prototype.Echo.call(derived, new Uint8Array([1]))], [1]);
    equal(app.StoreByteCount(derived), 3);
    const readonlyDerived = core.AsReadOnlyStore(derived);
    equal(readonlyDerived.Data.length, 3);
    throws(() => {
        readonlyDerived.Data = new Uint8Array([1]);
    }, error => /read|const/i.test(error.message));
    readonlyDerived.dispose();
    const derivedStores = app.EchoCoreStores([derived, store]);
    equal(derivedStores.length, 2);
    equal(derivedStores[0].Data[0], 2);
    equal(app.SumCoreStoreBytes([derived, store]), 5);
    derivedStores[0].dispose();
    derivedStores[1].dispose();
    const appWorker = new app.AppWorker();
    assert(appWorker instanceof core.Worker, 'native derived interface must be instanceof upstream contract');
    equal(core.CallCoreWorker(appWorker, 4), 14);
    equal(app.CallAppWorker(appWorker, 5), 15);
    appWorker.dispose();
    const siblingView = core.AsReadOnlyStore(derived);
    derived.dispose();
    throws(() => siblingView.Data, error => error.code === 'DISPOSED_OBJECT');
    store.dispose();
});

test('the internal type hub is not exposed to script', () => {
    assert(typeof globalThis.__AgentEngineEnvTypeHub === 'undefined',
        'EnvTypeHub must not be published on globalThis');
});

export async function run(core, app) {
    const results = [];
    for (const item of tests) {
        globalThis.__agentCrossProgress = item.name;
        try {
            await item.body(core, app);
            results.push({ name: item.name, ok: true });
        } catch (error) {
            results.push({
                name: item.name,
                ok: false,
                error: String(error && error.stack || error),
            });
        }
        globalThis.__agentCrossPartial = JSON.stringify(results);
    }
    globalThis.__agentCrossProgress = 'done';
    return results;
}

globalThis.__agentCrossRun = run;
