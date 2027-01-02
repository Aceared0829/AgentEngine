# Reflection TypeScript 绑定设计

[返回 Reflection 设计索引](Reflection.md)

> **状态：阶段一、二、三、D1 委托/事件、D2 异步/跨线程、D3 后端抽象/QuickJS-NG、Stage 6 QuickJS 生产化、Stage 7 类型能力与 Stage 8 跨模块反射/运行时互操作已实现。** 当前扫描器接受 `TSExport`、`TSReadOnly`、`TSReadWrite`、`TSName`、`TSSubclassable`、`TSOverride`，以及 `AGENT_DELEGATE` 上的 `TSEvent`、`AGENT_INTERFACE`，并生成 TypeScript 声明、ESM 入口和 N-API 适配代码；容器、`std::optional<T>`、`std::variant<Ts...>`、`Uint8Array` 二进制缓冲区、返回 `std::unique_ptr<T>` 的所有权转移、TypeScript 继承/虚函数重写、委托/事件、`TSAsync`/`ScriptDispatcher`/`TSThreadSafe`、`AGENT_INTERFACE` 抽象契约以及 QuickJS-NG 内嵌后端已实现。已实现范围与阶段边界见[实施阶段](#实施阶段)，CLI 能力见 [Reflection CLI 导出设计](ReflectionCLI.md)，构建流程见 [Reflection 构建与代码生成](ReflectionBuild.md)。

## 目标与范围

TypeScript 绑定以 Node.js 原生扩展（N-API）运行，与宿主 C++ 代码处于同一进程。每个启用 TS 导出的目标生成 TypeScript 类型声明（`.d.ts` 与 Node ESM 使用的 `.d.mts`）、C++ 适配代码（编译为 `.node` 扩展）和一层轻量的 ESM 入口。脚本通过 `import` 取得导出项，同步调用已导出的 C++ 函数、变量、类、枚举和结构体。

设计覆盖从 TypeScript 继承 C++ 类（`TSSubclassable`、`TSOverride`）与 `AGENT_INTERFACE` 抽象契约的完整契约。阶段一值导出与类句柄、阶段二容器/optional/所有权转移、阶段三继承与虚函数重写、Stage 7 二进制缓冲区/`std::variant`/`AGENT_INTERFACE` 与增量扫描缓存均已实现。D3 增加可选的 QuickJS-NG 内嵌后端，但默认宿主仍是 Node.js N-API。

不在本期范围：

- 浏览器、WASM 与 Node 特有 API（Buffer、Worker、Node 模块加载等）的完整兼容面。
- 跨进程传输；进程间会话由宿主接入方式另行设计。
- QuickJS 宿主未提供的网络和文件系统模块；共享验收套件不依赖这些能力。QuickJS 宿主自身提供 `console` 与单调时钟定时器。

## 导出声明

沿用现有基础宏上的标签，不新增专用宏。TypeScript 与 CLI 的导出权限分别声明：同一个函数可以只导向 TypeScript、只导向 CLI，或同时用于两者；两者共享同一份反射元数据。

| 声明 | 宏标签 | 含义 |
| --- | --- | --- |
| `AGENT_ENUM(TSExport[, TSName="..."])` | `TSExport`、`TSName` | 导出枚举类型与成员名称 |
| `AGENT_STRUCT(TSExport[, TSName="..."])` | `TSExport`、`TSName` | 按字段导出结构体，按值传递 |
| `AGENT_CLASS(TSExport[, TSSubclassable][, TSName="..."])` | `TSExport`、`TSSubclassable`、`TSName` | 导出类；`TSSubclassable` 允许 TS `extends` |
| `AGENT_INTERFACE(TSExport[, TSName="..."])` | `TSExport`、`TSName` | 导出纯虚抽象契约；TS 侧以 `abstract class` 提供并允许 `extends` |
| `AGENT_PROPERTY(TSExport, TSReadOnly[, TSName="..."])` / `AGENT_PROPERTY(TSExport, TSReadWrite[, TSName="..."])` | `TSExport` + 访问范围、`TSName` | 导出字段或命名空间变量；属性必须二选一 |
| `AGENT_FUNCTION(TSExport[, TSOverride][, TSName="..."])` | `TSExport`、`TSOverride`、`TSName` | 导出函数或方法；`TSOverride` 开放虚函数重写 |
| `AGENT_CONSTRUCTOR(TSExport)` | `TSExport` | 开放该构造重载给 TS |

`TSExport` 表达对 TypeScript 可见，`TSReadOnly` 和 `TSReadWrite` 表达属性访问范围，`TSSubclassable` 单独开放继承，`TSOverride` 单独开放重写，`TSName` 与其他标签一样是宏标签，可覆盖枚举、结构体、类、属性、函数和方法的 TS 侧名称。例如 `AGENT_FUNCTION(TSExport, TSName="importAsset")` 把 C++ 函数以 `importAsset` 导出到 TS。类型和成员各自标注导出范围。

`AGENT_CONSTRUCTOR(TSExport)` 按重载开放构造。public 构造允许 TS 直接 `new`，也允许 TS 派生类 `super(...)`；protected 构造仅允许 TS 派生类 `super(...)`，且仅对 `TSSubclassable` 类开放；private 构造在生成期拒绝。同一 `TSSubclassable` 类同时导出 public 与 protected 构造时，TypeScript 无法表达混合构造访问性，绑定保守地将整组构造按 protected 发布；直接 `new` 被拒绝，派生类 `super(...)` 仍可使用。析构路径由绑定按类型生成。

生成期诊断以下冲突并给出来源位置：`TSReadWrite` 用于原生只读或 `const` 字段、`TSOverride` 用于非虚或 `final` 方法或非 `TSSubclassable` 类、`TSSubclassable` 用于 `final` 类、同一作用域内重名导出、无法映射的签名，以及缺少 `TSName` 的同名重载。

C++ 名称保留。C++ 命名空间映射为嵌套的 JS 对象（例如 `Demo.Mode`），全局作用域的声明直接作为模块导出。同一作用域内的同名重载必须用 `TSName` 给出不同名称。

命名空间变量按访问能力导出：`constexpr` 变量导出为模块常量（示例中的 `DefaultTimeoutMs`）；其余变量导出为 `Get<Name>()` / `Set<Name>(value)` 访问函数（`<Name>` 为 TS 侧名称首字母大写，例如 `counter` 对应 `GetCounter`；`TSName` 可覆盖），只读变量仅提供 getter。这样 ESM 静态绑定不会与实际原生值脱节。静态字段和静态方法挂在类构造函数对象上。

## 委托与事件（D1）

`AGENT_DELEGATE` 标记一个 `using` 别名，支持 `TDelegate<R(Args...)>` 和 `TMulticastDelegate<void(Args...)>`；`TSExport` 允许导出到 TS，`TSEvent` 只允许多播委托且必须同时有 `TSExport`，TS 侧只暴露 `add`/`remove`/`isBound`。委托别名在 `.d.ts`/`.d.mts` 中生成 `export type`，例如：

```ts
export type FOnPing = EventDelegate<(arg0: number) => void>;
export type FTransform = Delegate<(arg0: number) => number>;
```

每个生成模块还始终导出以下运行时类：

- `DelegateHandle implements Disposable`：`readonly isValid`、`dispose()`、`[Symbol.dispose]()`；`dispose()` 等价于从原委托 `remove`，可重复调用，宿主对象销毁或 `clear()` 后 `isValid` 为 false。
- `Delegate<F>`：`bind(fn)`、`unbind()`、`isBound`、`execute(...)`、`executeIfBound(...)`；未绑定执行抛出 `AgentError`，`executeIfBound` 返回 `undefined`（void 委托返回是否执行）。
- `MulticastDelegate<F>`：`add(fn)`、`remove(handle)`、`clear()`、`isBound`、`broadcast(...)`。
- `EventDelegate<F>`：`add(fn)`、`remove(handle)`、`isBound`，不暴露 `broadcast`。

C++ 函数参数为单播/多播委托类型时，TS 可以直接传函数字面量，也可以传已有的 `Delegate`/`MulticastDelegate` 包装对象；绑定在调用前创建临时 delegate state，参数按值/const 引用传递。`bind`/`add` 期间 N-API 强引用 JS 回调；`remove`/`unbind`/`clear` 或 C++ 委托析构立即释放。同步单播中的 JS 异常转为 `Interop::Error`/`AgentError`；多播广播清理 pending exception、调用错误处理器并继续通知剩余监听者。多播从非 JS 线程广播时按值快照参数并 `Post` 到 JS 线程；单播/虚回派只有显式 `TSThreadSafe` 才用 `InvokeSync`，未标注的跨线程调用抛 `INTERNAL_ERROR`。

## 五个宏的用法示例

以下示例演示定稿后的写法。`AssetImportTask` 开放继承；protected 构造通过 `AGENT_CONSTRUCTOR(TSExport)` 开放给 TS 派生类的 `super()`。

```cpp
#include <cstdint>
#include <string>

AGENT_ENUM(TSExport)
enum class AssetKind : std::uint8_t
{
    Texture,
    Mesh,
};

AGENT_STRUCT(TSExport)
struct ImportOptions
{
    AGENT_PROPERTY(TSExport, TSReadWrite)
    std::string Destination;

    AGENT_PROPERTY(TSExport, TSReadWrite)
    AssetKind Kind = AssetKind::Texture;
};

AGENT_PROPERTY(TSExport, TSReadOnly)
inline constexpr std::uint32_t DefaultTimeoutMs = 1000;

AGENT_CLASS(TSExport, TSSubclassable)
class AssetImportTask
{
public:
    virtual ~AssetImportTask() = default;

    AGENT_PROPERTY(TSExport, TSReadOnly)
    std::string Name;

    AGENT_PROPERTY(TSExport, TSReadWrite)
    std::uint32_t TimeoutMs = DefaultTimeoutMs;

    AGENT_FUNCTION(TSExport)
    bool Execute(const ImportOptions& Options);

    AGENT_FUNCTION(TSExport)
    virtual std::string GetStatus() const final;

    AGENT_FUNCTION(TSExport, TSOverride)
    virtual bool Run(const ImportOptions& Options);

protected:
    AGENT_CONSTRUCTOR(TSExport)
    AssetImportTask() = default;
};

AGENT_FUNCTION(TSExport)
ImportOptions NormalizeImportOptions(const ImportOptions& Options);
```

生成绑定保留 C++ 名称，以示例模块 `./asset-bindings` 提供运行时导出，TypeScript 可以这样使用。

```ts
import {
    AssetImportTask,
    AssetKind,
    DefaultTimeoutMs,
    NormalizeImportOptions,
} from "./asset-bindings.mjs";
import type { ImportOptions } from "./asset-bindings.mjs";

class TextureImportTask extends AssetImportTask {
    constructor() {
        super();
        this.TimeoutMs = DefaultTimeoutMs * 2;
    }

    override Run(options: ImportOptions): boolean {
        if (options.Kind !== AssetKind.Texture) {
            return false;
        }
        return super.Run(options);
    }
}

const task = new TextureImportTask();
const options = NormalizeImportOptions({
    Destination: "assets/textures",
    Kind: AssetKind.Texture,
});
const imported = task.Execute(options);
console.log(task.Name, task.GetStatus(), imported);
```

`Name` 在脚本侧为只读属性，`TimeoutMs` 的读写通过绑定访问原生实例。`DefaultTimeoutMs` 作为只读模块导出供脚本读取。`ImportOptions` 按值转换，TypeScript 用对象字面量传入，无需创建原生对象句柄。每个属性的写权限仍受原生声明约束，例如 `const` 字段无法通过选项开放写入。

## 类型映射

| C++ 类型 | TypeScript 类型 | 说明 |
| --- | --- | --- |
| `bool` | `boolean` | |
| 8/16/32 位整数（含 `char`、`wchar_t`，按目标宽度与符号性） | `number` | 调用时按目标类型检查范围，越界抛错 |
| 64 位整数（`long long`、`unsigned long long`、64 位 `long`） | `bigint` | 保留完整精度 |
| `float`、`double` | `number` | |
| `long double` | `number` | 按 `double` 精度传递；超出 `double` 范围的有限值抛错 |
| `std::string`、`const std::string&` | `string` | 返回支持 `std::string` |
| 枚举 | 字符串联合与 const 对象 | 见下文 |
| 结构体（`AGENT_STRUCT`） | 普通对象类型 | 按值复制，见下文 |
| 容器 | `T[]`、`Map`、`Set` | 按值复制，见下文 |
| 类（`AGENT_CLASS`） | 包装对象 | 原生对象句柄，见所有权一节 |
| `void` | `void` | |
| `std::expected<T, std::string>` | `T` | 失败抛 `AgentError`，见错误一节 |
| `std::optional<T>` | `T \| undefined` | `std::nullopt` 映射为 `undefined` |
| `std::variant<Ts...>` | `T1 \| T2 \| ...` | `std::monostate` 映射为 `undefined`；见 variant 一节 |
| `AgentEngine::FByteBuffer`、`std::vector<std::byte>` | `Uint8Array` | 按值复制；与 `std::vector<std::uint8_t>` 的 `number[]` 语义分离 |
| `std::span<const std::byte>`（输入参数） | `Uint8Array` | 调用期深拷贝保活，detached `ArrayBuffer` 拒绝；虚回派拷贝为 Uint8Array |
| `std::unique_ptr<T>`（返回值） | `T \| null` | 所有权转给 TS；空指针映射为 `null`，仅自由函数/静态成员支持 |

不在表中的类型在生成期报告不支持。参数支持按值、`const&` 以及类对象的指针和引用；可写标量引用和右值引用暂不支持，在生成期诊断。返回标量、字符串和枚举的引用时按值复制；自由函数返回类指针或引用时得到借用包装，成员方法返回类引用在阶段一报告不支持，以避免现有反射结果存储复制对象。`const T*` / `const T&` 得到只读包装，只允许读取属性和调用常量方法。数值输入按目标类型检查范围，非有限值在输入边界拒绝；返回值按原生数值原样输出。

阶段一支持尾部原生默认实参，但只接受可安全重放的字面量；非字面量默认表达式在生成期报告不支持。省略实参时由生成适配器补入字面量，方法与构造函数继续通过 `TypeRegistry` 的原生默认参数路径调用。类引用成员字段在阶段一明确拒绝，以避免借用反射结果临时副本；类指针和类值字段不受影响。阶段二允许 `std::optional<T>` 作为参数、返回值、结构体字段、类属性和静态值；`unique_ptr<T>` 只允许作为自由函数或静态成员返回值，实例方法返回、参数和字段中的 `unique_ptr` 在生成期报告不支持。容器/optional 的非 const 引用参数在生成期报告不支持，按值或 `const&` 传递。

### 枚举

```ts
export const AssetKind = {
    Texture: "Texture",
    Mesh: "Mesh",
} as const;
export type AssetKind = (typeof AssetKind)[keyof typeof AssetKind];
```

枚举按名称映射：输入接受任一已登记名称（含同值别名），未知名称抛错；输出使用源码中第一个名称。名称映射与反射的按名称转换一致，也避免底层数值超出 JS 精确范围。数值成员不导出。

### 结构体

结构体按值复制：TS 传对象字面量，绑定逐字段转换为原生结构体；返回值按字段读出为普通对象。字段沿用 C++ 名称，只读字段在 TS 类型中为 `readonly`。输入要求提供所有导出字段；缺失、未知字段或类型不符在调用前抛错。嵌套结构体和容器按同样规则递归转换。结构体按值传递，不共享原生身份。阶段一使用 C++20 指定初始化构造聚合结构体，未导出字段按原生默认初始化或值初始化处理；非聚合结构体在生成期报告不支持。

### 容器

`std::vector<T>`、`std::deque<T>`、`std::list<T>` → `T[]`；`std::array<T, N>` → `T[]` 且长度固定为 `N`；`std::map<K, V>`、`std::unordered_map<K, V>` → `Map<K, V>`；`std::set<T>`、`std::unordered_set<T>` → `Set<T>`。跨语言边界按值复制，不提供指向原生容器的实时视图。无序容器的顺序由原生遍历顺序决定。键和值需可复制并可按类型映射。容器可嵌套并用于参数、返回值、聚合结构体字段、类属性和静态值；类指针元素映射为可空的包装对象。输入必须是当前 Node realm 的数组、`Map` 或 `Set`；定长数组长度不符、元素类型错误在调用前抛错。`std::unique_ptr` 不能作为容器/optional 的元素。

### 二进制缓冲区（Uint8Array）

`AgentEngine::FByteBuffer` 与 `std::vector<std::byte>` 映射为 TS `Uint8Array`，`std::span<const std::byte>` 仅作为输入参数映射为 `Uint8Array`。`std::vector<std::uint8_t>` 保持 `number[]`，避免破坏既有数值序列绑定。后端无关 `ValueDescriptor` 新增 `ValueKind::Bytes`，Node 与 QuickJS 双后端统一走 N-API `TypedArray`。

- 同步与 `TSAsync` 的 `std::span<const std::byte>` 参数都在参数转换期深拷贝到 `FByteBuffer`，由 `ConvertedArguments` 保活至原生调用结束，避免后续参数 getter、重入回派或 GC 使原 ArrayBuffer 失效。
- 跨线程委托/代理快照会深拷贝顶层 span，不允许裸 `std::span` 逃逸到工作线程或 `Post` 队列。
- 虚回派/委托回派把 C++ span 拷贝成新的 JS Uint8Array，脚本可安全持有或修改；C++ 原缓冲区不受影响。
- 拥有型 `FByteBuffer`/`std::vector<std::byte>` 参数和返回值按值复制；非 `Uint8Array` 输入或 detached `ArrayBuffer` 在边界抛 `INVALID_VALUE`（Node 与 QuickJS 一致）。

### std::variant 联合类型

`std::variant<Ts...>` 映射为 TS 联合类型 `T1 | T2 | ...`，`std::monostate` 映射为 `undefined`。支持参数、返回值、结构体字段、类属性、容器/optional 嵌套与静态值。生成器为每个 variant 登记 `ValueKind::Variant` 描述符（alternative 的 `ValueRef`、构造、索引读取与值读取回调）；N-API 在输入时按 alternative 顺序尝试转换，输出时按运行时索引取出并递归转换。

生成期严格校验 JS 运行时无法无歧义判别的组合，并追加稳定诊断码：

- `AHT3017`：variant alternatives 在 JS 运行时类别上重叠（多个 `number`、多个 `bigint`、`string` 与枚举、多个结构体/类对象、多个数组/Map/Set/Uint8Array/函数、多个 `undefined` 等）。
- `AHT3018`：不支持的 alternative（`void`、span 视图、`std::expected`、`std::unique_ptr`、委托等）。
- 合法的 `number`/`string`/`bigint`/`boolean`/`null`/`undefined` 等类别可并存；class handle 与数值等可区分类别可并存。
- 探测候选时只吞掉 `INVALID_VALUE`；`DISPOSED_OBJECT` 与待决 JS 异常直接传播，不会带着未清理异常继续尝试下一候选。空结构体只匹配普通对象，不接受空数组、`Map`、`Set` 或 `Uint8Array(0)`。

### AGENT_INTERFACE 抽象契约

`AGENT_INTERFACE(TSExport[, TSName="..."])` 作为严格纯虚抽象契约基类：静态校验禁止非静态数据成员、要求可访问虚析构（允许从接口基类继承隐式虚析构）、要求所有非静态方法为纯虚，并拒绝直接 `new`；基类含数据成员或非纯虚方法、或纯虚方法未导出时同样拒绝。导出纯虚方法自动具备 `TSOverride` 语义；TS 声明生成 `export abstract class`，构造统一为 protected，派生类通过 `extends` 实现。接口显式导出的 protected 构造会原样保留；只有 C++ 侧没有任何显式构造且存在可用默认构造时才合成受保护默认构造，代理也只调用实际存在的构造。

接口复用现有 `TSSubclassable`/`ProxyState`/`ActiveGuard`/`BorrowScope` 生命周期防护：TS 派生对象关联原生代理，C++ 虚调用回派到 JS 实现；未实现纯虚方法在构造前拒绝；回派期间 dispose 被拒绝，释放后访问抛 `DISPOSED_OBJECT`。没有显式构造的接口生成受保护默认构造供 `super()` 使用，但原生工厂保持不可构造。

## 对象所有权与生命周期

所有权随创建方：

- **TS 创建。** 通过 `AGENT_CONSTRUCTOR(TSExport)` 的构造函数 `new` 出的实例由 JS 包装对象持有。包装对象提供 `dispose()`，并支持 `using`（`Symbol.dispose`）。消费方 TypeScript 配置需包含 `ESNext.Disposable`（或更高的 ES lib）；主动释放后再次访问抛 `DisposedError`；未主动释放时由 GC 终结器在对象回收时销毁实例。销毁使用生成代码中的具体类型删除器。
- **C++ 或宿主创建。** 实例归 C++ 或宿主所有，TS 持有借用包装。借用包装在宿主保证的存活期内有效；宿主销毁对象后继续访问属于未定义行为，绑定不检测。
- **所有权转移。** 返回 `std::unique_ptr<T>` 的自由函数或静态成员把所有权转给 TS 包装对象；空指针返回 `null`。包装的 `dispose()` 或 GC 终结器销毁实例。实例方法返回 `unique_ptr` 在阶段二生成期报告不支持。

TS 创建的实例可以作为指针或引用参数传回 C++，与 C++ 实例交互；调用期间 C++ 借用该实例。C++ 若要在调用结束后继续持有，需由宿主保证 JS 包装不被回收；v1 不提供额外的引用计数接口。

同一原生对象在同一注册表内按地址、类型和访问视图保持一个 JS 包装，因此同视图的 `===` 反映对象身份。可变与只读视图使用不同包装，避免常量引用绕过只读约束；包装释放后移除对应条目。`dispose()` 可重复调用，释放后访问属性或方法会抛错；拥有型对象释放时会同时失效同一地址的只读视图与基类视图，避免留下悬空包装。

通过跨线程 `TSThreadSafe` 回派传入的类指针/引用参数使用独立的临时借用包装（不写入共享身份表），绑定 `BorrowScope` 有效期。该临时包装仅在本次回派有效，超时或回派结束后自动失效（后续访问抛 `DISPOSED_OBJECT`）；为防止悬空访问，临时借用包装禁止作为 `TSAsync` 接收者或参数（含容器、`optional` 与结构体字段），违反时抛 `INVALID_VALUE`。模块运行时的构造器、身份表与委托回调引用跟随 JS 环境清理钩子（`napi_add_env_cleanup_hook`）释放，导出对象 `exports` 被 GC 回收不会提前失效仍存活的函数或实例；原生包装在 `napi_unwrap` 与读取内部头前均先通过 `napi_type_tag` 校验归属。共享的 `EnvTypeHub` 以符号键保存带类型标签的 N-API external 句柄，不向脚本暴露 C++ 地址；读取前校验类型标签，最后参与环境释放时清除句柄。

## 调用与线程模型

- 普通调用在加载扩展的 JS 线程上同步执行；`TSAsync` 函数/方法返回 Promise，在 `napi_async_work` 工作线程执行 C++，完成时回 JS 线程 resolve/reject。
- C++ 在 JS 线程内调用被 TS 重写的虚函数时同步进入 JS；JS 重入 C++ 允许。
- 多播委托从非 JS 线程 `Broadcast` 时按值快照参数并通过 `ScriptDispatcher::Post` 投递到 JS 线程，不阻塞调用方；参数不能包含类句柄/裸指针。单播委托和 `TSOverride` 默认在非 JS 线程拒绝，只有显式 `TSThreadSafe` 才通过 `InvokeSync` 同步回派。
- `InvokeSync` 在 JS 线程内联执行，其他线程带超时等待；JS 线程不得同步等待调用方线程，否则返回可能的死锁错误。环境关闭时 `Post` 返回 false、`InvokeSync` 返回 `INTERNAL_ERROR`。
- 借用对象与宿主服务在调用期间必须有效；`TSAsync` 参数转换在 JS 线程同步完成，并为 JS 持有的对象（含容器、`optional` 与结构体字段内的类句柄）保留保活引用直至异步工作结束。跨线程回派传入的临时借用对象禁止逃逸到 `TSAsync` 调用，否则抛 `INVALID_VALUE`。
- 同步调用只在参数转换（可能执行 JS getter）全部完成后才进入 `BorrowScope` 活动计数，避免超时清理与 JS getter 重入形成循环等待。
- QuickJS 后端由 `Interop/QuickJS/Shim` 提供等价的 TSFN、async work、环境清理钩子与类型标签声明；事件循环按 `napi_env` 隔离为 `EnvEventLoop`，由 `PumpEnv` 驱动 `CallJs`/`Complete`。延迟求值的顶层 `await` 模块 Promise 由宿主持续追踪，拒绝后通过 `HasError()`/`LastError()` 上报；`LastError()` 保留 `error.stack`。宿主必须按 D3 宿主 API 循环驱动 `Pump`，否则异步完成不会执行。

## 运行时热路径

- 注册表在模块安装时解析原生类型、属性、方法和值描述符；N-API 回调直接持有解析结果，方法/属性调用不再重复递归查找反射表或构造临时查找集合。
- 常见标量在确认没有自定义描述符或原生类型覆盖时走快速转换路径；短参数列表使用栈上缓冲，超过内联容量才分配堆内存。
- 参数转换的错误上下文（参数名、字段名、容器下标/键）只在失败路径构造；`GetProperty`/`SetProperty`/`HasOwn` 对已 NUL 结尾的键走无分配快路径；N-API 容器转换不再为成功路径的每个元素构造下标记字符串。
- 脚本代理在创建时缓存基类原型引用和方法查找表；一次虚调用只读取一次 JS 方法属性，并与缓存的原型方法比较后决定回派或基类实现；纯虚构造检查仍使用同一解析规则。
- 生成的 TS 适配器在 `Required == 0` 时只输出 `Supplied > Total`，不再生成 `std::size_t < 0` 的恒假比较；CLI 生成代码在没有对象参数时不为未使用的 `Context` 形参命名。
- 容器、optional、结构体和对象句柄的转换仍保持递归语义；基准入口见 `Source/Tests/TypeScript/benchmark.mjs`，不作为 CTest 门槛。Stage 1 的实测数据见根 README。

## 错误传递

- `std::expected<T, std::string>` 失败时抛出 `AgentError`，携带 `code` 与 `message`；`std::expected<void, std::string>` 同样抛错。成功时返回 `T` 或 `void`。
- 参数转换失败、对象解析失败或调用约定错误抛出 `AgentError`，并携带字段或参数信息。
- C++ 异常在绑定边界捕获并转为 `AgentError`；异常不得跨越 N-API 帧。
- JS 重写虚函数抛出的异常在回派边界转为 C++ 异常（`std::runtime_error` 派生），由 C++ 调用方捕获；未捕获时按 C++ 规则终止。

错误码：`COMMAND_FAILED` 表示 `std::expected` 业务失败，`INVALID_VALUE` 表示参数或字段转换失败，`DISPOSED_OBJECT` 表示访问已释放对象，`INTERNAL_ERROR` 表示其他绑定或原生异常。错误消息尽量携带参数名、字段名或对象状态。

## 从 TypeScript 继承 C++ 类

`TSSubclassable` 类允许 TS `extends`；`TSOverride` 方法开放虚调用回派。

| 声明 | 开放给 TypeScript 的范围 |
| --- | --- |
| 类只有 `TSExport` | 可以使用宿主提供的实例和已导出的成员。直接构造和继承各自需要开放 |
| 类有 `TSExport, TSSubclassable` | 可以用 `extends` 派生。C++ 类须允许派生，且代理能访问受支持的构造和销毁路径。`final` 类无法开放继承 |
| 方法只有 `TSExport` | 可以从脚本调用。非虚方法、`final` 虚方法和普通虚方法均属于这一类 |
| 方法有 `TSExport, TSOverride` | 允许接收来自 C++ 的虚调用。方法须属于开放继承的类，是可重写的非 `final` 虚函数，并且参数和返回类型均可绑定 |

- TS 派生对象关联一个原生 C++ 代理实例。C++ 对 `TSOverride` 虚函数的调用（在 JS 线程上）分派到 JS 实现；`super.Method(...)` 直接调用基类原生实现，不再次分派。
- 开放继承的类须提供 TS 可用的构造与销毁路径：TS 派生类的 `super(...)` 调用 `AGENT_CONSTRUCTOR(TSExport)` 开放的构造（public 或 protected）；`final` 类不能 `TSSubclassable`，`final` 或非虚方法不能 `TSOverride`。
- 纯虚函数：开放继承的类若含纯虚的 `TSOverride` 方法，TS 派生类必须实现；绑定在创建原生代理前检查，缺失抛错。纯虚方法没有默认的 `super` 调用路径；脚本代理上的纯虚直接调用被拒绝，普通 C++ 具体派生对象经抽象基类包装时仍按虚分派。
- 析构与释放：代理随 TS 包装释放而销毁；回派期间调用当前代理的 `dispose()` 被拒绝，避免销毁活动代理；释放后访问抛 `DISPOSED_OBJECT`。参数转换可能重入脚本；转换期间已转换的对象和接收方保持存活，接收方在调用前重新校验，已释放则抛 `DISPOSED_OBJECT`。
- 脚本侧即使出现同名方法，也只有生成绑定明确开放的虚函数能接收原生分派。
- 抽象 `TSSubclassable` 类的导出构造按 protected 开放给派生类 `super()`；非 class 引用返回、non-throwing 异常规范、`std::expected` 和 `std::unique_ptr` 的 `TSOverride` 签名在生成期诊断；`noexcept(false)` 允许，`throw()` 与 `noexcept(true)` 同义，按 non-throwing 规范拒绝。

## 生成产物与构建接入

每个启用 TS 导出的目标生成：

- `<Module>.d.ts` 与 `<Module>.d.mts`：相同的类型声明、文档和 JSDoc（来自反射描述），分别服务传统解析与 Node ESM。
- 生成的 C++ 适配源码：注册入口 `Register<Module>TS(TsRegistry&)`，以及 N-API 类型转换与调用适配；与现有 CLI 注册入口并列。
- 轻量 ESM 入口：加载编译好的 `.node` 扩展并导出声明中的名称。

运行时在 `Runtime/Interop` 中拆成三个目标：

- `AgentEngine::Interop`：后端无关注册表、对象包装/身份表、值转换与错误类型，不依赖 Node/QuickJS 头文件；生成的 `*.ts.generated.cpp` 只链接此目标。
- `AgentEngine::InteropNAPI`：Node N-API 适配，供 `agent_add_typescript_module` 构建 `.node` 扩展。
- `AgentEngine::InteropQuickJS`：复用 N-API 适配源码，改用 QuickJS-NG 的 `node_api.h`、`Shim` 与 `Host`，链接 `qjs` 静态库。仅在 `AGENT_ENABLE_QUICKJS=ON` 时定义。

内核其他部分不依赖具体 JS 引擎头文件。

运行时内部实现按职责拆分：`Interop/NAPI/Common.cpp` 负责通用 N-API 值/属性/字符串/错误与参数读取，`EnvTypeHub.cpp` 负责跨模块类型中心与查找，`TypeHubRuntime.cpp` 负责 Runtime 类型快照和环境生命周期，`BorrowScope.cpp` 负责 external/module finalizer、借用作用域与调用准备；`Interop/QuickJS/Host.cpp` 负责公开宿主生命周期与全局访问，`HostModules.cpp` 负责模块和沙箱加载，`HostTimers.cpp` 与 `HostConsole.cpp` 分别负责定时器和 console。`HostInternal.h` 是私有实现头，不加入公共转发头。

CMake 侧在 `agent_enable_reflection` 上增加 `TS` 开关，开启后同一次扫描额外生成 `.d.ts`、C++ 适配源码和 ESM 入口；另提供 `agent_add_typescript_module` 把适配源码与宿主目标编成 `.node` 模块，并接收 Node 头文件目录。构建机需要 Node 头文件（`node_api.h`）和 `AgentEngine::InteropNAPI`，不依赖 node-gyp。宿主在自己的扩展初始化入口调用生成的注册入口，方式与 CLI 的显式汇总一致。Node 测试使用 Node 自带测试运行器（`node --test`）验证生成结果与调用行为；QuickJS 测试由 C++ 宿主测试导入挂载模块并驱动事件循环，不依赖 Node 进程。

## 异步与跨线程（D2）

- `AGENT_FUNCTION(TSExport, TSAsync)` 生成 `Promise<T>`；`void` 为 `Promise<void>`，`std::expected<T, std::string>` 为 `Promise<T>`。调用时 JS 线程同步完成参数转换/对象保活，C++ 在 `napi_async_work` 工作线程执行，完成时回 JS 线程 resolve；`std::expected` 失败或 C++ 异常 reject 为带 `code` 的 `AgentError`。`TSAsync` 支持自由函数、实例方法和静态方法，不能与 `TSOverride` 组合。
- `ScriptDispatcher` 位于 `Runtime/Interop`：`IsScriptThread`、`Post(MoveOnlyTask)`、`InvokeSync(Task)`；N-API 用 `napi_threadsafe_function` 实现，TSFN unref 不阻止 Node 退出，关闭阶段 drain/cancel 未执行任务，并在 `CallDispatcher` 收到空 `env` 时安全跳过已释放状态。QuickJS shim 以 `std::shared_ptr` 管理 TSFN/`EnvEventLoop` 生命周期，外部线程调用与 `ShutdownEnv` 并发时不会 UAF；清理钩子逐个取出执行，异步完成只对已排队且未交付的工作触发一次。`InvokeSync` 在 JS 线程内联，跨线程对排队与已开始执行均保持 5 秒超时保护；超时后 `ProxyState` 的活动计数仍由 JS 线程闭包持有至回调实际退出（`dispose()` 持续拒绝），临时借用包装通过 `BorrowScope` 失效（后续访问抛 `DISPOSED_OBJECT`）。
- 多播委托从非 JS 线程 `Broadcast` 时按值快照参数并 `Post`；生成期拒绝类句柄/裸指针参数。单播委托与 `TSOverride` 默认拒绝非 JS 线程，显式 `AGENT_DELEGATE(TSExport, TSThreadSafe)` / `AGENT_FUNCTION(TSExport, TSThreadSafe)` 启用 `InvokeSync`。`TSEvent` 可标记在委托别名或属性上，均禁止脚本外部 `broadcast` 与 `clear`。
- 跨线程多播的 JS 异常在 JS 线程清理 pending exception，并通过全局 `SetDelegateErrorHandler`/默认 stderr 上报；实例级错误处理器仍用于 JS 线程内的同步广播。`InvokeSync` 的死锁契约：调用线程阻塞等待 JS 线程；JS 线程不得同时同步等待调用方线程，否则超时返回错误。

## 跨模块反射与类型引用（Stage 8）

每个反射目标生成确定性的 `<Module>.reflection-meta.json`，列出导出的枚举/结构体/类/接口/委托、原生名、TS 路径、只读视图路径与委托函数字面量类型。下游通过 `AgentHeaderTool --import-meta <Path>` 与 `--ts-import <Module>=<Specifier>` 识别上游类型/委托为外部引用：扫描器使用上游 TS 路径与函数字面量联合类型，不重复生成上游定义，`.d.ts`/`.d.mts` 顶部按确定顺序生成模块命名空间别名导入（`import type * as <Module> from "..."`），并收集委托函数字面量中引用的其他上游命名空间；同根命名空间或双上游同名命名空间通过别名区分，不会触发 TS2440/TS2300。委托的 `functionLiteralTsType` 使用模块限定全路径，下游不会因命名空间剥离报 TS2304。`CMake/Reflection.cmake` 的 `agent_enable_reflection(... DEPENDS <UpstreamTarget>...)` 自动传递上游 metadata 与依赖（含 `C -> B -> A` 的传递元数据），并在未提供 `TS_IMPORT_MAP` 时计算相对上游 `.mjs` 的导入路径；可用 `TS_EXPORT_DIR` 指定最终导出目录，上游 `agent_add_typescript_module(... EXPORT_DIR ...)` 会登记导出 `.mjs` 供下游计算。

运行时支持两种装配模式：

- **统一 Registry 聚合**：按依赖顺序对同一个 `Registry` 调用多个 `Register<Module>TS`，再统一 `Export`；类型解析、值描述符、委托描述符与对象身份表共享。
- **同环境多模块独立挂载**：同一 JS 环境（Node 同一环境中的多个 `.node` 扩展，或 QuickJS 同一 `Host` 的多个 `MountModule`）由 N-API 内部层通过带类型标签的 external 句柄共享 `EnvTypeHub`，合并各模块类型/描述符/委托并共享对象身份表；合并按模块隔离导出名，允许不同模块导出同名 TS 类型，反射-only 类型与导出类型的合并顺序不影响结果，合并失败不会污染 Hub。Hub 类型使用不可变快照（COW 替换并保留历史快照），`TSAsync` 工作线程持有派发时的快照；身份表由独立互斥保护，`WrapObject` 使用创建包装的 env 读取弱引用，构造器与只读视图跨模块保持一致。每个参与的 env 注册 cleanup hook，清理时不调用 JS 函数。模块挂载创建命名空间时直接记录对象并为其附加取消构造器，不枚举导出或读取属性，因此尚未被脚本访问的静态属性 getter 不会在挂载期间执行，其抛错也不会导致 `MountModule` 失败。

`Source/Tests/CrossModule/` 以上游 `AgentCoreModule`（导出 `FByteBuffer`/`FCancellationSource` 封装、接口、枚举、结构体、委托）和下游 `AgentAppModule`（通过 `DEPENDS` 引用上游函数/方法/`TSAsync`/容器/`variant`/`AGENT_INTERFACE`/继承）验证两种装配模式、`===` 身份、只读视图、原生派生类/接口、下游容器与 NodeNext 声明编译。

## 后端抽象与 QuickJS-NG（D3）

- 三个目标：`AgentEngine::Interop`（后端无关核心）、`AgentEngine::InteropNAPI`（Node 后端）、`AgentEngine::InteropQuickJS`（QuickJS-NG 后端）。生成代码只链接核心目标，`Registry.h` 与 `*.ts.generated.cpp` 不包含 `<node_api.h>` 或 QuickJS 头文件。
- QuickJS 后端复用 N-API 适配源码，编译时包含 QuickJS 的 `node_api.h`；`Interop/QuickJS/Shim.h/.cpp` 补齐 QuickJS 缺失的 `napi_threadsafe_function` 与 `napi_async_work`，事件循环按 `napi_env` 隔离，`napi_async_work` 由 `Core::FThreadPool` 执行，关闭时等待任务并以 `napi_cancelled` 完成回调。每次回调前打开 N-API handle scope，保证 `napi_resolve_deferred` 等接口可以创建 `napi_value`。
- 内嵌宿主 `AgentEngine::Interop::QuickJS::Host`：`HostOptions` 可注入线程池、日志器/Sink、worker 数与内存/栈上限；`MountModule(name, Registry)` 把 `Interop::Export` 的结果注册为 C 模块和 `globalThis[name]`，同一 Host 可挂载多个模块；模块加载器优先原生模块，其次 `RegisterVirtualModule` 的内存 VFS，最后 `AddSearchRoot` 的沙箱根目录，规范化 `./`/`../` 并拒绝越界。`ExecuteModule(source, name)` 以 ESM 执行源码；`Tick`/`Pump` 处理定时器、shim 事件与 `JS_ExecutePendingJob`；`NextTimerDelay()` 查询下一个定时器；`Reset()` 销毁并重建 `JSRuntime`/上下文后重新挂载模块，旧会话 job 不会泄漏到新会话；`ReadGlobalString`/`ReadGlobalBool` 读取结果；`CollectGarbage`、`HasError`、`LastError` 提供诊断。
- 内嵌 `console.{debug,log,info,warn,error}` 桥接到 `Core::FLogger`/`FLogSink`；`setTimeout`/`clearTimeout`/`setInterval`/`clearInterval` 使用单调时钟并由 `Tick`/`Pump` 推进，宿主销毁或 `Reset()` 时释放全部定时器回调引用。
- 共享验收 `Source/Tests/Interop/shared-acceptance.mjs` 不依赖 Node 模块或定时器，Node 与 QuickJS 后端执行同一套函数、结构体、容器、类句柄、继承、委托/事件、`TSAsync`、跨线程多播、`TSThreadSafe`、`Uint8Array`、`std::variant` 与 `AGENT_INTERFACE` 用例。QuickJS 测试由 C++ 宿主导入挂载模块并循环 `Pump`，不启动 Node；另覆盖多 Host 隔离/并发、异步压力、VFS/沙箱与越界拒绝、`console`、定时器、热重载和异常栈。
- 边界：宿主销毁前仍须让持有原生回调的外部线程停止进入脚本；关闭后 `napi_call_threadsafe_function` 返回 `napi_closing`。QuickJS 的 N-API 不是 Node 的完整实现，Node 特有 API 不在承诺范围。

## 实施阶段

1. **阶段一：值导出与类句柄（已实现）。** 扫描器接受 TS 选项并诊断；生成 `.d.ts`、C++ 适配源码和 ESM 入口；`AgentEngine::Interop` 提供注册表、转换、错误映射与 N-API 适配；支持函数、成员方法、静态成员、属性、public 构造函数、枚举、结构体、标量/字符串/类句柄参数与返回，以及 `std::expected<T, std::string>` 抛错。验收 fixture 覆盖 `TSName`、默认参数、错误码、枚举、结构体、类构造、引用写回、只读视图、宽整数与释放行为。
2. **阶段二：容器与所有权转移（已实现）。** 容器按值映射为数组、`Map`、`Set`，支持嵌套容器、类指针元素、聚合结构体字段、类属性和静态值；`std::optional<T>` 映射为 `T | undefined`；返回 `std::unique_ptr<T>` 的自由函数/静态成员把所有权转给 TS，空指针映射为 `null`。生成器注册递归 `ValueDescriptor`，N-API 按描述递归转换；实例方法 `unique_ptr` 返回、`unique_ptr` 参数/字段和容器/optional 中的 `unique_ptr` 在生成期诊断。验收覆盖 Node 运行与 NodeNext 声明编译。
3. **阶段三：继承与重写（已实现）。** `TSSubclassable` 类生成 C++ 代理；`TSOverride` 虚函数通过 `ProxyState` 回派到 JS，`super.Method(...)` 通过生成的非虚基类调用执行原生实现，纯虚方法在创建代理前检查 JS 派生类是否实现；JS 异常在回派边界清空 pending exception 并转为 `Interop::Error`/`std::runtime_error`，再由 N-API 边界转为 JS Error。代理由 JS 包装持有，`dispose()`/GC 释放；回派期间 dispose 被拒绝。non-throwing 异常规范、非 class 引用返回、`std::expected`、`std::unique_ptr` 的 `TSOverride` 签名在生成期诊断；`noexcept(false)` 允许，`throw()`/`noexcept(true)` 拒绝；跨线程回派由 D2 的显式 `TSThreadSafe` 开放。

4. **D1：委托与事件（已实现）。** `FDelegateHandle`/`TDelegate`/`TMulticastDelegate`、`AGENT_DELEGATE`/`TSEvent`、`Delegate`/`MulticastDelegate`/`EventDelegate` 运行时类、函数字面量隐式委托参数、句柄与宿主生命周期、异常隔离和 N-API 强引用释放；原生 C++ 测试、Node 委托测试、GC/Worker 与 NodeNext 声明检查通过。

5. **D2：调度与异步（已实现）。** `ScriptDispatcher`、N-API TSFN、`TSAsync` Promise（自由函数/实例方法/静态方法）、跨线程多播参数快照、`TSThreadSafe` 单播/`TSOverride` 同步回派、Worker/环境关闭竞态测试通过。

6. **D3：后端抽象与 QuickJS-NG（已实现）。** 拆分 `Interop` 核心/NAPI/QuickJS 目标，增加 `AGENT_ENABLE_QUICKJS`、QuickJS-NG 宿主 API、缺失的 TSFN/async work shim，以及 Node/QuickJS 共享验收套件。QuickJS 测试在 C++ 宿主中驱动事件循环，不依赖 Node 进程。

7. **Stage 6：QuickJS-NG 生产化（已实现）。** `Shim` 事件循环按 `napi_env` 隔离，异步工作由 `Core::FThreadPool` 执行；`HostOptions` 支持线程池/日志/资源上限注入；模块加载器支持原生模块、内存 VFS 与沙箱搜索根并拒绝路径穿越；注入 `console` 与单调时钟定时器；支持 `NextTimerDelay()`、`Reset()` 热重载、`LastError()` 完整异常栈以及多 Host 隔离/并发测试。

8. **Stage 7：数据类型与语言能力（已实现）。** 新增 `Uint8Array` 二进制缓冲区（`FByteBuffer`/`std::vector<std::byte>`/`std::span<const std::byte>`）、`std::variant` 联合类型与运行时类别重叠诊断、`AGENT_INTERFACE` 纯虚抽象契约，以及按入口头/编译器参数/依赖内容哈希/工具指纹/Overlay 指纹/`__has_include` 探测点的 v3 单头增量扫描缓存（`--cache-dir`），失败结果不缓存，`--body` 旧 `.generated.h` 不参与依赖哈希。

9. **Stage 8：跨模块反射与 TS 类型引用（已实现）。** 生成 `<Module>.reflection-meta.json`，支持 `--import-meta`/`--ts-import` 外部引用与模块命名空间别名导入；CMake `DEPENDS`/`TS_IMPORT_MAP` 串联上游元数据与路径（含传递依赖）；N-API `EnvTypeHub` 支持统一 `Registry` 聚合与同环境多模块独立挂载，使用不可变类型快照，共享类型解析、对象身份与只读视图，释放拥有型对象时失效同地址兄弟视图；Core/App 跨模块双后端与 NodeNext 验收通过。

暂缓：Node 特有 API 与浏览器/WASM 宿主。


## 取消令牌

`AgentEngine::FCancellationToken` 按值或 `const` 引用是 TS 的一等参数，可以带默认值 `= {}`。它不能作为结构体字段、类属性、返回值、`TSOverride` 或容器元素，这些位置报告 `AHT3020`。跨模块 metadata 把它记成内置原语。

生成声明导出 `AbortSignalLike`、`CancellationToken`、`CancellationSource` 和 `CancellationInput`。`CancellationSource` 提供 `dispose()` 与 `[Symbol.dispose]()`。带取消参数的 `TSAsync` 函数接受可选 `CancellationInput`。Node 与 QuickJS 共用同一套桥：原生令牌直接借用，鸭子类型 `AbortSignal` 通过临时 `FCancellationSource` 转发。该 source 由异步状态持有到 worker 完成之后，再移除 `abort` 监听器并销毁，避免析构提前取消，也避免在长寿命 signal 上泄漏监听器。取消错误码是 `CANCELLED`。环境关闭和 QuickJS `Host::Reset()` 会取消仍在运行的桥接源。
