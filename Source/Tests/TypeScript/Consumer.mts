import { GlobalMode, TsFixture } from "./ts/AgentTsFixture.mjs";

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
