#pragma once

#include "Annotations.h"
#include "Bindings.h"

namespace AgentEngine
{
    /** 动态对象独占原生实例。移动转交所有权，析构与 Reset 均使用创建时绑定的具体类型删除器。 */
    class DynamicObject
    {
    public:
        DynamicObject(const DynamicObject&) = delete;
        DynamicObject& operator=(const DynamicObject&) = delete;
        DynamicObject(DynamicObject&&) noexcept = default;
        DynamicObject& operator=(DynamicObject&&) noexcept = default;

        /** 主动释放可重复调用。已移动或已释放的对象不再允许借用。 */
        void Reset() noexcept { Instance.reset(); }
        explicit operator bool() const noexcept { return Instance != nullptr; }

        /** 精确类型借用，不转移所有权。指针有效期截至实例释放。 */
        template<class T>
        T* Get() noexcept
        {
            return NativeType == typeid(T) ? static_cast<T*>(Instance.get()) : nullptr;
        }

        template<class T>
        const T* Get() const noexcept
        {
            return NativeType == typeid(T) ? static_cast<const T*>(Instance.get()) : nullptr;
        }

    private:
        template<class T> friend struct Detail::TypeAccess;
        friend class TypeRegistry;

        /** 只有生成的友元工厂可接管对象，销毁过程无需回查注册表。 */
        template<class T>
        DynamicObject(T* Object, void (*Destroy)(void*))
            : Instance(Object, Destroy), NativeType(typeid(T)),
              Borrow([](void* Pointer, bool bConst)
              {
                  auto& Value = *static_cast<T*>(Pointer);
                  return bConst ? ObjectView(std::as_const(Value)) : ObjectView(Value);
              })
        {
        }

        std::unique_ptr<void, void (*)(void*)> Instance;
        std::type_index NativeType;
        ObjectView (*Borrow)(void*, bool);
    };

    using CreationResult = std::expected<DynamicObject, ReflectionError>;

    /** 构造入口只属于声明它的类型，参数列表保留完整签名和最少实参数。 */
    struct ConstructorInfo
    {
        std::string Signature;
        std::vector<std::type_index> ParameterTypes;
        std::size_t RequiredArguments;
        CreationResult (*Create)(std::span<const std::any>);
    };

    namespace Detail
    {
        /** 用实参数量选择展开长度，让 C++ 在构造点计算省略的默认参数。 */
        template<std::size_t Required, auto Factory, class... Args, std::size_t... I>
        CreationResult Construct(std::span<const std::any> Inputs, std::index_sequence<I...>)
        {
            if constexpr (sizeof...(I) > Required)
            {
                if (Inputs.size() < sizeof...(I))
                    return Construct<Required, Factory, Args...>(Inputs, std::make_index_sequence<sizeof...(I) - 1>{});
            }
            if (Inputs.size() != sizeof...(I))
                return std::unexpected(ReflectionError::ArgumentCount);
            using Parameters = std::tuple<Args...>;
            if (!(... && HasInput<std::tuple_element_t<I, Parameters>>(Inputs[I])))
                return std::unexpected(ReflectionError::TypeMismatch);
            return Factory(Unpack<std::tuple_element_t<I, Parameters>>(Inputs[I])...);
        }
    }

    /** 生成器为每个已标记构造函数绑定一个工厂，沿用普通方法的值和引用传递约定。 */
    template<std::size_t Defaults, class... Args, class Factory>
    ConstructorInfo BindConstructor(std::string Signature, Factory)
    {
        constexpr auto Required = sizeof...(Args) - Defaults;
        (Detail::NoteReferenceArgument<Args>(), ...);
        return {std::move(Signature), {typeid(Detail::Stored<Args>)...}, Required,
            [](std::span<const std::any> Inputs)
            {
                return Detail::Construct<Required, Factory{}, Args...>(Inputs, std::index_sequence_for<Args...>{});
            }};
    }
}
