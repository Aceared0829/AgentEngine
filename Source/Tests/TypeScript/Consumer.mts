import { Delegate, DelegateHandle, EventDelegate, GlobalMode, MulticastDelegate, TsFixture } from "./ts/AgentTsFixture.mjs";

const counter = new TsFixture.Counter(1);
using scoped = new TsFixture.Counter(2);
const value: number = counter.add(3);
const mode: TsFixture.Mode = TsFixture.Mode.Fast;
const globalMode: TsFixture.Mode = GlobalMode();
TsFixture.SetCounter(value);
const count: number = TsFixture.GetCounter();
const options: TsFixture.Options = { Count: count, Mode: mode, Counter: counter };
const echoed: TsFixture.Options = TsFixture.Echo(options);
const numbers: number[] = TsFixture.DoubleAll([1, 2, 3]);
const maybeNumber: number | undefined = TsFixture.MaybeAdd(undefined, 2);
const maybeName: string | undefined = TsFixture.MaybeName(true);
const bag: TsFixture.Bag = {
    Numbers: numbers,
    Limit: maybeNumber,
    Scores: new Map([["a", 1]]),
};
const echoedBag: TsFixture.Bag = TsFixture.EchoBag(bag);
const words: Map<string, number> = TsFixture.MapEcho(new Map([["a", 1]]));
const values: Set<number> = TsFixture.SetEcho(new Set([1, 2]));
const nested: number[][] = TsFixture.Nested([[1, 2]]);
const owned: TsFixture.Counter | null = TsFixture.MakeCounter(4);
if (owned) {
    owned.history = numbers;
    const history: number[] = owned.history;
    const cap: number | undefined = owned.cap;
    owned.cap = cap;
    owned.dispose();
}
class MyTask extends TsFixture.Task {
    constructor(seed = 1) {
        super(seed);
    }
    override Compute(input: number): number {
        return input + 10;
    }
    override Describe(): string {
        return "js";
    }
    override threadValue(input: number): number {
        return input + 1;
    }
}
const myTask = new MyTask(2);
const computed: number = myTask.Execute(3);
const described: string = myTask.Describe();
class MyPure extends TsFixture.PureTask {
    constructor() {
        super();
    }
    override Value(): number {
        return 7;
    }
}
const myPure = new MyPure();
const pureValue: number = myPure.Read();
class MyMixed extends TsFixture.MixedTask {
    constructor() {
        super(1);
    }
    override Value(): number {
        return 7;
    }
}
const myMixed = new MyMixed();
const mixedValue: number = myMixed.Read();
// @ts-expect-error mixed constructor visibility is conservatively protected
new TsFixture.MixedTask(1);
void [maybeName, echoedBag, words, values, nested, computed, described, pureValue, mixedValue];
let current = 0;
const readonly = TsFixture.ReadOnlyCounter();
if (readonly) {
    current = readonly.Read();
    // @ts-expect-error read-only view cannot be written
    readonly.value = 1;
    // @ts-expect-error read-only view cannot call mutable methods
    readonly.add(1);
    readonly.dispose();
}
void [scoped, globalMode, echoed, current];

const source = new TsFixture.EventSource();
const event: EventDelegate<(arg0: number) => void> = source.onPing;
const handle: DelegateHandle = event.add((value: number) => { void value; });
const valid: boolean = handle.isValid;
handle.dispose();
// @ts-expect-error event delegates do not expose broadcast
source.onPing.broadcast(1);
const multicast: MulticastDelegate<(arg0: number, arg1: number) => void> = source.onNotify;
const notifyHandle: DelegateHandle = multicast.add((left: number, right: number) => { void [left, right]; });
multicast.broadcast(1, 2);
notifyHandle.dispose();
const notifyEvent: EventDelegate<(arg0: number, arg1: number) => void> = source.onNotifyEvent;
const notifyEventHandle: DelegateHandle = notifyEvent.add((left: number, right: number) => { void [left, right]; });
// @ts-expect-error property-level TSEvent does not expose broadcast
source.onNotifyEvent.broadcast(1, 2);
notifyEventHandle.dispose();
const transform: Delegate<(arg0: number) => number> = source.transform;
transform.bind((value: number) => value + 1);
const executed: number = transform.execute(1);
const optional: number | undefined = transform.executeIfBound(1);
transform.unbind();
const invoked: number = TsFixture.invokeTransform((value: number) => value * 2, 3);
source.dispose();
void [valid, executed, optional, invoked];

const asyncValue: Promise<number> = TsFixture.ComputeAsync(3);
const asyncMethod: Promise<number> = counter.addAsync(1);
const asyncFailure: Promise<number> = TsFixture.FailAsync(true);
const staticAsync: Promise<number> = TsFixture.Counter.twiceAsync(2);
const waitTransform: Promise<number> = TsFixture.waitTransformThread();
const waitTask: Promise<number> = TsFixture.waitTaskThread();
const waitAsync: Promise<void> = TsFixture.WaitAsync(1);
const threadSafeFilter: TsFixture.FTransformThreadSafe = source.transformThreadSafe;
threadSafeFilter.bind((value: number, extra: number) => value + extra);
source.startTransformThread(7);
const threadResult: number = source.readTransformThreadResult();
TsFixture.startTaskThread(myTask, 5);
const taskThreadResult: number = TsFixture.readTaskThreadResult();
void [asyncValue, asyncMethod, asyncFailure, staticAsync, waitTransform, waitTask, waitAsync, threadResult, taskThreadResult];

const byteEcho: Uint8Array = TsFixture.EchoBytes(new Uint8Array([1, 2, 3]));
const byteVector: Uint8Array = TsFixture.EchoByteVector(new Uint8Array([4, 5]));
const byteSum: number = TsFixture.SumBytes(byteEcho);
const byteAsync: Promise<number> = TsFixture.SumBytesAsync(byteEcho, 1);
const numericBytes: number[] = TsFixture.EchoNumericBytes([1, 2, 3]);
const variantValue: number | string = TsFixture.EchoVariant("x");
const maybeVariant: undefined | number | string = TsFixture.EchoMaybeVariant(undefined);
const optionalVariant: number | string | undefined = TsFixture.EchoOptionalVariant(undefined);
const variantList: (number | string)[] = TsFixture.EchoVariantList([1, "x"]);
const variantBag: TsFixture.VariantBag = { Value: "v", Maybe: undefined, List: [1, "x"] };
const echoedVariantBag: TsFixture.VariantBag = TsFixture.EchoVariantBag(variantBag);
const variantHolder = new TsFixture.VariantHolder();
variantHolder.Value = "x";
const holderValue: number | string = variantHolder.Value;
const holderMaybe: number | string | undefined = variantHolder.Maybe;
variantHolder.dispose();
class MyWorker extends TsFixture.Worker {
    constructor() {
        super();
    }
    override Run(input: number): number {
        return input + 10;
    }
    override Label(): string {
        return "js-worker";
    }
}
const myWorker = new MyWorker();
const workerResult: number = TsFixture.CallWorker(myWorker, 1);
myWorker.dispose();
class MySpanTask extends TsFixture.Task {
    constructor() {
        super(1);
    }
    override spanValue(input: Uint8Array): number {
        return input.length;
    }
}
const mySpanTask = new MySpanTask();
const spanResult: number = TsFixture.CallSpan(mySpanTask, new Uint8Array([1, 2]));
mySpanTask.dispose();
const globalVariant: number | string = TsFixture.GetGlobalVariant();
TsFixture.SetGlobalVariant("x");
// @ts-expect-error AGENT_INTERFACE cannot be constructed directly
new TsFixture.Worker();
// @ts-expect-error variant rejects boolean inputs
TsFixture.EchoVariant(true);
void [byteEcho, byteVector, byteSum, byteAsync, numericBytes, variantValue, maybeVariant,
    optionalVariant, variantList, echoedVariantBag, holderValue, holderMaybe, workerResult,
    globalVariant, spanResult];

import { CancellationSource, type AbortSignalLike, type CancellationInput, type CancellationToken } from "./ts/AgentTsFixture.mjs";
const cancellationSource = new CancellationSource();
const cancellationToken: CancellationToken = cancellationSource.token;
const cancellationInput: CancellationInput = cancellationToken;
const abortSignal: AbortSignalLike = {
    aborted: false,
    addEventListener() {},
    removeEventListener() {},
};
const abortInput: CancellationInput = abortSignal;
const cancelWait: Promise<number> = TsFixture.WaitForCancel(cancellationInput);
const cancelDefault: Promise<number> = TsFixture.WaitForCancel();
const cancelProgress: Promise<number> = TsFixture.RunWithProgress(() => {}, cancellationSource.token);
cancellationSource.dispose();
void [cancellationToken, abortInput, cancelWait, cancelDefault, cancelProgress];
