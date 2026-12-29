#pragma once

#include <AgentEngine/Reflection/Types.h>
#include <ostream>
#include <typeindex>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace AgentEngine
{
    /** 宿主为每个会话提供服务。借用的服务由宿主持有，必须覆盖调用期间。 */
    class CommandContext
    {
    public:
        template<class T>
        void Bind(T& Service) { Services.insert_or_assign(typeid(T), std::addressof(Service)); }

        template<class T>
        T* Find() const
        {
            auto It = Services.find(typeid(T));
            return It == Services.end() ? nullptr : static_cast<T*>(It->second);
        }

    private:
        std::map<std::type_index, void*> Services;
    };

    /** 宿主按对象类型特化解析器，提供 Format 和 Resolve(Context, Id)。 */
    template<class T>
    struct ObjectResolver;

    /** 参数解析错误带有选项名，业务错误提供可显示的失败原因。 */
    struct CommandError
    {
        std::string Flag;
        std::string Message;
    };

    using InvocationResult = std::expected<std::string, CommandError>;

    template<class T>
    InvocationResult AdaptResult(std::expected<T, std::string> Result)
    {
        if (!Result)
            return std::unexpected(CommandError{{}, std::move(Result.error())});
        if constexpr (std::is_void_v<T>)
            return std::string{};
        else
            return std::move(*Result);
    }

    /** 命令参数。Flag 面向命令行，Name 对应原生形参，Format 可指定资源 ID 等输入格式。 */
    struct Parameter
    {
        std::string Flag;
        std::string Name;
        std::string Format{};
    };

    /** 单条命令的生成描述。Category 与 Name 组成唯一键，Function 和 Origin 用于定位原生声明。 */
    struct Command
    {
        std::string Category;
        std::string Name;
        /** 首个 @param 之前的多行正文，首行用于命令列表。 */
        std::string Description;
        std::string Function;
        std::string Origin;
        std::vector<Parameter> Parameters;
        bool ReturnsVoid;
        /** 生成的适配入口按原生声明顺序接收参数。ReturnsVoid 为真时忽略返回字符串。 */
        InvocationResult (*Invoke)(const CommandContext&, std::span<const std::string>);
    };

    /** 每个宿主创建自己的注册表，启动时完成模块注册，随后用于列举、查询和执行。 */
    class CommandRegistry
    {
    public:
        /** 注册一条命令。键冲突时保留原条目并返回两个冲突来源。 */
        [[nodiscard]] RegistrationResult Add(Command Entry);

        /** 整批校验后一次发布。批内或与已有条目冲突时，注册表保持不变。 */
        [[nodiscard]] RegistrationResult Add(std::span<const Command> Entries);

        /** 参数从命令分类开始，省略程序名。返回进程退出码，末尾的 --json 选择结构化输出。 */
        int Run(std::span<const std::string_view> Arguments, const CommandContext& Context = {}) const;
        int Run(std::span<const std::string_view> Arguments, const CommandContext& Context,
                std::ostream& Out, std::ostream& Err) const;

    private:
        std::map<std::pair<std::string, std::string>, Command> Commands;
    };
} // namespace AgentEngine
