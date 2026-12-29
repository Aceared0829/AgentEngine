# Reflection TypeScript 绑定设计

[返回 Reflection 设计索引](Reflection.md)

> **状态：未实现，暂不在当前范围。** 本篇完整保留早期设计草案，用于后续讨论。当前扫描器不接受下文示例中的 `TSExport`、`TSReadOnly`、`TSReadWrite`、`TSSubclassable` 或 `TSOverride` 选项，也不会生成 TypeScript 声明或可执行绑定。当前可用能力见 [Reflection CLI 导出设计](ReflectionCLI.md) 和 [Reflection 构建与代码生成](ReflectionBuild.md)。

## TypeScript 导出

草案中，TypeScript 与 CLI 的导出权限分别声明。同一个函数可以只导向 TypeScript、只导向 CLI，或同时用于两者。TypeScript 绑定计划从五个基础宏对应的声明中收集导出项；这些选项拼写和实现均未确定，当前不可用。若未来实现，生成阶段需要解析导出签名引用的类型，并验证这些类型有可用的 TypeScript 表示或转换方式。

| C++ 声明 | TypeScript 使用方式 | 反射需要记录的信息 |
| --- | --- | --- |
| 函数与方法 | 调用绑定提供的函数或对象方法，读取结果 | 参数、返回类型、所属类型和调用入口 |
| 变量与字段 | 按声明的访问能力读取或写入，通过生成的访问入口操作原生值 | 类型、所属范围、只读或可写属性 |
| 类 | 根据开放范围构造、持有对象实例、调用成员，或用 `extends` 派生 | 构造入口、可见成员、基类、允许覆盖的虚函数 |
| 枚举 | 使用导出的枚举类型和可在运行时访问的成员值 | 枚举名、底层类型、成员名和实际数值 |
| 结构体 | 传递或接收按字段映射的值 | 字段名称、类型和读写规则 |

生成器需要同时考虑 **TypeScript 类型声明**和**可执行绑定**。类型声明可输出为 `.d.ts`，包含可导出的签名、类型和文档。可执行绑定则需要提供 JavaScript 侧可调用的入口和 C++ 侧适配代码。TypeScript 使用的 JavaScript 宿主、模块加载方式，以及数值、字符串和容器的映射规则还需定稿。对象和结构体通过绑定定义的方式传递，C++ 对象布局留在原生侧。

### 五个宏的用法示例

以下选项名仅用于讨论语义，是未实现草案，当前扫描器不接受。示例以 `TSExport` 表达对 TypeScript 可见，以 `TSReadOnly` 和 `TSReadWrite` 表达属性访问范围。类用 `TSSubclassable` 单独开放继承，虚函数用 `TSOverride` 单独开放重写。类型和成员各自标注导出范围。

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
    AssetImportTask() = default;
};

AGENT_FUNCTION(TSExport)
ImportOptions NormalizeImportOptions(const ImportOptions& Options);
```

假设生成绑定保留 C++ 名称，并以示例模块 `./asset-bindings` 提供运行时导出，TypeScript 可以这样使用。

```ts
import {
    AssetImportTask,
    AssetKind,
    DefaultTimeoutMs,
    NormalizeImportOptions,
} from "./asset-bindings";
import type { ImportOptions } from "./asset-bindings";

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

`Name` 在脚本侧为只读属性，`TimeoutMs` 的读写通过绑定访问原生实例。`DefaultTimeoutMs` 作为只读模块导出供脚本读取。`ImportOptions` 在此例中按值转换，TypeScript 可用对象字面量传入，无需创建原生对象句柄。每个属性的写权限仍受原生声明约束，例如 `const` 字段无法通过选项开放写入。

### 从 TypeScript 继承 C++ 类

继承需要双向调用。TypeScript 派生对象关联一个原生 C++ 代理实例。上例假定 C++ 的 `Execute` 内部虚调用 `Run`。此时代理会把 `Run` 分派给 `TextureImportTask.Run`。示例中的 `super.Run(options)` 表示通过绑定直接调用 `AssetImportTask::Run` 的原生实现，以免再次分派回脚本重写。

| 声明 | 开放给 TypeScript 的范围 |
| --- | --- |
| 类只有 `TSExport` | 可以使用宿主提供的实例和已导出的成员。直接构造和继承各自需要开放 |
| 类有 `TSExport, TSSubclassable` | 可以用 `extends` 派生。C++ 类须允许派生，且代理能访问受支持的构造和销毁路径。`final` 类无法开放继承 |
| 方法只有 `TSExport` | 可以从脚本调用。上例的非虚方法 `Execute` 和 `final` 虚方法 `GetStatus` 均属于这一类 |
| 方法有 `TSExport, TSOverride` | 允许接收来自 C++ 的虚调用。方法须属于开放继承的类，是可重写的非 `final` 虚函数，并且参数和返回类型均可绑定 |

若开放的是纯虚函数，草案要求 TypeScript 派生类提供实现，绑定在创建原生代理前检查必需方法。纯虚入口不提供示例中那样的默认 `super` 调用路径。生成工具应诊断对 `final` 类开放继承、对非虚或 `final` 方法开放重写等冲突。脚本侧即使出现同名方法，也只有生成绑定明确开放的虚函数能接收原生分派。

构造与销毁时机、脚本与原生对象的所有权、默认基类实现的调用入口，以及跨线程进入脚本时的调度和错误传递，仍需单独定稿。
