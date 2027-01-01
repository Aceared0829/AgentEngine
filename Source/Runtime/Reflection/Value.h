#pragma once

#include <any>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <typeindex>
#include <vector>
#include <utility>
#include <tuple>

namespace AgentEngine
{
    /** 动态操作的可预期错误。校验失败时不会写入属性或进入被调用的方法。 */
    enum class ReflectionError
    {
        UnknownType,
        UnknownMember,
        ReadOnly,
        ArgumentCount,
        TypeMismatch,
        AmbiguousOverload,
        AmbiguousMember,
        NotConstructible,
        InvalidObject,
        AllocationFailed,
        NotContainer,
        OutOfRange,
        KeyNotFound,
        DuplicateKey,
        FixedSize,
        UnsupportedOperation,
        UnknownEnumName,
        UnknownEnumValue
    };

    /** 属性读取和非 void 方法返回值副本，void 方法成功时返回空 any。 */
    using ReflectionResult = std::expected<std::any, ReflectionError>;
    using WriteResult = std::expected<void, ReflectionError>;

    namespace Detail
    {
        /** 仅在不同数值类型间尝试无损转换，空值表示无法转换。 */
        std::any ConvertNumber(const std::any& Input, std::type_index Target);
    }

    /** 内部借用视图。对象由调用者持有，沿基类转换时始终保留 const 限制。 */
    class ObjectView
    {
    public:
        template<class T>
        requires (!std::is_same_v<std::remove_cv_t<T>, ObjectView>)
        explicit ObjectView(T& Object)
            : ObjectView(std::addressof(Object), typeid(T), !std::is_const_v<T>) {}

        template<class T>
        const T* Read() const
        {
            return Type == typeid(T) ? static_cast<const T*>(Identity) : nullptr;
        }

        template<class T>
        T* Mutable() const
        {
            return bMutable ? const_cast<T*>(Read<T>()) : nullptr;
        }

        [[nodiscard]] const void* Address() const noexcept { return Identity; }
        [[nodiscard]] std::type_index NativeType() const noexcept { return Type; }

    private:
        friend class TypeRegistry;
        ObjectView() = default;
        ObjectView(const void* Address, std::type_index Native, bool bWritable)
            : Identity(Address), Type(Native), bMutable(bWritable) {}

        const void* Identity = nullptr;
        std::type_index Type{typeid(void)};
        bool bMutable = false;
    };
}
