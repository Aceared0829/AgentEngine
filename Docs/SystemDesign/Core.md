# Core 基础原语

`Source/Runtime/Core/` 只依赖 C++23 与 STL，向宿主和其他运行时模块提供领域无关的基础设施。公开头通过 `Source/Runtime/CMakeLists.txt` 转发为 `<AgentEngine/Core/...>`。

## 取消

`<AgentEngine/Core/Async/Cancellation.h>` 提供 `FCancellationSource` 与 `FCancellationToken`。

- 令牌是可复制的值语义对象，所有副本共享同一取消状态。
- `Register(std::function<void()>)` 线程安全，返回 `FDelegateHandle`；令牌已取消时立即同步调用并返回无效句柄。`Unregister(FDelegateHandle)` 移除活动注册项并作废句柄，对默认令牌、无效句柄与已取消令牌安全幂等。
- `Cancel()` 幂等，在锁外依次调用回调；单个回调抛出异常不会阻止后续回调。
- 取消源析构时自动触发取消，令牌在取消源销毁后仍保持已取消状态。

## 线程池

`<AgentEngine/Core/Async/ThreadPool.h>` 提供固定 worker 数量的 `FThreadPool`。

- `Submit` 接受 `std::move_only_function<void()>`，停止后返回 `false`。
- `Drain()` 等待队列为空且所有已开始任务完成；`Shutdown()` 排空队列并 join 全部可 join 的 worker，可重复调用。worker 标识在启动时记录为不可变集合，`Shutdown()` 在锁内把线程对象移出共享状态后再 join/detach，支持并发关闭与 worker 内关闭；启动部分失败会回收已创建 worker。worker 内任务抛出的异常被隔离并上报 stderr，不会终止线程池。

## 日志

`<AgentEngine/Core/Logging/Log.h>` 提供 `ELogLevel`、`FLogRecord`、`FLogSink` 与 `FLogger`。

- 默认构造的日志器带 stderr sink；`AddSink` 可追加多个 sink，`ClearSinks` 清空。
- 日志级别过滤与 sink 分发线程安全；sink 在锁外依次调用，单个 sink 异常不会阻断其他 sink。
- `FLogger::Default()` 提供进程级默认实例；`ToString(ELogLevel)` 返回稳定级别名。

## 二进制缓冲区

`<AgentEngine/Core/Memory/ByteBuffer.h>` 提供 `FByteBuffer` 与 `FByteSpan`。

- `FByteBuffer` 是底层固定为 `std::vector<std::byte>` 的强类型容器，支持 span/vector 构造、追加、裁剪、清空和相等比较；`Append` 检测源区间与底层存储重叠，自追加或追加自身 span 时先拷贝再扩容，避免 UAF。
- `FByteSpan` 是 `std::span<const std::byte>` 别名，`Span()` 提供只读视图，`MutableSpan()` 提供可写视图。
- 与 `std::vector<std::uint8_t>` 的数值序列语义分离，避免 TypeScript 映射混淆。

## JSON

`<AgentEngine/Core/Serialization/Json.h>` 提供零依赖 RFC 8259 `FJsonValue`。

- `std::variant` DOM 区分 null、bool、有符号整数、无符号整数、double、string、array、object；对象使用有序 map，序列化结果逐字节确定。整数优先存入 `int64_t`，超过其上限时保留为 `uint64_t`，并提供 `IsUnsignedInteger`、`AsUnsignedInteger` 和 `FromUnsignedInteger` 精确访问。
- `Parse(std::string_view)` 返回 `std::expected<FJsonValue, std::string>`，校验完整输入、重复键、控制字符、原始 UTF-8 合法性、代理对、数字范围与嵌套深度；整数依次尝试 `int64_t` 和 `uint64_t`，均超出时报错；浮点数以 `double` 存储，合法下溢（如 `1e-400`）解析为 0，上溢仍报错。
- `Serialize(bool bPretty = false)` 支持紧凑与两空格缩进输出；非有限浮点数拒绝序列化。


## Base64

`<AgentEngine/Core/Serialization/Base64.h>` 提供严格的 RFC 4648 标准 Base64。

- `EncodeBase64(FByteSpan)` 把字节编码为标准字母表字符串。空输入得到空字符串。
- `DecodeBase64(std::string_view)` 返回 `std::expected<FByteBuffer, std::string>`。它拒绝非法字符、缺少填充、错误填充和非 4 的倍数长度，不接受无填充输入。
- 反射 JSON 用它表示 `FByteBuffer` 与 `std::vector<std::byte>`，对应 schema 的 `contentEncoding` 为 `base64`。
