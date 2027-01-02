#pragma once

#include "Containers.h"
#include "Delegate.h"
#include "Json.h"

namespace AgentEngine
{
    /** 属性描述保留原生类型拼写。只读字段没有写入入口。 */
    struct PropertyInfo
    {
        std::string Name;
        std::string Type;
        ReflectionResult (*Read)(const ObjectView&);
        WriteResult (*Write)(const ObjectView&, const std::any&);
        const ContainerInfo* Container = nullptr;
        std::type_index ValueType{typeid(void)};
        bool bStatic = false;
        bool bReadOnly = true;
        std::string Description;
        const FJsonPropertyCodec* JsonCodec = nullptr;
    };

    /** 方法参数按声明顺序传递，方法签名由编译器从真实成员指针推导。 */
    struct MethodInfo
    {
        std::string Name;
        std::string Type;
        // std::any 存储值类型，参数的引用和顶层 const 仅在原生签名中保留。
        std::vector<std::type_index> ParameterTypes;
        bool bConst;
        bool bStatic;
        std::size_t RequiredArguments;
        ReflectionResult (*Call)(const ObjectView&, std::span<const std::any>);
        std::type_index ReturnType{typeid(void)};
        std::string Description;
    };

    /** 生成器将源码正文写入成员描述，复用与 CLI 相同的注释提取规则。 */
    template<class Member>
    Member Document(Member Info, std::string Description)
    {
        Info.Description = std::move(Description);
        return Info;
    }

    /** 由生成器绑定实例字段或静态字段。const 和显式 ReadOnly 均禁止写入。 */
    template<class Owner, auto Field, bool bReadOnly = false>
    PropertyInfo BindProperty(std::string Name, std::string Type)
    {
        static constexpr auto Access = [](auto& Object) -> decltype(auto)
        {
            if constexpr (std::is_member_object_pointer_v<decltype(Field)>)
                return (Object.*Field);
            else
                return *Field;
        };
        using Value = std::remove_reference_t<decltype(Access(std::declval<Owner&>()))>;
        PropertyInfo Info{std::move(Name), std::move(Type),
            [](const ObjectView& View) -> ReflectionResult
            {
                auto BorrowOrCopy = [](const Value& Stored) -> std::any
                {
                    if constexpr (IsDelegate<std::remove_cvref_t<Value>>::value)
                    {
                        auto State = Stored.GetState();
                        return std::any(FDelegateStateRef{
                            std::static_pointer_cast<void>(State), typeid(std::remove_cvref_t<Value>)});
                    }
                    else if constexpr (std::is_copy_constructible_v<Value>)
                        return std::any(Stored);
                    else
                        return std::any(std::cref(Stored));
                };
                if constexpr (!std::is_member_object_pointer_v<decltype(Field)>)
                    return BorrowOrCopy(*Field);
                else if (auto* Object = View.Read<Owner>())
                    return BorrowOrCopy(Access(*Object));
                else
                    return std::unexpected(ReflectionError::TypeMismatch);
            }, nullptr, nullptr, typeid(void), false, true, {}};
        if constexpr (!bReadOnly && std::is_assignable_v<Value&, const Value&>)
        {
            Info.Write = [](const ObjectView& View, const std::any& Input) -> WriteResult
            {
                auto* Object = View.Mutable<Owner>();
                if (!Object && std::is_member_object_pointer_v<decltype(Field)>)
                    return std::unexpected(ReflectionError::ReadOnly);
                std::any Converted;
                auto* Typed = std::any_cast<Value>(&Input);
                if (!Typed)
                {
                    Converted = Detail::ConvertNumber(Input, typeid(Value));
                    Typed = std::any_cast<Value>(&Converted);
                }
                if (!Typed)
                    return std::unexpected(ReflectionError::TypeMismatch);
                if constexpr (std::is_member_object_pointer_v<decltype(Field)>)
                    Access(*Object) = *Typed;
                else
                    *Field = *Typed;
                return {};
            };
        }
        // 根据原生字段的真实类型选择容器适配，继承属性的只读规则。
        using Container = std::remove_cv_t<Value>;
        if constexpr (Detail::ContainerKindOf<Container> != ContainerKind::None)
        {
            Info.Container = &Detail::BindContainer<Owner, Container, Access, bReadOnly || std::is_const_v<Value>>();
        }
        Info.bStatic = !std::is_member_object_pointer_v<decltype(Field)>;
        Info.bReadOnly = !Info.Write;
        Info.ValueType = typeid(Value);
        // 编解码器按字段具体类型生成，不展开反射类成员，避免容器元素就是宿主时无限实例化。
        Info.JsonCodec = Detail::JsonPropertyCodec<std::remove_cv_t<Value>>();
        return Info;
    }

    namespace Detail
    {
        /** const 引用既接受历史值类型，也接受跨语言借用的 reference_wrapper；绑定描述时登记兼容关系。 */
        inline std::map<std::type_index, std::type_index>& ReferenceArgumentTypes()
        {
            static thread_local std::map<std::type_index, std::type_index> Types;
            return Types;
        }

        template<class T>
        void NoteReferenceArgument()
        {
            if constexpr (std::is_lvalue_reference_v<T> && std::is_const_v<std::remove_reference_t<T>> &&
                          std::is_copy_constructible_v<std::remove_cvref_t<T>>)
                ReferenceArgumentTypes().emplace(typeid(std::reference_wrapper<std::remove_reference_t<T>>),
                                                 typeid(std::remove_cvref_t<T>));
        }

        inline std::type_index StoredReferenceArgument(std::type_index Borrowed)
        {
            auto It = ReferenceArgumentTypes().find(Borrowed);
            return It == ReferenceArgumentTypes().end() ? Borrowed : It->second;
        }

        // 可写引用必须由调用者显式借出，确保写回原变量而非 std::any 中的副本。
        template<class T>
        inline constexpr bool Writable = std::is_lvalue_reference_v<T> &&
                                         !std::is_const_v<std::remove_reference_t<T>>;

        template<class T>
        using Stored = std::conditional_t<Writable<T> || (std::is_lvalue_reference_v<T> &&
                                          !std::is_copy_constructible_v<std::remove_cvref_t<T>>),
                                          std::reference_wrapper<std::remove_reference_t<T>>,
                                          std::remove_cvref_t<T>>;

        template<class T>
        bool HasInput(const std::any& Input)
        {
            if (std::any_cast<Stored<T>>(&Input))
                return true;
            // 可复制 const 左值引用历史上按值存储；跨语言借用可额外携带 const reference_wrapper。
            if constexpr (std::is_lvalue_reference_v<T> && std::is_const_v<std::remove_reference_t<T>> &&
                          std::is_copy_constructible_v<std::remove_cvref_t<T>>)
                return std::any_cast<std::reference_wrapper<std::remove_reference_t<T>>>(&Input) != nullptr;
            return false;
        }

        template<class T>
        decltype(auto) Unpack(const std::any& Input)
        {
            auto* Value = std::any_cast<Stored<T>>(&Input);
            if (Value)
            {
                if constexpr (std::is_same_v<Stored<T>, std::reference_wrapper<std::remove_reference_t<T>>>)
                    return Value->get();
                else if constexpr (std::is_lvalue_reference_v<T>)
                    return static_cast<T>(*Value);
                else
                    return *Value;
            }
            if constexpr (std::is_lvalue_reference_v<T> && std::is_const_v<std::remove_reference_t<T>> &&
                          std::is_copy_constructible_v<std::remove_cvref_t<T>>)
            {
                auto* Borrowed = std::any_cast<std::reference_wrapper<std::remove_reference_t<T>>>(&Input);
                if (Borrowed)
                    return Borrowed->get();
            }
            throw std::bad_any_cast();
        }

        /** 将原生调用结果统一封装，void 调用成功时返回空 any。 */
        template<class Callable>
        ReflectionResult CaptureResult(Callable Execute)
        {
            if constexpr (std::is_void_v<decltype(Execute())>)
            {
                Execute();
                return std::any{};
            }
            else if constexpr (std::is_copy_constructible_v<std::remove_cvref_t<decltype(Execute())>>)
                return std::any(Execute());
            else if constexpr (std::is_lvalue_reference_v<decltype(Execute())>)
                return std::any(std::ref(Execute()));
            else
                return std::unexpected(ReflectionError::UnsupportedOperation);
        }

        /** 参数完整时使用已选定的函数指针。缺少尾部参数时由 C++ 声明提供默认值。 */
        template<std::size_t Required, class... Args, class Callable, class Defaults, std::size_t... I>
        ReflectionResult CallChecked(Callable Call, Defaults ShortCall, std::span<const std::any> Inputs,
                                     std::index_sequence<I...>)
        {
            if (Inputs.size() < sizeof...(I))
            {
                if constexpr (sizeof...(I) > Required)
                    return CallChecked<Required, Args...>(Call, ShortCall, Inputs,
                                                         std::make_index_sequence<sizeof...(I) - 1>{});
                return std::unexpected(ReflectionError::ArgumentCount);
            }
            if (Inputs.size() != sizeof...(I))
                return std::unexpected(ReflectionError::ArgumentCount);

            using Parameters = std::tuple<Args...>;
            if (!(... && HasInput<std::tuple_element_t<I, Parameters>>(Inputs[I])))
                return std::unexpected(ReflectionError::TypeMismatch);

            if constexpr (((std::is_rvalue_reference_v<Args> || (!std::is_reference_v<Args> &&
                           !std::is_copy_constructible_v<Args>)) || ...))
                return std::unexpected(ReflectionError::UnsupportedOperation);
            else if constexpr (sizeof...(I) == sizeof...(Args))
            {
                return CaptureResult([&]() -> decltype(auto)
                {
                    return Call(Unpack<Args>(Inputs[I])...);
                });
            }
            else
                return ShortCall(Unpack<std::tuple_element_t<I, Parameters>>(Inputs[I])...);
        }

        /** 绑定成员调用的接收者，并保留 const 和虚分派语义。 */
        template<class Owner, std::size_t Defaults, auto Function, class... Args, class ShortCall>
        MethodInfo BindInstance(std::string Name, std::string Type, ShortCall)
        {
            constexpr auto Required = sizeof...(Args) - Defaults;
            (NoteReferenceArgument<Args>(), ...);
            return {std::move(Name), std::move(Type), {typeid(Stored<Args>)...},
                    std::is_const_v<Owner>, false, Required,
                [](const ObjectView& View, std::span<const std::any> Inputs) -> ReflectionResult
                {
                    Owner* Object;
                    if constexpr (std::is_const_v<Owner>)
                        Object = View.Read<std::remove_const_t<Owner>>();
                    else
                        Object = View.Mutable<Owner>();
                    if (!Object)
                        return std::unexpected(ReflectionError::ReadOnly);
                    auto WithDefaults = [&](auto&&... Values) -> ReflectionResult
                    {
                        if constexpr (Defaults == 0)
                            return std::unexpected(ReflectionError::ArgumentCount);
                        else
                            return ShortCall{}(*Object, Values...);
                    };
                    return CallChecked<Required, Args...>(std::bind_front(Function, Object), WithDefaults,
                                                         Inputs, std::index_sequence_for<Args...>{});
                }, typeid(std::invoke_result_t<decltype(Function), Owner&, Args...>), {}};
        }
    }

    /** 通过原生成员函数指针调用，Defaults 表示可省略的尾部参数个数。 */
    template<std::size_t Defaults, auto Function, class Owner, class Result, class... Args, class Short = std::nullptr_t>
    MethodInfo BindMethodImpl(std::string Name, std::string Type, Result (Owner::*)(Args...), Short Fallback = {})
    {
        return Detail::BindInstance<Owner, Defaults, Function, Args...>(std::move(Name), std::move(Type), Fallback);
    }

    template<std::size_t Defaults, auto Function, class Owner, class Result, class... Args, class Short = std::nullptr_t>
    MethodInfo BindMethodImpl(std::string Name, std::string Type, Result (Owner::*)(Args...) const, Short Fallback = {})
    {
        return Detail::BindInstance<const Owner, Defaults, Function, Args...>(std::move(Name), std::move(Type), Fallback);
    }

    /** 左值限定方法只通过存活的对象引用调用。 */
    template<std::size_t Defaults, auto Function, class Owner, class Result, class... Args, class Short = std::nullptr_t>
    MethodInfo BindMethodImpl(std::string Name, std::string Type, Result (Owner::*)(Args...) &, Short Fallback = {})
    {
        return Detail::BindInstance<Owner, Defaults, Function, Args...>(std::move(Name), std::move(Type), Fallback);
    }

    template<std::size_t Defaults, auto Function, class Owner, class Result, class... Args, class Short = std::nullptr_t>
    MethodInfo BindMethodImpl(std::string Name, std::string Type, Result (Owner::*)(Args...) const &, Short Fallback = {})
    {
        return Detail::BindInstance<const Owner, Defaults, Function, Args...>(std::move(Name), std::move(Type), Fallback);
    }

    /** 静态方法以普通函数指针绑定，调用时不构造任何宿主实例。 */
    template<std::size_t Defaults, auto Function, class Result, class... Args, class Short = std::nullptr_t>
    MethodInfo BindMethodImpl(std::string Name, std::string Type, Result (*)(Args...), Short = {})
    {
        constexpr auto Required = sizeof...(Args) - Defaults;
        return {std::move(Name), std::move(Type), {typeid(Detail::Stored<Args>)...}, false, true, Required,
            [](const ObjectView&, std::span<const std::any> Inputs)
            {
                return Detail::CallChecked<Required, Args...>(Function, Short{}, Inputs,
                                                             std::index_sequence_for<Args...>{});
            }, typeid(Result), {}};
    }

    /** 生成器以成员指针作为模板实参，运行时仅保存无捕获调用入口。 */
    template<std::size_t Defaults, auto Function, class Short = std::nullptr_t>
    MethodInfo BindMethod(std::string Name, std::string Type, Short Fallback = {})
    {
        return BindMethodImpl<Defaults, Function>(std::move(Name), std::move(Type), Function, Fallback);
    }
}
