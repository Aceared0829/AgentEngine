import { AgentCore } from "./ts/AgentCoreModule.mjs";
import { AgentApp } from "./ts/AgentAppModule.mjs";

const bytes: Uint8Array = AgentCore.EchoCoreBytes(new Uint8Array([1, 2, 3]));
const sum: Promise<number> = AgentCore.SumCoreBytesAsync(bytes);
const variant: number | string = AgentCore.CoreVariant("x");
const list: Uint8Array[] = AgentCore.CoreByteList([new Uint8Array([1])]);
const options: AgentCore.Options = AgentCore.EchoCoreOptions({ Count: 2, Data: bytes });
const mode: AgentCore.Mode = AgentCore.NextCoreMode("Fast");
const callbackResult: number = AgentCore.InvokeCoreCallback(value => value + 1, 4);

const store = new AgentCore.ByteStore();
store.Data = bytes;
const storeSum: Promise<number> = store.SumAsync(bytes);
const split: Uint8Array[] = store.Split(bytes);
const echoed: Uint8Array = AgentApp.EchoThroughCore(bytes);
const asyncSum: Promise<number> = AgentApp.SumThroughCoreAsync(bytes);
const sameStore: AgentCore.ByteStore | null = AgentApp.EchoCoreStore(store);
const readonly: AgentCore.ReadOnlyByteStore | null = AgentCore.AsReadOnlyStore(store);
const sameReadonly: AgentCore.ReadOnlyByteStore | null = AgentApp.EchoReadOnlyStore(readonly);
const readonlySum: number = AgentApp.ReadOnlyStoreSum(readonly);
const appOptions: AgentCore.Options = AgentApp.EchoCoreOptions(options);
const coreConfig: AgentCore.Config = AgentCore.EchoCoreConfig({ Value: 1 });
const appConfig: AgentApp.Config = AgentApp.EchoAppConfig({ Value: 2 });
const byteOrText: Uint8Array | string = AgentApp.ByteOrText(bytes);
const appMode: AgentCore.Mode = AgentApp.NextMode(mode);
const appCallback: number = AgentApp.InvokeCoreCallback(value => value * 2, 6);

class MyWorker extends AgentCore.Worker {
    constructor() {
        super();
    }
    override RunCore(input: number): number {
        return input + 1;
    }
}
const worker = new MyWorker();
const workerResult: number = AgentApp.RunCoreWorker(worker, 1);
worker.dispose();

const appStore = new AgentApp.AppByteStore();
appStore.Store = store;
const appStoreValue: AgentCore.ByteStore | null = appStore.Store;
const appStoreBytes: Uint8Array = appStore.ReadStore();
appStore.dispose();

const derivedStore = new AgentApp.DerivedByteStore();
const derivedAsBase: AgentCore.ByteStore = derivedStore;
const derivedBytes: Uint8Array = derivedStore.Data;
declare const readonlyDerived: AgentApp.ReadOnlyDerivedByteStore;
const readonlyDerivedBase: AgentCore.ReadOnlyByteStore = readonlyDerived;
derivedStore.dispose();
const derivedWorker = new AgentApp.AppWorker();
const workerAsInterface: AgentCore.Worker = derivedWorker;
derivedWorker.dispose();
store.dispose();

// @ts-expect-error upstream interface is abstract and cannot be constructed directly
new AgentCore.Worker();
// @ts-expect-error variant rejects boolean
AgentApp.ByteOrText(true);

void [sum, variant, list, mode, callbackResult, storeSum, split, echoed, asyncSum, sameStore,
    sameReadonly, readonlySum, appOptions, coreConfig, appConfig, byteOrText, appMode, appCallback,
    workerResult, appStoreValue, appStoreBytes, derivedAsBase, derivedBytes, readonlyDerivedBase,
    workerAsInterface];
