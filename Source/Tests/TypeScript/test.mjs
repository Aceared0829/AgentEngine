import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import fs from 'node:fs';
import { pathToFileURL } from 'node:url';

const directory = process.env.AGENT_TS_MODULE_DIR;
assert.ok(directory, 'AGENT_TS_MODULE_DIR is required');
const bindings = await import(pathToFileURL(path.join(directory, 'AgentTsFixture.mjs')).href);
const api = bindings.TsFixture ?? bindings;

test('TSName and scalar/default/expected calls', () => {
    assert.equal(api.sum(4, 5), 9);
    assert.equal(api.SumNine(1, 2, 3, 4, 5, 6, 7, 8, 9), 45);
    assert.equal(api.Constant(), 9);
    assert.equal(api.greet('ab'), 'abab');
    assert.equal(api.greet('x', undefined), 'xx');
    assert.equal(api.greet('x', 3), 'xxx');
    assert.throws(() => api.greet('fail'), error => error.code === 'COMMAND_FAILED' && /greeting failed/.test(error.message));
    assert.throws(() => api.greet('x', -1), /negative repetitions/);
    assert.throws(() => api.sum(1), /argument|parameter|count/i);
    assert.throws(() => api.sum(1.5, 2), error => error.code === 'INVALID_VALUE');
});

test('enums and structures cross the boundary by value', () => {
    assert.deepEqual(api.Mode, { Fast: 'Fast', Slow: 'Slow' });
    assert.equal(api.Next(api.Mode.Fast), 'Slow');
    assert.equal(bindings.GlobalMode(), 'Fast');
    assert.throws(() => api.Next('Missing'), /enum|value|type/i);
    const input = { Count: 3, Mode: 'Slow', Counter: null };
    assert.deepEqual(api.Echo(input), input);
    input.Count = 99;
    assert.deepEqual(api.Echo({ Count: 1, Mode: 'Fast', Counter: null }), { Count: 1, Mode: 'Fast', Counter: null });
    assert.equal(api.OptionHidden({ Count: 1, Mode: 'Fast', Counter: null }), 5);
    assert.throws(() => api.Echo({ Count: 'bad', Mode: 'Fast', Counter: null }), error =>
        error.code === 'INVALID_VALUE' && /Count/.test(error.message));
});

test('owned class construction, renamed members, static members and identity', () => {
    const counter = new api.Counter(3);
    assert.equal(counter.value, 3, 'integral constructor must beat the double overload');
    assert.equal(new api.Counter(undefined).value, 0);
    assert.equal(new api.Counter(3.5).value, 1003);
    const same = api.BorrowedCounter();
    assert.equal(api.addressRef(same), api.addressPtr(same), 'const references must borrow native identity');
    assert.equal(api.OptionCounter({ Count: 1, Mode: 'Fast', Counter: same }), api.addressPtr(same));
    assert.equal(api.Echo({ Count: 1, Mode: 'Fast', Counter: same }).Counter, same);
    assert.equal(counter.value, 3);
    assert.equal(counter.add(4), 7);
    assert.equal(counter.Read(), 7);
    assert.equal(counter.Bump(), 9);
    const target = new api.Counter(10);
    assert.equal(counter.AddTo(target, 5), 15);
    assert.equal(target.Read(), 15);
    target.dispose();
    assert.equal(api.Counter.Twice(6), 12);
    assert.equal(api.Counter.total, 0);
    api.Counter.total = 12;
    assert.equal(api.Counter.total, 12);
    assert.equal(api.SameCounter(same, api.BorrowedCounter()), true);
    assert.equal(api.SameCounter(counter, same), false);
    assert.notEqual(counter, same);
    assert.throws(() => api.SameCounter(undefined, same), error => error.code === 'INVALID_VALUE');
    assert.equal(typeof counter.dispose, 'function');
    class Derived extends api.Counter {}
    assert.throws(() => new Derived(), error => error.code === 'INVALID_VALUE' && /subclass/i.test(error.message));
    counter.dispose();
    assert.throws(() => counter.Read(), error => error.code === 'DISPOSED_OBJECT');
    assert.throws(() => api.SameCounter(counter, same), error => error.code === 'DISPOSED_OBJECT');
    assert.doesNotThrow(() => counter.dispose());
});

test('borrowed objects and read-only wrappers enforce access', () => {
    const borrowed = api.BorrowedCounter();
    const readonly = api.ReadOnlyCounter();
    assert.equal(borrowed.Read(), 7);
    assert.equal(readonly.Read(), 7);
    assert.throws(() => { readonly.value = 1; }, /readonly|read.only|writable/i);
    assert.throws(() => readonly.add(1), /readonly|read.only|const/i);
    assert.throws(() => api.Counter.prototype.Read.call(new api.Other()), error => error.code === 'INVALID_VALUE');
    assert.equal(borrowed.Read(), 7);
});

test('static values and wide numeric values', () => {
    assert.equal(api.answer, 42);
    assert.equal(api.GetCounter(), 1);
    api.SetCounter(9);
    assert.equal(api.GetCounter(), 9);
    assert.equal(api.Wide(42n), 42n);
    assert.equal(typeof api.Wide(42n), 'bigint');
    assert.equal(api.Byte(255), 255);
    assert.throws(() => api.Byte(256), /range|integer/i);
    assert.throws(() => api.Wide(-1n), /range|integer/i);
    assert.throws(() => api.Number(NaN), /finite|number/i);
    assert.throws(() => api.Number(Infinity), /finite|number/i);
    assert.equal(api.LongNumber(1.25), 1.25);
    assert.ok(Number.isNaN(api.NotANumber()));
    if (api.LongDoubleWider()) {
        assert.throws(() => api.LargeNumber(), /range|finite|long double/i);
    } else {
        assert.ok(Number.isFinite(api.LargeNumber()));
    }
});

test('containers, optional values and ownership transfer', () => {
    assert.deepEqual(api.DoubleAll([1, 2, 3]), [2, 4, 6]);
    assert.deepEqual(api.RepeatNames(['a', 'b'], 2), ['a', 'a', 'b', 'b']);
    assert.deepEqual(api.Triple([1, 2, 3]), [3, 6, 9]);
    assert.throws(() => api.Triple([1, 2]), error => error.code === 'INVALID_VALUE');
    assert.deepEqual([...api.CountWords(new Map([['a', 1], ['b', 2]])).entries()], [['a', 2], ['b', 3]]);
    assert.deepEqual([...api.MapEcho(new Map([['a', 1]])).entries()], [['a', 1]]);
    assert.deepEqual([...api.Unique(new Set([1, 2, 2, 3]))].sort((a, b) => a - b), [1, 2, 3]);
    assert.deepEqual([...api.SetEcho(new Set([1, 2]))].sort((a, b) => a - b), [1, 2]);
    assert.deepEqual(api.Nested([[1, 2], [3]]), [[2, 3], [4]]);
    assert.throws(() => api.DoubleAll([1, 'bad']), error =>
        error.code === 'INVALID_VALUE' && /argument Values: \[1\]/.test(error.message));
    assert.throws(() => api.Nested([[1], ['bad']]), error =>
        error.code === 'INVALID_VALUE' && /argument Input: \[1\]\[0\]/.test(error.message));
    assert.throws(() => api.MapEcho(new Map([['a', 'bad']])), error =>
        error.code === 'INVALID_VALUE' && /argument Input: \[a\]/.test(error.message));
    assert.throws(() => api.MapEcho(new Map([[42, 1]])), error =>
        error.code === 'INVALID_VALUE' && /argument Input: \[42\]/.test(error.message));
    assert.throws(() => api.MapEcho(new Map([['a\0b', 'bad']])), error =>
        error.code === 'INVALID_VALUE' && /argument Input: \[a\\u0000b\]/.test(error.message));
    assert.throws(() => api.Unique(new Set(['bad'])), error =>
        error.code === 'INVALID_VALUE' && /argument Input: \[0\]/.test(error.message));
    assert.throws(() => new api.Counter('bad'), error =>
        error.code === 'INVALID_VALUE' && /argument Start/.test(error.message));
    assert.throws(() => api.EchoBag({ Numbers: ['bad'], Limit: undefined, Scores: new Map() }), error =>
        error.code === 'INVALID_VALUE' && /Numbers: \[0\]/.test(error.message));

    assert.equal(api.MaybeAdd(undefined, 2), undefined);
    assert.equal(api.MaybeAdd(5, 2), 7);
    assert.equal(api.MaybeName(true), 'named');
    assert.equal(api.MaybeName(false), undefined);
    assert.deepEqual(api.MaybeList([1, 2]), [1, 2]);
    assert.equal(api.MaybeList(undefined), undefined);
    assert.equal(api.MaybeCounter(false), undefined);
    assert.equal(api.MaybeCounter(true).Read(), 7);

    const bag = { Numbers: [1, 2], Limit: undefined, Scores: new Map([['a', 1]]) };
    const echoedBag = api.EchoBag(bag);
    assert.deepEqual(echoedBag.Numbers, [1, 2]);
    assert.equal(echoedBag.Limit, undefined);
    assert.deepEqual([...echoedBag.Scores.entries()], [['a', 1]]);

    const owned = new api.Counter(1);
    assert.deepEqual(owned.history, []);
    owned.history = [1, 2];
    assert.deepEqual(owned.history, [1, 2]);
    assert.equal(owned.cap, undefined);
    owned.cap = 4;
    assert.equal(owned.cap, 4);
    owned.cap = undefined;
    assert.equal(owned.cap, undefined);
    const refs = api.Counters([owned, null]);
    assert.equal(refs[0], owned);
    assert.equal(refs[1], null);
    owned.dispose();
    assert.throws(() => api.Counters([owned]), error =>
        error.code === 'DISPOSED_OBJECT' && /argument Input: \[0\]/.test(error.message));

    const before = api.DestroyedCount();
    const made = api.MakeCounter(4);
    assert.equal(made.value, 4);
    assert.equal(api.DestroyedCount(), before);
    made.dispose();
    assert.equal(api.DestroyedCount(), before + 1);
    assert.equal(api.MakeNullCounter(), null);
    assert.throws(() => api.TryCounter(-1), error => error.code === 'COMMAND_FAILED');
    const tried = api.TryCounter(5);
    assert.equal(tried.value, 5);
    tried.dispose();
});

test('TypeScript subclass virtual override, super and exceptions', () => {
    const direct = new api.Task(2);
    assert.equal(direct.Compute(3), 8);
    assert.equal(direct.Execute(3), 108);
    direct.dispose();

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
    assert.equal(task.Compute(3), 13);
    assert.equal(task.Execute(3), 113);
    assert.equal(task.Describe(), 'js');
    assert.equal(api.CallTask(task, 3), 13);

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
    assert.equal(superTask.Compute(3), 8);
    assert.equal(superTask.Execute(3), 108);
    assert.equal(superTask.Describe(), 'native+js');

    class BaseTask extends api.Task {}
    const baseTask = new BaseTask();
    assert.equal(baseTask.Compute(3), 7);
    assert.equal(baseTask.Execute(3), 107);

    class ThrowingTask extends api.Task {
        constructor() {
            super(1);
        }
        Compute() {
            throw new Error('boom');
        }
    }
    const throwingTask = new ThrowingTask();
    assert.throws(() => throwingTask.Execute(3), error => /boom/.test(error.message));
    assert.throws(() => api.CallTask(throwingTask, 3), error => /boom/.test(error.message));

    let getterReads = 0;
    class GetterTask extends api.Task {
        constructor() {
            super(1);
        }
        get Compute() {
            ++getterReads;
            return input => input + 5;
        }
    }
    const getterTask = new GetterTask();
    assert.equal(getterTask.Execute(3), 108);
    assert.equal(getterReads, 1, 'one virtual dispatch must read the JS override once');
    getterTask.dispose();
});

test('TypeScript subclass pure virtual and protected construction', () => {
    assert.throws(() => new api.PureTask(), /protected|constructor/i);

    class JsPure extends api.PureTask {
        constructor() {
            super();
        }
        Value() {
            return 42;
        }
    }
    const pure = new JsPure();
    assert.equal(pure.Read(), 42);

    class MissingPure extends api.PureTask {
        constructor() {
            super();
        }
    }
    assert.throws(() => new MissingPure(), error => /pure|implement|Value/i.test(error.message));
});

test('mixed constructor visibility is conservatively protected', () => {
    assert.throws(() => new api.MixedTask(1), /protected|constructor/i);
    assert.throws(() => new api.MixedTask(1.5), /protected|constructor/i);
    class JsMixed extends api.MixedTask {
        constructor() {
            super(1);
        }
        Value() {
            return 42;
        }
    }
    const mixed = new JsMixed();
    assert.equal(mixed.Read(), 42);
    mixed.dispose();
});

test('reentrant disposal during conversion keeps the receiver alive and rejects the call', () => {
    const counter = new api.Counter(1);
    const options = {
        get Count() {
            counter.dispose();
            return 2;
        },
        Mode: 'Fast',
        Counter: null,
    };
    assert.throws(() => counter.AddOptions(options), error => error.code === 'DISPOSED_OBJECT');

    const task = new api.Task(1);
    const argumentOptions = {
        get Count() {
            task.dispose();
            return 3;
        },
        Mode: 'Fast',
        Counter: null,
    };
    assert.equal(api.UseTask(task, argumentOptions), 7);
    assert.throws(() => task.Execute(1), error => error.code === 'DISPOSED_OBJECT');
});

test('TypeScript subclass dispose and override-time disposal', () => {
    const before = api.TaskDestroyedCount();
    const task = new api.Task(1);
    task.dispose();
    assert.equal(api.TaskDestroyedCount(), before + 1);
    assert.throws(() => task.Execute(1), error => error.code === 'DISPOSED_OBJECT');
    assert.doesNotThrow(() => task.dispose());

    class DerivedTask extends api.Task {
        constructor() {
            super(1);
        }
        Compute() {
            return 1;
        }
    }
    const derived = new DerivedTask();
    const derivedBefore = api.TaskDestroyedCount();
    derived.dispose();
    assert.equal(api.TaskDestroyedCount(), derivedBefore + 1);
    assert.throws(() => derived.Execute(1), error => error.code === 'DISPOSED_OBJECT');

    class DisposingTask extends api.Task {
        constructor() {
            super(1);
        }
        Compute() {
            this.dispose();
            return 1;
        }
    }
    const disposing = new DisposingTask();
    assert.throws(() => disposing.Execute(3), error => /dispose|override/i.test(error.message));
    disposing.dispose();
});

test('declarations use qualified cross-namespace type names', () => {
    const declaration = fs.readFileSync(path.join(directory, 'AgentTsFixture.d.ts'), 'utf8');
    assert.equal(fs.readFileSync(path.join(directory, 'AgentTsFixture.d.mts'), 'utf8'), declaration);
    assert.match(declaration, /GlobalMode\(\): TsFixture\.Mode/);
    assert.match(declaration, /ReadOnlyCounter\(\): ReadOnlyCounter \| null/);
    assert.match(declaration, /interface ReadOnlyCounter[\s\S]*?readonly value/);
    assert.match(declaration, /\[Symbol\.dispose\]\(\): void/);
    assert.match(declaration, /GetCounter\(\): number/);
    assert.match(declaration, /SetCounter\(value: number\): void/);
    assert.match(declaration, /DoubleAll\(Values: number\[\]\): number\[\]/);
    assert.match(declaration, /MaybeAdd\(Value: number \| undefined, Delta: number\): number \| undefined/);
    assert.match(declaration, /MaybeName\(Present: boolean\): string \| undefined/);
    assert.match(declaration, /MakeCounter\(Start: number\): Counter \| null/);
    assert.match(declaration, /interface Bag[\s\S]*?Numbers: number\[\]/);
});
